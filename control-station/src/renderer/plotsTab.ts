// The Plots tab: one Plot per topic and unit, redrawn at plot_rate_hz while the tab is open
// (E.5 "PlotsTab", E-R1). Fields of one topic with different units (ball position and speed) get
// separate charts, so neither is squeezed by the other's scale.
import { ageS, type Callback, type Message } from "@shared/bus/bus";
import {
    VISION_BALL,
    VISION_STATUS,
    PLATFORM_STATE,
    GLOVE_STATE,
    CONTROL_TARGET_TILT,
    WRITER_VALUES,
    sysOnline,
    topicInfo,
} from "@shared/topics";
import { BusClient } from "./busClient";
import { Plot } from "./plot";
import { Tab } from "./tab";

// E.7 and E-R1: 30 s visible, 20 Hz redraw.
// TODO(#142): these are live variables of the cs key. Connect them to cs/variables_spec with the cs variables.
const plot_window_s = 30;
const plot_rate_hz = 20;

const MS_PER_S = 1000;

// E.8 and the vision/status reader table: no vision/status for 3 s means Vision has stopped.
const VISION_STATUS_MAX_AGE_S = 3;
// How old a retained message may be and still be plotted. Other retained topics use the plot window.
const RETAINED_MAX_AGE_S: ReadonlyMap<string, number> = new Map([[VISION_STATUS, VISION_STATUS_MAX_AGE_S]]);

// Fields shown at start: tilt, PID tilt, ball position and speed, and fps (design C.9, E.8).
// Only fields added with add_field are stored (kept small for the shared laptop, E.10).
const DEFAULT_PLOT_FIELDS: ReadonlyArray<{ topic: string; fields: readonly string[] }> = [
    { topic: VISION_BALL, fields: ["x_mm", "y_mm", "vx_mm_s", "vy_mm_s"] },
    { topic: PLATFORM_STATE, fields: ["tilt_x_deg", "tilt_y_deg"] },
    { topic: GLOVE_STATE, fields: ["hand_tilt_x_deg", "hand_tilt_y_deg"] },
    { topic: CONTROL_TARGET_TILT, fields: ["target_tilt_x_deg", "target_tilt_y_deg"] },
    { topic: VISION_STATUS, fields: ["fps_hz"] },
];

// The unit suffixes of D4. "_mm_s" and "_deg_s" come before "_s", so a speed is not read as seconds.
const UNIT_SUFFIXES: ReadonlyArray<{ suffix: string; unit: string }> = [
    { suffix: "_mm_s", unit: "mm/s" },
    { suffix: "_deg_s", unit: "deg/s" },
    { suffix: "_m_s2", unit: "m/s²" },
    { suffix: "_mm", unit: "mm" },
    { suffix: "_deg", unit: "deg" },
    { suffix: "_ms", unit: "ms" },
    { suffix: "_s", unit: "s" },
    { suffix: "_hz", unit: "Hz" },
    { suffix: "_pct", unit: "%" },
    { suffix: "_dbm", unit: "dBm" },
    { suffix: "_v", unit: "V" },
    { suffix: "_cells", unit: "cells" },
];
// D4: a compound unit divides with _per_ (pid_kp_deg_per_mm = deg/mm).
const PER_SUFFIX = "_per";

function unit_of(field: string): string {
    const match = UNIT_SUFFIXES.find(({ suffix }) => field.endsWith(suffix));
    if (!match) return "";
    const rest = field.slice(0, -match.suffix.length);
    if (!rest.endsWith(PER_SUFFIX)) return match.unit;
    const numerator = unit_of(rest.slice(0, -PER_SUFFIX.length));
    if (numerator === "") return "";
    const denominator = match.unit.includes("/") ? `(${match.unit})` : match.unit;
    return `${numerator}/${denominator}`;
}

// The heading of a chart and its name in the draw log (E-T1), e.g. "vision/ball (mm/s)".
function chart_title(topic: string, unit: string): string {
    return unit === "" ? topic : `${topic} (${unit})`;
}

interface UnitPlot {
    readonly plot: Plot;
    readonly panel: HTMLElement;
    readonly fields: Set<string>;
}

export class PlotsTab extends Tab {
    private readonly plots_by_topic = new Map<string, Map<string, UnitPlot>>(); // topic -> unit -> chart
    private readonly is_online_by_writer = new Map<string, boolean>(); // from sys/online/<program>
    private readonly last_retained_key_by_topic = new Map<string, string>(); // writer|seq|timestamp_s
    private draw_timer: ReturnType<typeof setInterval> | null = null;
    // One function object for every topic, so unsubscribe finds the same callback again.
    private readonly handle_message: Callback = (topic, msg, t_recv_s) =>
        this.on_message(topic, msg as Message, t_recv_s);

