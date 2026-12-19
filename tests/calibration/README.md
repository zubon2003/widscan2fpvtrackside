# calibration.js の確認

`firmware/main/calibration.js`（RotorHazard の `calibration.py` の JS 版）が、元の Python と同じ結果になるかを確かめる。
RotorHazard の `calibration.py` が変わったら、移植を直したうえでこれを流す。

```
git clone --depth 1 --branch v4.6.0-beta.1 https://github.com/RotorHazard/RotorHazard.git
python make_reference.py RotorHazard/src/server/calibration.py 300
node compare.js
python make_reference.py RotorHazard/src/server/calibration.py 400 --noisy
node compare.js
```

- `make_reference.py`: 合成した RSSI 履歴を Python の `suggest_calibration_with_reason` と `compute_laps` に通して `cases.json` に書く。
  `--noisy` はノイズを大きく、通過の数を 1〜20 にする（提案が出ない `no_gate_passes` の場合も入る）。
- `compare.js`: 同じ入力を `calibration.js` に通し、EnterAt / ExitAt / band / 数えた周回の時刻（または提案が出ない理由）と、
  EnterAt 120 / ExitAt 100 の周回が全部同じなら終了コード 0。

2026-12-19（RotorHazard v4.6.0-beta.1）: 300 件と `--noisy` 400 件（うち 16 件は no_gate_passes）ですべて一致。
