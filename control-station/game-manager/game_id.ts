const MS_PER_S = 1000;

function two_digits(value: number): string {
  return String(value).padStart(2, "0");
}

/**
 * The second a new game_id stands for: now, or one second after the last id when now is not later (#170).
 * Section 4.4 needs a new game_id on every entry into ready, and IF-05 has one-second resolution.
 * ASSUMPTION (#170): with three or more games in one second, or with the laptop clock set back, the id can be a
 * few seconds ahead of the clock, so it is then not exactly the time the game entered ready. After a GameManager
 * restart the id starts from the clock again (the restored game_id is not used); if the clock was set back, an old
 * id can repeat, and the Recorder's "-2" file rule covers that.
 */
export function next_game_id_second(now_s: number, last_second: number | null): number {
  const second = Math.floor(now_s);
  if (last_second === null || second > last_second) return second;
  return last_second + 1;
}

/**
 * game_id = time the game entered ready, YYYYMMDD-HHMMSS (D4).
 * Local time of the laptop, as the example 20261103-140500 suggests.
 */
export function make_game_id(now_s: number): string {
  const t = new Date(now_s * MS_PER_S);
  const date = `${t.getFullYear()}${two_digits(t.getMonth() + 1)}${two_digits(t.getDate())}`;
  const time = `${two_digits(t.getHours())}${two_digits(t.getMinutes())}${two_digits(t.getSeconds())}`;
  return `${date}-${time}`;
}