    constructor(title: string, bus_client: BusClient) {
        super(title, bus_client);
        this.subscribe_online_states();
        for (const { topic, fields } of DEFAULT_PLOT_FIELDS) {
            for (const field of fields) this.add_field(topic, field);
        }
    }

    on_open(): void {
        super.on_open();
        this.draw();
        this.draw_timer = setInterval(() => this.draw(), MS_PER_S / plot_rate_hz);
    }

    on_close(): void {
        super.on_close();
        if (this.draw_timer === null) return;
        clearInterval(this.draw_timer);
        this.draw_timer = null;
    }

    add_field(topic: string, field: string): void {
        const unit = unit_of(field);
        const unit_plot = this.plots_by_topic.get(topic)?.get(unit) ?? this.create_unit_plot(topic, unit);
        unit_plot.fields.add(field);
        unit_plot.plot.add_field(field);
    }

    remove_field(topic: string, field: string): void {
        const unit = unit_of(field);
        const unit_plot = this.plots_by_topic.get(topic)?.get(unit);
        if (!unit_plot) return;
        unit_plot.fields.delete(field);
        unit_plot.plot.remove_field(field);
        if (unit_plot.fields.size === 0) this.remove_unit_plot(topic, unit, unit_plot);
    }

    on_message(topic: string, msg: Message, t_recv_s: number): void {
        const unit_plots = this.plots_by_topic.get(topic);
        if (!unit_plots) return;
        if (topicInfo(topic).retained && !this.is_live_retained(topic, msg)) return;
        for (const { plot } of unit_plots.values()) plot.add_message(msg, t_recv_s);
    }

    draw(): void {
        for (const unit_plots of this.plots_by_topic.values()) {
            for (const { plot } of unit_plots.values()) plot.draw();
        }
    }

    // IF-03: the broker hands out a retained message again on every subscribe and reconnect, also long
    // after its writer stopped. Plot it once, while its writer is online and while it is fresh, so the
    // plot freezes when the writer stops (E.8). Replay passes the same checks: its writer is replay,
    // online while it plays, and its timestamp_s is on the replay clock (IF-09).
    private is_live_retained(topic: string, msg: Message): boolean {
        if (this.is_repeat(topic, msg)) return false;
        if (this.is_online_by_writer.get(msg.writer as string) !== true) return false;
        return ageS(msg) <= (RETAINED_MAX_AGE_S.get(topic) ?? plot_window_s);
    }

    // IF-03: a repeat has the same writer, seq and timestamp_s.
    private is_repeat(topic: string, msg: Message): boolean {
        const key = `${msg.writer}|${msg.seq}|${msg.timestamp_s}`;
        if (this.last_retained_key_by_topic.get(topic) === key) return true;
        this.last_retained_key_by_topic.set(topic, key);
        return false;
    }

    private subscribe_online_states(): void {
        for (const writer of WRITER_VALUES) {
            this.bus_client.subscribe(sysOnline(writer), (_topic, is_online) =>
                this.is_online_by_writer.set(writer, is_online === true),
            );
        }
    }

    private create_unit_plot(topic: string, unit: string): UnitPlot {
        const title = chart_title(topic, unit);
        const panel = document.createElement("div");
        const heading = document.createElement("h3");
        heading.textContent = title;
        const chart_container = document.createElement("div");
        panel.append(heading, chart_container);
        this.root.appendChild(panel);

        const unit_plot: UnitPlot = { plot: new Plot(chart_container, plot_window_s, title), panel, fields: new Set() };
        const is_new_topic = !this.plots_by_topic.has(topic);
        const unit_plots = this.plots_by_topic.get(topic) ?? new Map<string, UnitPlot>();
        unit_plots.set(unit, unit_plot);
        this.plots_by_topic.set(topic, unit_plots);
        // Subscribe after the chart exists: subscribe may hand over a retained message at once.
        if (is_new_topic) this.bus_client.subscribe(topic, this.handle_message);
        return unit_plot;
    }

    private remove_unit_plot(topic: string, unit: string, unit_plot: UnitPlot): void {
        unit_plot.panel.remove();
        const unit_plots = this.plots_by_topic.get(topic)!;
        unit_plots.delete(unit);
        if (unit_plots.size > 0) return;
        this.bus_client.unsubscribe(topic, this.handle_message);
        this.plots_by_topic.delete(topic);
    }
}
