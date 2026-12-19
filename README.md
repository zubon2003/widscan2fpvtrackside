# wildscan2fpvtrackside（ws2trackside）

TinyRH と同じ構成（Waveshare ESP32-P4-ETH + XIAO ESP32-C5）で、C5 の受信ファームを
[Widscan58](https://github.com/CapnBry/widscan58)（CapnBry、GPL-3.0）にした FPVTrackside 用のラップタイマー。
略称は ws2trackside（画面・FPVTrackside に名乗る名前）。ホスト名は `ws2ts-primary` / `ws2ts-split1`〜`3`。P4 は FPVTrackside から見て
RotorHazard + Connector-FPVTrackSide プラグインに見える。RotorHazard サーバーは要らない。

```
XIAO ESP32-C5 (Widscan58)  --UART 921600, RotorHazard ノードプロトコル-->  ESP32-P4 (このファーム)  --LAN-->  FPVTrackside
  8 席の RSSI と通過の検出                                                 RotorHazard の処理 (ws2ts-primary.local:5000)
```

TinyRH（C5MK 版）とは別のプロジェクト。C5MK のコードも、TinyRH の自前の検出・校正の処理も含まない。

## RotorHazard との対応

P4 の処理は RotorHazard v4.6.0-beta.1 と Connector-FPVTrackSide 1.2.1 に合わせてある（自前の処理は持たない）。

| 処理 | RotorHazard の元 | ここ（`firmware/main`） |
|---|---|---|
| ノードの読み方 | `RHInterface.update`（0.1 秒ごと、READ_LAP_PASS_STATS + READ_LAP_EXTREMUMS、読み取り時刻 = 応答 − 往復の半分） | `ws_node.cpp` |
| 周回の検出・RSSI 履歴 | `BaseHardwareInterface.process_lap_stats / process_history / process_updates / PeakNadirHistory` | `ws_node.cpp` |
| 周回の受け付け | `RHRace.add_lap`（Connector はセカンダリ形式: 最小ラップ 0、時間無制限） | `race.cpp` |
| FPVTrackside とのイベント | Connector-FPVTrackSide（`ts_lap_data`, `ts_race_stage/stop/abort/reset`, `ts_race_marshal_waveform/update`, `ts_race_marshal`, lean mode） | `race.cpp` |
| レースの保存 | `RHRace.save`（席ごとに history_values / history_times / enter_at / exit_at / frequency / laps） | `race.cpp` → SD の `races/<id>.json` と `.hist` |
| 保存したレース | データベース（SavedRaceMeta / SavedPilotRace / SavedRaceLap）、`RHData.resave_pilotrun`、Connector の `_resolve_pilotrun` | `saved_race.cpp` |
| heartbeat | `get_heartbeat_json`（0.1 秒ごと） | `race.cpp` |
| マーシャルの再計算 | `calibration.compute_laps`（= マーシャル画面の computeLaps） | `calibration.js` |
| Auto Adjust | `calibration.suggest_calibration_with_reason` | `calibration.js` |
| Adaptive Calibration（レース開始時に EnterAt/ExitAt を入れる） | `Calibration.auto_calibrate / find_best_calibration_values`（Connector がヒートを設定したとき） | `race.cpp`（`ts_race_stage`）、`saved_race.cpp`（索引） |

`calibration.js` は Python の元と同じ結果になることを確かめてある（`tests/calibration`、合成した RSSI 履歴 700 件で一致）。
RotorHazard の部分は MIT License。

RotorHazard にないもの: Widscan58 のゲイン（テキストコマンド `GAIN MANUAL`）、Primary / Split の役割と Sync to Splits、C5 の電源の入れ直し。

### ファイル（`firmware/main`）

| ファイル | 中身 |
|---|---|
| `ws_node.cpp` | Widscan58 との UART（RotorHazard のノード処理） |
| `race.cpp` | レース（RHRace）と Connector-FPVTrackSide のイベント、heartbeat |
| `saved_race.cpp` | 保存したレース（SD）の読み書き |
| `sio.cpp` | Socket.IO（Engine.IO v4）サーバ |
| `web_api.cpp`, `web_ui.h`, `web_marshal.h`, `calibration.js` | 校正画面・マーシャル画面と API |
| `server.cpp` | HTTP サーバ（URI の登録、httpd タスクへの仕事の受け渡し） |
| `recorder.cpp`, `sd_store.c` | microSD |
| `role.c` | Primary / Split の役割とホスト名 |
| `eth_init.c` | Ethernet（DHCP、なければ 169.254.x.x）と mDNS |
| `json_util.cpp` | JSON の小物 |
| `config.h` | ピン・ネットワーク・既定値 |

## 準備

### 1. C5 に Widscan58 を書き込む
Chrome / Edge で https://capnbry.github.io/widscan58/ を開き、XIAO ESP32-C5 を USB でつないで「Flash device」。

### 2. C5 のホスト UART のピンを変える（一度だけ、USB で）
TinyRH と同じ中継基板では C5 の GPIO23 が RX、GPIO24 が TX。Widscan58 の既定（TX=GPIO11, RX=GPIO12）から変える。
USB でつないだまま、Widscan58 の Web 画面か `tools/widscan58cli.py`（Widscan58 のリポジトリ）で次の 3 つを送る:

```
GPIO 23 RX
GPIO 24 TX
GPIO SAVE
```

（例: `python tools/widscan58cli.py cmd "GPIO 23 RX"`）。Widscan58 は最後にデータが来たポートに返事をするので、基板に戻す前に USB の Web 画面は閉じる。

### 3. P4 に書き込む
```
cd firmware
idf.py build flash        # ESP-IDF v6.0.2
```
Windows では IDF のツールのパスが長すぎてヘッダーが見つからなくなる。短いジャンクション（例 `C:\esp\t` → `%USERPROFILE%\.espressif`）を作り、
PowerShell で `IDF_TOOLS_PATH` をそこに向けてから `export.ps1` を実行する。

## FPVTrackside 設定
Timing System → RotorHazard、Host = `ws2ts-primary.local`（または P4 の IP）、Port = 5000。マーシャル（波形）を使うには Sync Pilot Names をオン。

区間ゲートを足すときは、もう 1 台の校正画面の上の **Role** で `Split 1`〜`3` を選ぶ（P4 が再起動し、アドレスが `ws2ts-split1.local` などになる）。
Trackside で RotorHazard のタイマーをもう 1 つ追加し、Role = **Split** にする。Primary の画面の **Sync to Splits** でゲインを揃えられる。

ホスト名のプレフィックス（既定 `ws2ts`）は校正画面の **Name** で変えられる（英小文字・数字・`-`、20 文字まで。P4 が再起動する）。
同じ LAN に別の組を置くときに使う。Sync to Splits は自分と同じプレフィックスの Split を探すので、組の中では揃える。

## 画面
- `http://ws2ts-primary.local:5000/` 校正: 席ごとの RSSI（0.1 秒ごと）、EnterAt / ExitAt（RotorHazard と同じ 0〜255）、ノードのピークとナディア。
- `http://ws2ts-primary.local:5000/marshal` マーシャル: RotorHazard のマーシャル画面と同じ操作（Recalculate、Auto Adjust、周回の削除・復活・追加、Save Laps、EnterAt/ExitAt をノードへ）。
  Auto Adjust は RotorHazard の Minimum Lap Time を使う（画面の Min lap、RotorHazard の既定は 10 秒）。
- **Adaptive calibration**（校正画面、既定オン。RotorHazard の calibrationMode）: FPVTrackside がレースを始めると、席ごとに
  保存済みのレース（削除していない周回があるもの）から、新しい順に「同じパイロット・同じ席・同じ周波数」、なければ「同じ席・同じ周波数」の
  EnterAt / ExitAt を入れる。マーシャル画面で Auto Adjust して保存すれば、そのパイロットの次のレースからその値になる。

## マニュアル
使い方は [docs/manual.md](docs/manual.md)。

## テスト
`tests/calibration`: `calibration.js` と RotorHazard の Python（`calibration.py`）の比較。手順は中の README。

## 状態
- 2026-12-19: 実機で確認: Widscan58 0.9.3 との接続（API 36、8 席、0.1 秒ごと、通信エラー 0）、FPVTrackside との接続・周回の送信・レースの保存、
  Auto sync to Splits の送信（PC の偽 Split で）。未確認: Split の受信側、2 台での区間計時、Adaptive Calibration で値が入る所、マーシャルの保存。

## ライセンス
GPL-3.0（[LICENSE](LICENSE)）。Widscan58 と同じ。Widscan58 のファーム自体は含まない（シリアル越しに使うだけ）。
`firmware/main/calibration.js` は RotorHazard（MIT License）の calibration.py の移植。その他の利用: ESP-IDF（Apache-2.0）、cJSON（MIT）。
