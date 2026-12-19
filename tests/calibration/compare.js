// make_reference.py が作った参照と、firmware/main/calibration.js の結果を比べる。
//   node compare.js [cases.json]
// suggest_calibration_with_reason (EnterAt / ExitAt / band / 数えた周回の時刻、または理由) と
// compute_laps (EnterAt 120 / ExitAt 100 の周回) が全部同じなら終了コード 0。
'use strict';
const path = require('path');
const C = require(path.join(__dirname, '..', '..', 'firmware', 'main', 'calibration.js'));
const cases = require(path.resolve(process.argv[2] || 'cases.json'));
const r3 = v => Math.round(v * 1000) / 1000;
let bad = 0;
for (const c of cases) {
    const [res, reason] = C.suggest_calibration_with_reason(c.values, c.times, c.start, true, 0, c.min_lap, 0, 0, 0);
    const js = res ? {enter_at: res.enter_at, exit_at: res.exit_at, band: res.band,
                      stamps: res.laps.filter(l => !l.deleted).map(l => r3(l.lap_time_stamp))} : null;
    const laps = C.compute_laps(c.values, c.times, c.start, 120, 100, true, 0, c.min_lap, 0, 0)
        .map(l => [r3(l.lap_time_stamp), l.deleted, !!l.open]);
    const same = JSON.stringify(js) === JSON.stringify(c.suggestion) && (res !== null || reason === c.reason) &&
                 JSON.stringify(laps) === JSON.stringify(c.laps_120_100);
    if (!same) {
        bad++;
        if (bad <= 5) console.log('DIFF seed', c.seed, '\n  python', JSON.stringify(c.suggestion), c.reason, '\n  js    ', JSON.stringify(js), reason);
    }
}
console.log(`${cases.length - bad} / ${cases.length} identical`);
process.exit(bad ? 1 : 0);
