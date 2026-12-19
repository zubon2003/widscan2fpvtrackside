"""RotorHazard の calibration.py で、合成した RSSI 履歴の結果 (参照) を作る。

    python make_reference.py <RotorHazard の src/server/calibration.py> [件数] [--noisy] [-o cases.json]

calibration.py は Calibration クラスより前 (純粋な関数) だけを読み込む。サーバのモジュールは空のものに置き換える。
履歴は RotorHazard の PeakNadirHistory のように不規則な間隔 (0.02〜0.2 秒) で、通過の山・二重の山・弱い通過・
単発のノイズを入れる。--noisy はノイズを大きく、通過の数を 1〜20 にする (提案が出ない場合も作るため)。
"""
import argparse
import json
import math
import random
import sys
import types


def load_calibration(path):
    src = open(path, encoding='utf-8').read()
    src = src[:src.index('class Calibration:')]
    for name in ['RHUtils', 'frequencies', 'eventmanager', 'filtermanager', 'gevent', 'Results', 'Database', 'RHRace', 'FlaskAppObj']:
        sys.modules[name] = types.ModuleType(name)
    sys.modules['eventmanager'].Evt = None
    sys.modules['RHUtils'].catchLogExceptionsWrapper = lambda f: f
    sys.modules['filtermanager'].Flt = None

    class LapSource:
        REALTIME, MANUAL, RECALC, AUTOMATIC, API = range(5)
    sys.modules['Database'].LapSource = LapSource
    sys.modules['RHRace'].RaceStatus = None
    sys.modules['FlaskAppObj'].APP = None
    g = {'__name__': 'calibration'}
    exec(compile(src, path, 'exec'), g)
    return g


def make_trace(seed, noisy):
    r = random.Random(seed)
    floor = r.randint(30, 70)
    peak = r.randint(floor + 25, 200)
    lap = r.uniform(4, 14)
    n = r.randint(1, 20) if noisy else r.randint(3, 14)
    sigma = r.choice([4, 10, 18] if noisy else [1, 3, 6])
    spike = 0.06 if noisy else 0.01
    start = 1000.0
    passes = []
    pt = start + r.uniform(1, 6)
    for _ in range(n):
        weak = int((peak - floor) * r.choice([0.1, 0.3, 0.5]))
        passes.append((pt, peak - r.randint(0, weak), r.random() < 0.15))   # (時刻, 山の高さ, 二重の山)
        pt += lap * r.uniform(0.8, 1.25)
    end = pt + r.uniform(0, 6)
    t = start - 2
    times, values = [], []
    while t < end:
        v = floor + r.gauss(0, sigma)
        for p, pk, double in passes:
            w = r.uniform(0.25, 0.5)
            v = max(v, floor + (pk - floor) * math.exp(-((t - p) / w) ** 2))
            if double:
                v = max(v, floor + (pk - floor) * 0.9 * math.exp(-((t - p - 0.5) / w) ** 2))
        if r.random() < spike:
            v += r.randint(10, 60)
        times.append(round(t, 4))
        values.append(int(max(1, min(254, round(v)))))
        t += r.uniform(0.02, 0.2)
    return values, times, start


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('calibration_py')
    ap.add_argument('count', type=int, nargs='?', default=300)
    ap.add_argument('--noisy', action='store_true')
    ap.add_argument('-o', '--out', default='cases.json')
    a = ap.parse_args()
    g = load_calibration(a.calibration_py)
    cases = []
    for seed in range(a.count):
        values, times, start = make_trace(seed, a.noisy)
        min_lap = random.Random(seed + 99).choice([0, 3000, 10000])
        # FPVTrackside のレース (Connector のセカンダリ形式): 時間無制限、MinLapBehavior 0、MinFirstCrossing 0
        res, reason = g['suggest_calibration_with_reason'](values, times, start, True, 0, min_lap, 0, 0, 0)
        laps = g['compute_laps'](values, times, start, 120, 100, True, 0, min_lap, 0, 0)
        cases.append({
            'seed': seed, 'values': values, 'times': times, 'start': start, 'min_lap': min_lap,
            'suggestion': None if not res else {
                'enter_at': res['enter_at'], 'exit_at': res['exit_at'], 'band': res['band'],
                'stamps': [round(l['lap_time_stamp'], 3) for l in res['laps'] if not l['deleted']]},
            'reason': reason,
            'laps_120_100': [[round(l['lap_time_stamp'], 3), l['deleted'], bool(l.get('open'))] for l in laps],
        })
    json.dump(cases, open(a.out, 'w'))
    reasons = {}
    for c in cases:
        reasons[c['reason'] or 'suggested'] = reasons.get(c['reason'] or 'suggested', 0) + 1
    print('{} cases -> {} ({})'.format(len(cases), a.out, ', '.join('{} {}'.format(v, k) for k, v in reasons.items())))


if __name__ == '__main__':
    main()
