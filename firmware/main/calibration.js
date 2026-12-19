// RotorHazard の src/server/calibration.py (v4.6.0-beta.1) のうち、周回の再計算 (compute_laps) と
// EnterAt/ExitAt の自動調整 (suggest_calibration_with_reason) を JavaScript に移したもの。
// 元のコードは RotorHazard (MIT License, Copyright (c) RotorHazard contributors)。
// 関数と変数の名前・順番・定数は元のまま。Python との違い:
//   - 周回は {crossingStart, crossingEnd, lap_time_stamp, source, peak_rssi, deleted, noise, late, landing, open}
//   - 辞書のキーの有無 ('peak_rssi' in lap) は lap.peak_rssi !== undefined
//   - 理由は NoSuggestion の文字列
'use strict';
const RHCalibration = (() => {

const AUTO_CAL = {
    MIN_SPAN: 15,
    BAND_MARGIN: 2,
    SCAN_EXIT_FRACTION: 0.25,
    MIN_BAND: 3,
    MIN_BAND_FRACTION: 0.05,
    MIN_REGULAR_BAND_FRACTION: 0.04,
    NARROW_BAND_NOISE_FRACTION: 0.05,
    WIDE_FRACTION: 0.75,
    BAND_POSITION: 2 / 3,
    PEAK_MARGIN_FRACTION: 0.1,
    PEAK_MARGIN_SPAN_FRACTION: 0.2,
    MIN_EXIT_GAP: 3,
    MIN_EXIT_GAP_FRACTION: 0.1,
    EXIT_TOP_MARGIN_FRACTION: 0.05,
    EXIT_GAP_FRACTION: 0.3,
    EXIT_SPAN_FRACTION: 0.19,
    EXIT_SPAN_CAP_FRACTION: 0.4,
    MIN_EXIT_GAP_OF_ENTER: 0.1,
    MIN_EXIT_GAP_OF_ENTER_FALLBACK: 0.05,
    FALLBACK_MIN_SPAN: 30,
    MAX_CROSSING_S: 20,
    MAX_PASS_CROSSING_S: 3,
    CUT_ROUNDS: 20,
    STEP_SPACING_FRACTION: 0.75,
    EARLY_END_S: 1,
    STEP_REACH_FRACTION: 0.5,
    HOLESHOT_WINDOW_S: 20,
    HOLESHOT_SEARCH: 12,
    HOLESHOT_MATCH_S: 1,
    DEFAULT_MIN_LAP_MS: 5000,
    NOISE_PENALTY: 3,
    OPEN_PENALTY: 8,
    MERGED_RATIO: 1.9,
    MERGED_PENALTY: 6,
    TYPICAL_LAP_MIN_CROSSINGS: 8,
    TYPICAL_LAP_SPREAD: 2,
    MIN_LAP_TOO_LONG_FRACTION: 0.75,
    CLEAN_PEAK_WINDOW_S: 1,
    BELL_DROP_FRACTION: 0.2,
    BELL_SIDE_S: 2,
    BELL_TOLERANCE_FRACTION: 0.1,
    BELL_PASS_FRACTION: 0.9,
    BELL_ENTER_FRACTION: 0.015,
    BELL_ENTER_MIN: 2,
    BELL_PASS_LOSS_FRACTION: 0.05,
    DOUBLE_WINDOW_S: 1.0,
    TRAILING_NOISE_WINDOW_S: 5,
    LANDING_SHORT_RATIO: 0.6,
    LANDING_LONG_RATIO: 2.5,
    DURATION_WEIGHT: 1.0,
    LIVE_SETTLE_S: 3,
};

const NoSuggestion = {
    NOT_FOUND: 'not_found',
    NO_HISTORY: 'no_history',
    PASS_PEAK_ONLY: 'pass_peak_only',
    WEAK_SIGNAL: 'weak_signal',
    NO_GATE_PASSES: 'no_gate_passes',
    NO_CLEAN_EXIT: 'no_clean_exit',
};

// ---- Python の組み込みに当たるもの ----
const jsRound = v => Math.floor(v + 0.5);   // _js_round
const minOf = a => a.reduce((m, v) => (v < m ? v : m), Infinity);
const maxOf = a => a.reduce((m, v) => (v > m ? v : m), -Infinity);
const numSort = a => a.slice().sort((x, y) => x - y);
const fdiv = (a, b) => Math.floor(a / b);
// range(start, stop, -1): start から stop の 1 つ手前まで下がる
function* down(start, stop) { for (let i = start; i > stop; i--) yield i; }
function bisectLeft(a, x) { let lo = 0, hi = a.length; while (lo < hi) { const m = (lo + hi) >> 1; if (a[m] < x) lo = m + 1; else hi = m; } return lo; }
function bisectRight(a, x) { let lo = 0, hi = a.length; while (lo < hi) { const m = (lo + hi) >> 1; if (x < a[m]) hi = m; else lo = m + 1; } return lo; }
function zipPairs(a) { const out = []; for (let i = 0; i + 1 < a.length; i++) out.push([a[i], a[i + 1]]); return out; }
// 辞書の == (中身が同じ)
function sameDict(a, b) {
    if (!a || !b) return false;
    const ka = Object.keys(a), kb = Object.keys(b);
    return ka.length === kb.length && ka.every(k => Object.prototype.hasOwnProperty.call(b, k) && a[k] === b[k]);
}

function compute_laps(values, times, start_time, enter_at, exit_at, unlimited_time, race_time_sec,
                      min_lap_ms, min_lap_behavior, min_first_crossing_ms) {
    let last_lap_time_stamp = -Infinity;
    const laps = [];
    let crossing = false, crossing_start = 0, peak_rssi = 0, peak_first = 0, peak_last = 0, time = 0;
    for (let i = 0; i < values.length && i < times.length; i++) {
        const rssi = values[i];
        time = times[i];
        if (!crossing && rssi > enter_at) {
            crossing = true;
            crossing_start = time;
        }
        if (rssi >= peak_rssi) {
            peak_last = time;
            if (rssi > peak_rssi) {
                peak_first = time;
                peak_rssi = rssi;
            }
        }
        if (crossing && rssi < exit_at) {
            const lap_time_stamp = ((peak_last + peak_first) / 2 - start_time) * 1000;
            if (lap_time_stamp > 0) {
                const lap = {crossingStart: crossing_start, crossingEnd: time, lap_time_stamp,
                             source: 2, peak_rssi, deleted: false};
                if (lap_time_stamp < min_first_crossing_ms) {
                    lap.deleted = true;
                    lap.noise = true;
                } else if (min_lap_behavior && lap_time_stamp < last_lap_time_stamp + min_lap_ms) {
                    lap.deleted = true;
                    lap.noise = true;
                } else {
                    last_lap_time_stamp = lap_time_stamp;
                }
                laps.push(lap);
            }
            crossing = false;
            peak_rssi = 0;
        }
    }
    if (crossing) {
        laps.push({crossingStart: crossing_start, crossingEnd: time,
                   lap_time_stamp: ((peak_last + peak_first) / 2 - start_time) * 1000,
                   source: 2, deleted: false, open: true});
    }
    let finished = false;
    for (const lap of laps) {
        if (finished) {
            lap.deleted = true;
            lap.late = true;
        } else if (!unlimited_time && lap.lap_time_stamp > race_time_sec * 1000) {
            finished = true;
        }
    }
    return laps;
}

function _regular_lap_times(stamps) {
    const lap_times = numSort(zipPairs(stamps).map(([a, b]) => b - a));
    if (lap_times.length < AUTO_CAL.TYPICAL_LAP_MIN_CROSSINGS - 1) return [null, false];
    const n = lap_times.length;
    return [lap_times[fdiv(n, 2)], lap_times[fdiv(n * 3, 4)] <= lap_times[fdiv(n, 4)] * AUTO_CAL.TYPICAL_LAP_SPREAD];
}

// Python のタプルの比較 (not deleted, peak, -stamp)
function _rank_gt(a, b) {
    const ra = [!a.deleted ? 1 : 0, a.peak_rssi !== undefined ? a.peak_rssi : 0, -a.lap_time_stamp];
    const rb = [!b.deleted ? 1 : 0, b.peak_rssi !== undefined ? b.peak_rssi : 0, -b.lap_time_stamp];
    for (let i = 0; i < 3; i++) if (ra[i] !== rb[i]) return ra[i] > rb[i];
    return false;
}

function _without_doubles(laps) {
    const window = AUTO_CAL.DOUBLE_WINDOW_S * 1000;
    const candidates = laps.filter(lap => (!lap.deleted || lap.noise) && !_after_race(lap));
    const doubles = new Set();
    for (const lap of candidates)
        for (const other of candidates)
            if (other !== lap && Math.abs(other.lap_time_stamp - lap.lap_time_stamp) <= window && _rank_gt(other, lap))
                doubles.add(lap);
    return laps.filter(lap => !doubles.has(lap));
}

function _mark_after_lap_limit(laps, lap_limit) {
    let count = 0;
    for (const lap of laps) {
        if (count >= lap_limit) {
            lap.deleted = true;
            lap.late = true;
        } else if (!lap.deleted) {
            count += 1;
        }
    }
}

function _mark_trailing_noise(laps, min_lap_ms, end_ms) {
    const min_gap = Math.max(min_lap_ms, AUTO_CAL.DEFAULT_MIN_LAP_MS);
    const flagged = [];
    let last_stamp = null;
    for (const lap of laps) {
        if (lap.late || (lap.deleted && !lap.noise)) continue;
        flagged.push([lap, lap.noise || (last_stamp !== null && lap.lap_time_stamp - last_stamp < min_gap)]);
        last_stamp = lap.lap_time_stamp;
    }
    const window_start = end_ms - AUTO_CAL.TRAILING_NOISE_WINDOW_S * 1000;
    while (flagged.length && flagged[flagged.length - 1][1] && flagged[flagged.length - 1][0].lap_time_stamp >= window_start) {
        const lap = flagged.pop()[0];
        lap.deleted = true;
        lap.late = true;
        lap.landing = true;
    }
}

function _mark_landing(laps) {
    const counted = laps.filter(lap => !lap.deleted);
    const lap_times = [];
    for (let i = 1; i < counted.length; i++) lap_times.push(counted[i].lap_time_stamp - counted[i - 1].lap_time_stamp);
    if (lap_times.length < 3) return;
    const median = numSort(lap_times)[fdiv(lap_times.length, 2)];
    let last = counted.length - 1;
    while (last > 0 && !(median * AUTO_CAL.LANDING_SHORT_RATIO <= lap_times[last - 1] &&
                         lap_times[last - 1] <= median * AUTO_CAL.LANDING_LONG_RATIO))
        last -= 1;
    if (last === 0) return;
    const end = counted[last].lap_time_stamp;
    for (const lap of laps) {
        if (lap.lap_time_stamp > end && !lap.deleted) {
            lap.deleted = true;
            lap.late = true;
            lap.landing = true;
        }
    }
}

const _ruled_late = lap => !!(lap.late && !lap.landing);
const _after_race = lap => !!(lap.late || (lap.open && lap.crossingEnd - lap.crossingStart <= AUTO_CAL.MAX_CROSSING_S));

function _crossings_usable(laps, skip_late = false) {
    return !laps.some(lap => !(_ruled_late(lap) || (skip_late && _after_race(lap))) &&
                             (lap.open || lap.crossingEnd - lap.crossingStart > AUTO_CAL.MAX_CROSSING_S));
}

function _count_noise_crossings(laps, min_lap_ms) {
    const min_gap = min_lap_ms || AUTO_CAL.DEFAULT_MIN_LAP_MS;
    let noise = 0, last_stamp = null;
    for (const lap of laps) {
        if (lap.late) continue;
        if (lap.noise) {
            noise += 1;
        } else if (!lap.deleted) {
            if (last_stamp !== null && lap.lap_time_stamp - last_stamp < min_gap) noise += 1;
            last_stamp = lap.lap_time_stamp;
        }
    }
    return noise;
}

const _has_early_crossing = laps => laps.some(lap => !lap.deleted && lap.lap_time_stamp <= AUTO_CAL.HOLESHOT_WINDOW_S * 1000);

function _adds_holeshot_only(laps, base_laps) {
    const stamps = laps.filter(l => !l.deleted).map(l => l.lap_time_stamp);
    const base = base_laps.filter(l => !l.deleted).map(l => l.lap_time_stamp);
    if (!(stamps.length === base.length + 1 && stamps[0] <= AUTO_CAL.HOLESHOT_WINDOW_S * 1000)) return false;
    const rest = stamps.slice(1);
    for (let i = 0; i < Math.min(rest.length, base.length); i++)
        if (Math.abs(rest[i] - base[i]) > AUTO_CAL.HOLESHOT_MATCH_S * 1000) return false;
    return true;
}

function _score_calibration(laps, min_lap_ms, with_duration = true) {
    let score = AUTO_CAL.NOISE_PENALTY * _count_noise_crossings(laps, min_lap_ms);
    const stamps = [];
    for (const lap of laps) {
        if (lap.late) continue;
        if (lap.open || lap.crossingEnd - lap.crossingStart > AUTO_CAL.MAX_CROSSING_S) {
            score += AUTO_CAL.OPEN_PENALTY;
        } else if (!lap.deleted || lap.noise) {
            if (!lap.deleted) stamps.push(lap.lap_time_stamp);
            if (with_duration) score += AUTO_CAL.DURATION_WEIGHT * (lap.crossingEnd - lap.crossingStart);
        }
    }
    const lap_times = [];
    for (let i = 1; i < stamps.length; i++) lap_times.push(stamps[i] - stamps[i - 1]);
    if (lap_times.length >= 3) {
        const median = numSort(lap_times)[fdiv(lap_times.length, 2)];
        score += AUTO_CAL.MERGED_PENALTY * lap_times.filter(t => t > median * AUTO_CAL.MERGED_RATIO).length;
    }
    return score;
}

function _clean_peak(values, times, lo, lap) {
    const start = lap.crossingStart - AUTO_CAL.CLEAN_PEAK_WINDOW_S;
    const end = lap.crossingEnd + AUTO_CAL.CLEAN_PEAK_WINDOW_S;
    const segment = [];
    for (let i = 0; i < values.length && i < times.length; i++)
        if (start <= times[i] && times[i] <= end) segment.push([values[i], times[i]]);
    if (!segment.length) return false;
    const rises = level => {
        let count = 0;
        let below = new Set();
        for (const [value, time] of segment) {
            if (value >= level) {
                if (count === 0 || below.size > 1) count += 1;
                below = new Set();
            } else {
                below.add(time);
            }
        }
        return count;
    };
    const peak = maxOf(segment.map(s => s[0]));
    return [0.5, 0.75].some(fraction => rises(lo + (peak - lo) * fraction) === 1);
}

function _clean_peaks(values, times) {
    const lo = minOf(values), hi = maxOf(values);
    const window = AUTO_CAL.CLEAN_PEAK_WINDOW_S;
    const peaks = [];
    let last_time = -Infinity;
    for (let i = 0; i < values.length && i < times.length; i++) {
        const value = values[i], time = times[i];
        if (value < (lo + hi) / 2 || time - last_time <= window) continue;
        const first = bisectLeft(times, time - window);
        const last = bisectRight(times, time + window);
        const slice = values.slice(first, last);
        if (value < maxOf(slice) || first + slice.indexOf(value) !== i) continue;
        const base = value - (value - lo) * AUTO_CAL.BELL_DROP_FRACTION;
        const tolerance = (value - lo) * AUTO_CAL.BELL_TOLERANCE_FRACTION;
        let sides = 0;
        for (const step of [-1, 1]) {
            let j = i;
            let lowest = value;
            while (j + step >= 0 && j + step < values.length && Math.abs(times[j + step] - time) <= AUTO_CAL.BELL_SIDE_S) {
                j += step;
                if (values[j] > lowest + tolerance) break;
                lowest = Math.min(lowest, values[j]);
                if (values[j] <= base) {
                    sides += 1;
                    break;
                }
            }
        }
        if (sides === 2) {
            peaks.push([value, time]);
            last_time = time;
        }
    }
    return peaks;
}

function suggest_calibration_with_reason(values, times, start_time, unlimited_time, race_time_sec, min_lap_ms,
                                         min_lap_behavior, min_first_crossing_ms, lap_limit = 0) {
    if (values.length !== times.length) return [null, NoSuggestion.NO_HISTORY];
    const race_end = !unlimited_time && race_time_sec ? start_time + race_time_sec : Infinity;
    const kv = [], kt = [];
    for (let i = 0; i < values.length; i++)
        if (start_time <= times[i] && times[i] <= race_end) kv.push(values[i]), kt.push(times[i]);
    values = kv;
    times = kt;
    if (values.length < 3) return [null, NoSuggestion.NO_HISTORY];
    let [found, reason] = _suggest_from(values, times, start_time, unlimited_time, race_time_sec, min_lap_ms,
                                        min_lap_behavior, min_first_crossing_ms, lap_limit);
    if (reason === NoSuggestion.NO_GATE_PASSES) {
        const peaks = _clean_peaks(values, times);
        const lo = minOf(values);
        if (peaks.length) {
            const median = numSort(peaks.map(p => p[0]))[fdiv(peaks.length, 2)];
            const passes = peaks.filter(([value]) => value >= lo + (median - lo) * AUTO_CAL.BELL_PASS_FRACTION);
            if (passes.length >= AUTO_CAL.TYPICAL_LAP_MIN_CROSSINGS) {
                let weakest = minOf(passes.map(p => p[0]));
                const typical_lap = numSort(zipPairs(passes).map(([[, a], [, b]]) => b - a))[fdiv(passes.length - 1, 2)] * 1000;
                if ((min_lap_ms || AUTO_CAL.DEFAULT_MIN_LAP_MS) > typical_lap * AUTO_CAL.MIN_LAP_TOO_LONG_FRACTION)
                    min_lap_ms = typical_lap / 2;
                const window = AUTO_CAL.CLEAN_PEAK_WINDOW_S * 1000;
                const clean_stamps = peaks.map(([, time]) => (time - start_time) * 1000);
                const crossings = level => {
                    const exit_level = level - Math.max(AUTO_CAL.MIN_EXIT_GAP, jsRound(level * AUTO_CAL.MIN_EXIT_GAP_OF_ENTER));
                    return compute_laps(values, times, start_time, level, exit_level, unlimited_time, race_time_sec,
                                        min_lap_ms, 0, min_first_crossing_ms).filter(lap => !lap.open).map(lap => lap.lap_time_stamp);
                };
                let floor = weakest;
                let above = crossings(floor);
                while (floor - 1 > lo) {
                    const below = crossings(floor - 1);
                    const added = below.filter(stamp => above.every(other => Math.abs(stamp - other) > window));
                    if (added.some(stamp => clean_stamps.every(clean => Math.abs(stamp - clean) > window) ||
                                            minOf(above.map(other => Math.abs(stamp - other))) < typical_lap / 2))
                        break;
                    floor -= 1;
                    above = below;
                }
                weakest = minOf(peaks.filter(([value]) => value >= floor).map(p => p[0]).concat([weakest]));
                const enter = weakest - Math.max(AUTO_CAL.BELL_ENTER_MIN, jsRound(weakest * AUTO_CAL.BELL_ENTER_FRACTION));
                [found] = _suggest_from(values, times, start_time, unlimited_time, race_time_sec, min_lap_ms,
                                        min_lap_behavior, min_first_crossing_ms, lap_limit, [enter, passes.length]);
                if (found) reason = null;
            }
        }
    }
    if (found)
        found = _cut_bad_crossings(found, values, times, start_time, unlimited_time, race_time_sec, min_lap_ms,
                                   min_lap_behavior, min_first_crossing_ms, lap_limit);
    return [found, reason];
}

function _cut_bad_crossings(found, values, times, start_time, unlimited_time, race_time_sec, min_lap_ms,
                            min_lap_behavior, min_first_crossing_ms, lap_limit) {
    const lo = minOf(values);
    const min_gap = Math.min(min_lap_ms || AUTO_CAL.DEFAULT_MIN_LAP_MS, AUTO_CAL.DEFAULT_MIN_LAP_MS) / 1000;
    values = values.slice();
    for (let round = 0; round < AUTO_CAL.CUT_ROUNDS; round++) {
        const good = found.passes.filter(p => p[2]).map(p => p[1]);
        if (!good.length) break;
        const weakest = minOf(good);
        const target = weakest - jsRound(Math.min(weakest * AUTO_CAL.PEAK_MARGIN_FRACTION, (weakest - lo) * AUTO_CAL.PEAK_MARGIN_SPAN_FRACTION));
        if (found.enter_at <= target) break;
        const pass_times = found.passes.map(p => p[0]);
        let cut = [];
        for (const enter of down(found.band[0] - 1, target - 1)) {
            const exit_at = enter - Math.max(1, jsRound((enter - lo) * AUTO_CAL.SCAN_EXIT_FRACTION));
            const laps = compute_laps(values, times, start_time, enter, exit_at, unlimited_time, race_time_sec, 0, 0, min_first_crossing_ms)
                .filter(lap => !lap.deleted && !lap.late && !lap.open);
            const nw = laps.filter(lap => !pass_times.some(t => lap.crossingStart <= t && t <= lap.crossingEnd));
            if (!nw.length) continue;
            if (nw.some(lap => pass_times.some(t => Math.abs(start_time + lap.lap_time_stamp / 1000 - t) < min_gap)) ||
                nw.some(lap => _clean_peak(values, times, lo, lap) && lap.crossingEnd - lap.crossingStart <= AUTO_CAL.MAX_PASS_CROSSING_S))
                break;
            cut = nw;
            break;
        }
        if (!cut.length) break;
        for (const lap of cut) {
            const span = [];
            for (let i = 0; i < times.length; i++) {
                const time = times[i];
                if (lap.crossingStart - min_gap <= time && time <= lap.crossingEnd + min_gap &&
                    pass_times.every(t => Math.abs(time - t) > min_gap / 2))
                    span.push(i);
            }
            const low = minOf(span.map(i => values[i]));
            for (const i of span) values[i] = low;
        }
        const [again] = _suggest_from(values, times, start_time, unlimited_time, race_time_sec, min_lap_ms,
                                      min_lap_behavior, min_first_crossing_ms, lap_limit);
        if (!again) break;
        found = again;
    }
    return found;
}

function _suggest_from(values, times, start_time, unlimited_time, race_time_sec, min_lap_ms,
                       min_lap_behavior, min_first_crossing_ms, lap_limit, fixed = null) {
    const lo = minOf(values), hi = maxOf(values);
    if (hi - lo < AUTO_CAL.MIN_SPAN) return [null, NoSuggestion.WEAK_SIGNAL];
    const laps_for = (enter, exit_at) => {
        const laps = compute_laps(values, times, start_time, enter, exit_at, unlimited_time, race_time_sec,
                                  min_lap_ms, min_lap_behavior, min_first_crossing_ms);
        if (lap_limit) _mark_after_lap_limit(laps, lap_limit);
        _mark_trailing_noise(laps, min_lap_ms, (times[times.length - 1] - start_time) * 1000);
        if (unlimited_time) _mark_landing(laps);
        return laps;
    };
    const pass_count = laps => laps.filter(lap => !_after_race(lap)).length - _count_noise_crossings(laps, min_lap_ms);
    let runs = [];
    for (const enter of down(hi - 1, lo + AUTO_CAL.BAND_MARGIN)) {
        const laps = laps_for(enter, enter - Math.max(1, jsRound((enter - lo) * AUTO_CAL.SCAN_EXIT_FRACTION)));
        const crossing_stamps = laps.filter(lap => (!lap.deleted || lap.noise) && !_after_race(lap)).map(lap => lap.lap_time_stamp);
        if (runs.length && runs[runs.length - 1].count === crossing_stamps.length) runs[runs.length - 1].low = enter;
        else runs.push({count: crossing_stamps.length, high: enter, low: enter, stamps: crossing_stamps});
    }
    runs = runs.filter(run => run.count >= AUTO_CAL.TYPICAL_LAP_MIN_CROSSINGS);
    if (runs.length) {
        let widestRun = runs[0];
        for (const run of runs) if (run.high - run.low > widestRun.high - widestRun.low) widestRun = run;
        const [typical_lap, regular] = _regular_lap_times(widestRun.stamps);
        if (regular && (min_lap_ms || AUTO_CAL.DEFAULT_MIN_LAP_MS) > typical_lap * AUTO_CAL.MIN_LAP_TOO_LONG_FRACTION)
            min_lap_ms = typical_lap / 2;
    }
    const scan = new Map();
    const plateaus = [];
    let run = null;
    for (const enter of down(hi - 1, lo + AUTO_CAL.BAND_MARGIN)) {
        const laps = laps_for(enter, enter - Math.max(1, jsRound((enter - lo) * AUTO_CAL.SCAN_EXIT_FRACTION)));
        scan.set(enter, laps);
        if (!laps.length || !_crossings_usable(laps, true)) {
            run = null;
            continue;
        }
        const noise = _count_noise_crossings(laps, min_lap_ms);
        const count = laps.filter(lap => !_after_race(lap)).length - noise;
        if (run && run.count === count && run.noise === noise) {
            run.low = enter;
        } else if (run && run.high === run.low && plateaus.length > 1 && run.count === count &&
                   noise === 0 && plateaus[plateaus.length - 2].count === count && plateaus[plateaus.length - 2].noise === 0 &&
                   plateaus[plateaus.length - 2].low === enter + 2) {
            plateaus.pop();
            run = plateaus[plateaus.length - 1];
            run.low = enter;
        } else {
            run = {count, noise, high: enter, low: enter};
            plateaus.push(run);
        }
    }
    const widest = plateaus.length ? maxOf(plateaus.map(p => p.high - p.low)) : 0;
    let band = null;
    const stamps = laps => laps.filter(lap => !lap.deleted && !_after_race(lap)).map(lap => lap.lap_time_stamp);
    const trailing_only = (lower, upper) => {
        const upper_stamps = stamps(upper);
        const extra = stamps(lower).filter(s => upper_stamps.every(u => Math.abs(s - u) > AUTO_CAL.HOLESHOT_MATCH_S * 1000));
        return !!(unlimited_time && extra.length && extra.length * 2 < upper_stamps.length && minOf(extra) > maxOf(upper_stamps));
    };
    const clean_peak = lap => _clean_peak(values, times, lo, lap);
    const messy_only = (lower, upper) => {
        const upper_stamps = stamps(upper);
        const extra = lower.filter(lap => !lap.deleted && !_after_race(lap) &&
                                          upper_stamps.every(u => Math.abs(lap.lap_time_stamp - u) > AUTO_CAL.HOLESHOT_MATCH_S * 1000));
        return extra.length > 0 && !extra.some(lap => clean_peak(lap));
    };
    for (const p of plateaus) {
        if (p.high - p.low >= widest * AUTO_CAL.WIDE_FRACTION && (band === null || (p.count > band.count &&
                !trailing_only(scan.get(p.high), scan.get(band.high)) &&
                !messy_only(scan.get(p.high), scan.get(band.high)))))
            band = p;
    }
    const too_narrow = b => b === null || ((b.high - b.low < Math.max(AUTO_CAL.MIN_BAND, (hi - lo) * AUTO_CAL.MIN_BAND_FRACTION)) && (
        b.high - b.low < Math.max(AUTO_CAL.MIN_BAND, (b.high - lo) * AUTO_CAL.MIN_REGULAR_BAND_FRACTION) ||
        b.noise > b.count * AUTO_CAL.NARROW_BAND_NOISE_FRACTION ||
        !_regular_lap_times(stamps(scan.get(b.high)))[1]));
    if (too_narrow(band)) {
        const joined = [];
        for (const p of plateaus) {
            const lj = joined[joined.length - 1];
            if (lj && lj.crossings === p.count + p.noise && lj.low === p.high + 1)
                joined[joined.length - 1] = Object.assign({}, lj, {low: p.low, count: Math.min(lj.count, p.count), noise: Math.max(lj.noise, p.noise)});
            else
                joined.push(Object.assign({}, p, {crossings: p.count + p.noise}));
        }
        const wide = joined.filter(p => p.high - p.low >= Math.max(AUTO_CAL.MIN_BAND, (hi - lo) * AUTO_CAL.MIN_BAND_FRACTION));
        band = wide.length ? wide[0] : null;
        if (band === null) {
            if (fixed === null || !scan.has(fixed[0])) return [null, NoSuggestion.NO_GATE_PASSES];
            band = {count: fixed[1], noise: 0, high: fixed[0], low: fixed[0]};
        }
    }
    const good = lap => clean_peak(lap) && lap.crossingEnd - lap.crossingStart <= AUTO_CAL.MAX_PASS_CROSSING_S;
    const counted = laps => laps.filter(lap => !lap.deleted && !_after_race(lap));
    const bandIndex = plateaus.findIndex(p => sameDict(p, band));
    const band_in_plateaus = bandIndex >= 0;
    const band_stamps_all = band_in_plateaus ? stamps(scan.get(band.low)) : [];
    const median_gap = pass_stamps => {
        const gaps = numSort(zipPairs(pass_stamps).map(([a, b]) => b - a));
        return gaps.length ? gaps[fdiv(gaps.length, 2)] : 0;
    };
    const band_cadence = median_gap(band_stamps_all);
    let cadence = band_cadence;
    const spaced = (lap, laps) => counted(laps).filter(other => other !== lap)
        .every(other => Math.abs(other.lap_time_stamp - lap.lap_time_stamp) >= cadence * AUTO_CAL.STEP_SPACING_FRACTION);
    const steady = p => {
        const ref = stamps(scan.get(p.low));
        for (let e = p.low; e <= p.high; e++) {
            const se = stamps(scan.get(e));
            if (se.length !== ref.length) return false;
            if (!se.every(s => minOf(ref.map(r => Math.abs(s - r))) <= AUTO_CAL.HOLESHOT_MATCH_S * 1000)) return false;
        }
        return true;
    };
    if (band_in_plateaus && counted(scan.get(band.high)).every(lap => good(lap))) {
        let base = stamps(scan.get(band.low));
        let low = band.low;
        let count = band.count;
        let step = null;
        let gained = false;
        const ended_early = unlimited_time || times[times.length - 1] - start_time < race_time_sec - AUTO_CAL.EARLY_END_S;
        for (const p of plateaus.slice(bandIndex + 1)) {
            if (p.high !== low - 1 || p.count < count) break;
            const laps = scan.get(p.low);
            const kept = laps.filter(lap => !lap.deleted || lap.noise);
            if (laps.some(lap => lap.noise && !kept.some(other => other !== lap && !other.noise &&
                    Math.abs(other.lap_time_stamp - lap.lap_time_stamp) <= AUTO_CAL.DOUBLE_WINDOW_S * 1000)))
                break;
            const added = counted(laps).filter(lap => base.every(b => Math.abs(lap.lap_time_stamp - b) > AUTO_CAL.HOLESHOT_MATCH_S * 1000));
            if (!band_cadence) cadence = counted(laps).length >= 3 ? median_gap(stamps(laps)) : 0;
            const below = scan.has(p.low - 1) ? scan.get(p.low - 1) : laps;
            const split = lap => below.some(other => (!other.deleted || other.noise) &&
                0 < Math.abs(other.lap_time_stamp - lap.lap_time_stamp) && Math.abs(other.lap_time_stamp - lap.lap_time_stamp) <= AUTO_CAL.DOUBLE_WINDOW_S * 1000);
            const cl = counted(laps);
            const last = cl.length ? cl[cl.length - 1] : null;
            if (added.length && ended_early && added.every(lap => lap === last && (times[times.length - 1] - start_time) * 1000 - lap.lap_time_stamp < cadence))
                break;
            if (band_stamps_all.length === 2 && cadence === band_cadence) {
                for (const lap of added) {
                    const t = lap.lap_time_stamp;
                    const bs = base.filter(b => b < t), as = base.filter(b => b > t);
                    const before = bs.length ? maxOf(bs) : null;
                    const after = as.length ? minOf(as) : null;
                    if (before !== null && after !== null && good(lap) && !split(lap) &&
                        Math.min(t - before, after - t) >= Math.max(t - before, after - t) * AUTO_CAL.STEP_SPACING_FRACTION)
                        cadence = (after - before) / 2;
                }
            }
            const checked = band_cadence ? added : cadence ? counted(laps) : [];
            if (added.length && !added.some(lap => good(lap) && !split(lap))) {
                low = p.low;
                count = p.count;
                base = stamps(laps);
                continue;
            }
            if (added.length && !checked.every(lap => spaced(lap, laps))) break;
            gained = gained || added.length > 0;
            low = p.low;
            count = p.count;
            base = stamps(laps);
            if (gained && cadence && steady(p) && p.noise === 0 && p.count > band.count && p.high - p.low + 1 >= AUTO_CAL.MIN_BAND)
                step = p;
        }
        if (step && band.low - step.low >= (band.high - band.low) * AUTO_CAL.STEP_REACH_FRACTION) band = step;
    }
    let enter = band.low + jsRound((band.high - band.low) * AUTO_CAL.BAND_POSITION);
    const peaks = scan.get(enter).filter(lap => !lap.deleted && !_after_race(lap) && lap.peak_rssi !== undefined).map(lap => lap.peak_rssi);
    if (peaks.length) {
        const weakest = minOf(peaks);
        const margin = Math.min(weakest * AUTO_CAL.PEAK_MARGIN_FRACTION, (weakest - lo) * AUTO_CAL.PEAK_MARGIN_SPAN_FRACTION);
        const target = weakest - jsRound(margin);
        let lowest = band.low;
        const band_stamps = stamps(scan.get(band.high));
        const minKey = minOf([...scan.keys()]);
        const tk = Math.max(target, minKey);
        const target_laps = scan.has(tk) ? scan.get(tk) : [];
        const bad = lap => !good(lap) || target_laps.some(other => (!other.deleted || other.noise) &&
            0 < Math.abs(other.lap_time_stamp - lap.lap_time_stamp) && Math.abs(other.lap_time_stamp - lap.lap_time_stamp) <= AUTO_CAL.DOUBLE_WINDOW_S * 1000);
        while (lowest - 1 > target && scan.has(lowest - 1) && _crossings_usable(scan.get(lowest - 1), true)) {
            const core = _without_doubles(scan.get(lowest - 1)).filter(lap => (!lap.deleted || lap.noise) && !_after_race(lap));
            const extra = core.filter(lap => minOf(band_stamps.map(s => Math.abs(lap.lap_time_stamp - s))) > AUTO_CAL.DOUBLE_WINDOW_S * 1000);
            if (core.length - extra.length !== band_stamps.length || !extra.every(lap => bad(lap))) break;
            lowest -= 1;
        }
        if (lowest === band.low) lowest = jsRound((band.low + band.high) / 2);
        enter = Math.max(lowest, Math.min(enter, target));
    }
    if (!_has_early_crossing(scan.get(enter))) {
        const base_score = _score_calibration(scan.get(enter), min_lap_ms);
        for (const e of down(band.low - 1, band.low - AUTO_CAL.HOLESHOT_SEARCH - 1)) {
            if (!scan.has(e)) break;
            if (pass_count(scan.get(e)) === band.count + 1 && _adds_holeshot_only(scan.get(e), scan.get(enter)) &&
                _crossings_usable(scan.get(e)) && _score_calibration(scan.get(e), min_lap_ms) <= base_score) {
                enter = e;
                break;
            }
        }
    }
    const structural = new Map();
    let best_exit = null;
    let best_score = Infinity;
    const min_gap = Math.max(AUTO_CAL.MIN_EXIT_GAP, jsRound((enter - lo) * AUTO_CAL.MIN_EXIT_GAP_FRACTION));
    const window = AUTO_CAL.DOUBLE_WINDOW_S * 1000;
    const first_gap = Math.max((enter - lo) * AUTO_CAL.EXIT_GAP_FRACTION,
                               Math.min((hi - lo) * AUTO_CAL.EXIT_SPAN_FRACTION, (enter - lo) * AUTO_CAL.EXIT_SPAN_CAP_FRACTION));
    const first_stamps = numSort(laps_for(enter, enter - jsRound(first_gap))
        .filter(lap => (!lap.deleted || lap.noise) && !_after_race(lap)).map(lap => lap.lap_time_stamp));
    let doubles = [];
    for (const [a, b] of zipPairs(first_stamps)) {
        if (b - a <= window) {
            if (doubles.length && doubles[doubles.length - 1][1] === a) doubles[doubles.length - 1] = [doubles[doubles.length - 1][0], b];
            else doubles.push([a, b]);
        }
    }
    if (first_stamps.every(s => doubles.some(([a, b]) => a <= s && s <= b))) doubles = [];
    const scored = laps => laps.filter(lap => !doubles.some(([a, b]) => a - window <= lap.lap_time_stamp && lap.lap_time_stamp <= b + window));
    for (const skip_late of [false, true]) {
        for (const exit_at of down(enter - min_gap, lo)) {
            const laps = scored(laps_for(enter, exit_at));
            if (!_crossings_usable(laps, skip_late) || pass_count(laps) < band.count - doubles.length) continue;
            structural.set(exit_at, _score_calibration(laps, min_lap_ms, false));
            const score = _score_calibration(laps, min_lap_ms);
            if (score < best_score) {
                best_score = score;
                best_exit = exit_at;
            }
        }
        if (best_exit !== null) break;
    }
    if (best_exit === null) return [null, NoSuggestion.NO_CLEAN_EXIT];
    let top = best_exit;
    while (structural.get(top + 1) === structural.get(best_exit)) top += 1;
    let bottom = best_exit;
    while (structural.get(bottom - 1) === structural.get(best_exit)) bottom -= 1;
    const countedLaps = laps_for(enter, best_exit).filter(lap => !lap.deleted && !_after_race(lap));
    const lows = [];
    for (const [prev, lap] of zipPairs(countedLaps)) {
        let m = Infinity, anyT = false;
        for (let i = 0; i < times.length; i++) {
            if (prev.crossingEnd < times[i] && times[i] < lap.crossingStart) {
                anyT = true;
                if (values[i] < m) m = values[i];
            }
        }
        if (anyT) lows.push(m);
    }
    lows.sort((x, y) => x - y);
    const floor = lows.length >= AUTO_CAL.TYPICAL_LAP_MIN_CROSSINGS ? Math.max(lo, lows[fdiv(lows.length, 4)]) : lo;
    const gap = Math.max((enter - floor) * AUTO_CAL.EXIT_GAP_FRACTION,
                         Math.min((hi - floor) * AUTO_CAL.EXIT_SPAN_FRACTION, (enter - floor) * AUTO_CAL.EXIT_SPAN_CAP_FRACTION));
    let exit_at = Math.max(bottom, Math.min(top - jsRound((enter - lo) * AUTO_CAL.EXIT_TOP_MARGIN_FRACTION), enter - jsRound(gap)));
    const keep = fixed && band.low === fixed[0] ? pass_count(scored(laps_for(enter, best_exit))) * (1 - AUTO_CAL.BELL_PASS_LOSS_FRACTION) : 0;
    const highest_clean = limit => {
        for (const exit_value of down(limit, lo)) {
            const st = structural.has(exit_value) ? structural.get(exit_value) : Infinity;
            if ((bottom <= exit_value && exit_value <= top || st <= structural.get(best_exit)) &&
                (!keep || pass_count(scored(laps_for(enter, exit_value))) >= keep))
                return exit_value;
        }
        return null;
    };
    const wanted = highest_clean(Math.min(exit_at, enter - Math.ceil(enter * AUTO_CAL.MIN_EXIT_GAP_OF_ENTER)));
    const fallback = highest_clean(Math.min(exit_at, enter - Math.ceil(enter * AUTO_CAL.MIN_EXIT_GAP_OF_ENTER_FALLBACK)));
    if (wanted !== null) exit_at = wanted;
    else if (hi - lo >= AUTO_CAL.FALLBACK_MIN_SPAN && fallback !== null && fallback - lo >= AUTO_CAL.MIN_EXIT_GAP) exit_at = fallback;
    else return [null, NoSuggestion.NO_CLEAN_EXIT];
    const laps = laps_for(enter, exit_at);
    const split = laps_for(enter, enter - jsRound(gap)).filter(lap => (!lap.deleted || lap.noise) && !_after_race(lap))
        .map(lap => start_time + lap.lap_time_stamp / 1000);
    const double = lap => {
        const inside = split.filter(t => lap.crossingStart <= t && t <= lap.crossingEnd);
        return zipPairs(inside).some(([a, b]) => b - a <= AUTO_CAL.DOUBLE_WINDOW_S);
    };
    if (laps.filter(lap => !lap.deleted && !_after_race(lap)).every(lap => double(lap) || lap.crossingEnd - lap.crossingStart > AUTO_CAL.MAX_PASS_CROSSING_S))
        return [null, NoSuggestion.NO_GATE_PASSES];
    const passes = laps.filter(lap => !lap.deleted && !_after_race(lap) && lap.peak_rssi !== undefined)
        .map(lap => [start_time + lap.lap_time_stamp / 1000, lap.peak_rssi,
                     !double(lap) && lap.crossingEnd - lap.crossingStart <= AUTO_CAL.MAX_PASS_CROSSING_S && clean_peak(lap)]);
    return [{enter_at: enter, exit_at, laps, passes, lap_count: laps.filter(lap => !lap.deleted).length, band: [band.low, band.high]}, null];
}

// _replacement_laps / _with_lap_times: 提案 (または再計算) の周回 + 今の手動 (1) と API (4) の周回
function replacement_laps(suggested_laps, current_laps) {
    let laps = suggested_laps.map(lap => ({lap_time_stamp: lap.lap_time_stamp, peak_rssi: lap.peak_rssi !== undefined ? lap.peak_rssi : null,
                                          source: 2, deleted: !!lap.deleted}));
    laps = laps.concat(current_laps.filter(lap => lap.source === 1 || lap.source === 4)
        .map(lap => ({lap_time_stamp: lap.lap_time_stamp, peak_rssi: lap.peak_rssi !== undefined ? lap.peak_rssi : null,
                      source: lap.source, deleted: !!lap.deleted})));
    return with_lap_times(laps);
}

function with_lap_times(laps) {
    laps = laps.slice().sort((a, b) => a.lap_time_stamp - b.lap_time_stamp);
    let last_stamp = null;
    for (const lap of laps) {
        if (lap.deleted) {
            lap.lap_time = 0;
        } else {
            lap.lap_time = last_stamp !== null ? lap.lap_time_stamp - last_stamp : lap.lap_time_stamp;
            last_stamp = lap.lap_time_stamp;
        }
    }
    return laps;
}

return {AUTO_CAL, NoSuggestion, compute_laps, suggest_calibration_with_reason, replacement_laps, with_lap_times};
})();
if (typeof module !== 'undefined') module.exports = RHCalibration;
