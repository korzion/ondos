# D-T4 Only valid commands

Requirement: D-R4

**Method:** Fixture sequences for every state, both modes, stale and missing inputs, wrong `maze_id`, `no_path`, fault.

**Pass if:** Commands only when all conditions hold; otherwise none.

## Inputs

- `input.jsonl`: IF-09 fixture-mode timeline (`{"t_s", "topic", "msg"}`) played through `shared.tools.replay` covering 27 gating cases. Negative cases use `mode="simple"` so every gate is verified even when `auto-controller/ai/models/` has no trained `.zip` model:
  1. `ball_seq=99` (`t=0.15s`): `playing` + `simple`, missing `platform/variables_spec` -> **blocked** (`stale_platform`)
  2. `ball_seq=100` (`t=0.52s`): `setup` + `simple` -> **blocked** (`idle`)
  3. `ball_seq=1001` (`t=0.90s`): `ready` + `simple` -> **blocked** (`idle`)
  4. `ball_seq=1002` (`t=1.30s`): `playing` + `glove` -> **blocked** (`idle`)
  5. `ball_seq=101` (`t=1.70s`): `playing` + `ai`, all inputs fresh & valid -> **allowed (`ai/target_tilt`)** with model, else **blocked** (`no_model`)
  6. `ball_seq=102` (`t=2.10s`): `playing` + `simple`, all inputs fresh & valid -> **allowed (`control/target_tilt`)** (`active`)
  7. `ball_seq=103` (`t=2.50s`): `paused` + `simple` -> **blocked** (`idle`)
  8. `ball_seq=104` (`t=2.90s`): `finished` + `simple` -> **blocked** (`idle`)
  9. `ball_seq=105` (`t=3.30s`): `e_stop` + `simple` -> **blocked** (`e_stop`)
  10. `ball_seq=106` (`t=3.70s`): `playing` + `simple`, `is_visible=false` -> **blocked** (`ball_lost`)
  11. `ball_seq=107` (`t=4.10s`): `playing` + `simple`, route `maze_id="other-maze"` mismatch -> **blocked** (`no_path`)
  12. `ball_seq=108` (`t=4.50s`): `playing` + `simple`, route `status="no_path"` -> **blocked** (`no_path`)
  13. `ball_seq=109` (`t=4.90s`): `playing` + `simple`, `platform/state.fault="motor"` -> **blocked** (`fault`)
  14. `ball_seq=110` (`t=5.30s`): `playing` + `simple`, `platform/state.is_e_stop=true` -> **blocked** (`e_stop`)
  15. `ball_seq=111` (`t=5.86s`): `playing` + `simple`, `platform/state` stale (`360 ms > 100 ms`) -> **blocked** (`stale_platform`)
  16. `ball_seq=112` (`t=6.49s`): `playing` + `simple`, `game/state` stale (`670 ms > 300 ms`) -> **blocked** (`stale_game`)
  17. `ball_seq=113` (`t=6.90s`): fresh `playing` + `simple`, `writer="replay"` ball & route -> **blocked** (replay filter)
  18. `ball_seq=116` (`t=7.30s`): `playing` + `simple`, `vision/maze` `maze_id="other-maze"` -> **blocked** (`no_maze`)
  19. `ball_seq=117` (`t=7.70s`): `playing` + `simple`, `plan/distance_map` `maze_id="other-maze"` -> **blocked** (`no_maze`)
  20. `ball_seq=118` (`t=8.10s`): `playing` + `simple`, `sys/online/vision=false` -> **blocked** (`ball_lost`)
  21. `ball_seq=119` (`t=8.49s`, with `1190`/`1191` keepalive ball frames): `playing` + `simple`, missing `plan/route` -> **blocked** (`no_path`)
  22. `ball_seq=120` (`t=9.21s`): `playing` + `simple`, `vision/ball` stale (`360 ms > 100 ms`) -> **blocked** (`ball_lost`)
  23. `ball_seq=121` (`t=9.81s`): `playing` + `simple`, `plan/route` stale (`360 ms > 100 ms`) -> **blocked** (`no_path`)
  24. `ball_seq=122` (`t=10.20s`): `playing` + `simple`, route `status="valid"` with empty `target_points_mm=[]` -> **blocked** (`no_path`, isolates empty points check)
  25. `ball_seq=123` (`t=10.60s`): `playing` + `simple`, route `status="no_path"` with non-empty `target_points_mm` -> **blocked** (`no_path`, isolates `status != "valid"` check)
  26. `ball_seq=114` (`t=11.00s`): recovery `playing` + `ai` -> **allowed (`ai/target_tilt`)** with model, else **blocked** (`no_model`)
  27. `ball_seq=115` (`t=11.40s`): recovery `playing` + `simple` -> **allowed (`control/target_tilt`)** (`active`)
- `expected.json`: hand-checkable reference listing `max_tilt_deg`, `expected_commands` (`ball_seq`, `mode`, `maze_id`), `blocked_ball_seqs`, `expected_statuses`, and per-case `expected_case_statuses`.

### What can be edited

You may edit any `t_s`, `state`, `mode`, `maze_id`, `status`, `fault`, `is_e_stop`, `is_visible`, or `writer` field in `input.jsonl` (and update `expected.json` to match), or pass another folder with `--input DIR` containing both `input.jsonl` and `expected.json`.

## Running

Start a local MQTT broker, then run `D-T4` directly (`run_test.py` clears retained topics and starts/stops a fresh C++ `auto_controller` binary itself so repeated runs stay isolated):

```bash
mosquitto -c shared/bus/mosquitto.conf
python auto-controller/run_test.py D-T4
python auto-controller/run_test.py D-T4 --input /path/to/custom/dir
```
