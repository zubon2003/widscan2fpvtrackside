# ws2trackside 取扱説明書

ws2trackside は、FPVTrackside 用のラップタイマーです。Waveshare ESP32-P4-ETH（以下 P4）と、Widscan58 を書き込んだ XIAO ESP32-C5（以下 C5）でできています。
FPVTrackside からは、RotorHazard に Connector-FPVTrackSide プラグインを入れたものに見えます。RotorHazard のサーバー（Raspberry Pi など）は要りません。

- 最大 8 人（8 席）
- 周回の判定・保存・マーシャル（周回の修正）・Auto Adjust・Adaptive Calibration は RotorHazard v4.6 と同じ処理
- 区間ゲート（Split）を最大 3 台まで足せる

---

## 1. 構成

```
XIAO ESP32-C5 (Widscan58)  ──UART 921600──  ESP32-P4-ETH (ws2trackside)  ──LAN──  FPVTrackside の PC
   8 席の RSSI と通過の検出                    RotorHazard の処理 / Web 画面 (ポート 5000)
```

| 部品 | 役割 |
|---|---|
| XIAO ESP32-C5 | 受信機。Widscan58（CapnBry、GPL-3.0）が 8 つの周波数の RSSI を測り、通過を見つける |
| Waveshare ESP32-P4-ETH | RotorHazard の処理、FPVTrackside との通信、Web 画面、microSD への保存 |
| 中継基板（TinyRH と同じ） | P4 と C5 をつなぐ。P4 GPIO20 → C5 GPIO23、P4 GPIO21 ← C5 GPIO24、P4 GPIO22 で C5 の電源を入り切り |
| microSD（FAT32） | レースの保存（マーシャル・Adaptive Calibration に使う）。なくても計時はできる |

C5 の電源は P4 が入れます。ws2trackside を書き込んだ P4 でないと C5 は動きません（C5 に USB をつなげば C5 だけは動きます）。

---

## 2. 準備（最初の 1 回）

### 2.1 C5 に Widscan58 を書き込む

Chrome か Edge で https://capnbry.github.io/widscan58/ を開き、C5 を USB でつないで「Flash device」を押します。

esptool で書き込むこともできます。Web 画面と同じ 4 つのファイルを、`firmware/manifest.json` に書いてある場所に書き込みます。

```
esptool --chip esp32c5 -p COMx -b 921600 write-flash --flash-mode keep --flash-freq keep --flash-size keep \
  0x2000 bootloader.bin 0x8000 partitions.bin 0xf000 ota_data_initial.bin 0x20000 firmware.bin
```

### 2.2 C5 のピンを中継基板に合わせる

Widscan58 の既定のピン（TX=GPIO11、RX=GPIO12）を、中継基板のピンに変えます。
C5 を USB でつないだまま、シリアル（921600 bps、改行は `\n`）で次の 3 行を送ります。返事はそれぞれ `OK` です。

```
GPIO 23 RX
GPIO 24 TX
GPIO SAVE
```

`GPIO?` を送ると今の設定がわかります。23 番目が `R`、24 番目が `T` なら合っています。

> シリアルを開くときは DTR / RTS をオフにしてください。
> Widscan58 は、最後にデータが来たポートに返事をします。中継基板で使うときは、C5 の USB を外すか、USB からは何も送らないでください。

### 2.3 P4 に ws2trackside を書き込む

```
cd firmware
idf.py -p COMx build flash        # ESP-IDF v6.0.2
```

Windows ではツールのパスが長すぎてビルドが失敗することがあります。短いジャンクション（例: `C:\esp\t` → `%USERPROFILE%\.espressif`）を作り、
PowerShell で `IDF_TOOLS_PATH` をそこに向けてから `export.ps1` を実行してください。

### 2.4 microSD

**FAT32** でフォーマットしたカードを使います。**exFAT は使えません**（ESP-IDF が対応していないためです。挿しても「No SD」になり、中身は消えません）。
Windows 標準のフォーマットでは 32GB を超えるカードに FAT32 を選べないので、Rufus などを使ってください。

### 2.5 組み立てと起動

1. C5 を中継基板に挿す
2. P4 に LAN ケーブルと microSD を挿す
3. P4 に電源を入れる（USB-C）

約 10 秒で起動します。LAN に DHCP があればアドレスをもらい、なければ 20 秒後に 169.254.x.x を使います（4. を参照）。

---

## 3. FPVTrackside の設定

Timing Settings で RotorHazard のタイマーを追加します。

| 項目 | 値 |
|---|---|
| Timing System | RotorHazard |
| Role | Primary |
| Host | `ws2ts-primary.local`（つながらなければ P4 の IP） |
| Port | 5000 |
| Sync Pilot Names | オン（マーシャル・Adaptive Calibration に使う） |

つながると、FPVTrackside のログに `RotorHazardTimingSystem: Connected` が出て、校正画面の「FPVTrackside clients」が 1 になります。
周波数は FPVTrackside から送られます（P4 で設定する必要はありません）。

> **周回にならないときは、まずパイロットのチャンネルと VTX の周波数を確かめてください。**
> FPVTrackside は、パイロットがいない周波数の通過を捨てます。校正画面で山が出ているのに周回にならないときは、たいていこれが原因です。

---

## 4. アドレス

| 役割 | アドレス |
|---|---|
| Primary | `http://ws2ts-primary.local:5000/` |
| Split 1〜3 | `http://ws2ts-split1.local:5000/` 〜 `ws2ts-split3.local` |

`ws2ts` の部分（プレフィックス）は校正画面の **Name** で変えられます（5.1）。

DHCP がない（PC と直結など）ときは 169.254.*a*.*b* になります。*a* = 1 + （MAC アドレスの 5 番目のバイト ÷ 254 の余り）、*b* = MAC アドレスの 6 番目のバイト です。
MAC アドレスは USB のシリアルログの起動時に出ます（例: `e8:f6:0a:e8:02:80` → `169.254.3.128`）。

---

## 5. 校正画面（`/`）

### 5.1 上の帯

| 表示・操作 | 説明 |
|---|---|
| **Role** | Primary / Split 1〜3。変えると P4 が再起動し、アドレスが変わる（レース中は変えられない） |
| **Name** + Apply | ホスト名のプレフィックス（既定 `ws2ts`）。英小文字・数字・`-`、20 文字まで（先頭と末尾に `-` は不可）。変えると再起動する。同じ LAN に別の組を置くときに、組ごとに変える |
| Widscan58: … | C5 の状態。`API 36 0.9.3` ならつながっている。`select / bad / write` は通信の失敗回数（ふつうは 0）。`power cycles` は C5 から返事がなく電源を入れ直した回数 |
| FPVTrackside clients | FPVTrackside の接続数 |
| Race | ready（待機）/ staging / racing / done と周回数。`(Prevent Race Saving)` は FPVTrackside の lean mode |
| **Gain** + Apply | Widscan58 の受信ゲイン（0〜83、既定 45）。`sent` なら C5 に届いている。近距離で山が 253 に張り付くときは下げる（例: 15〜30） |
| **Adaptive calibration** | 6.3 を参照（既定オン） |
| **Sync to Splits** | （Primary のみ）ゲインを Split に送る |
| **Auto sync Enter/Exit to Splits** | （Primary のみ）7.3 を参照（既定オフ） |
| SD OK / No SD | microSD の状態 |
| Marshal → | マーシャル画面へ |

### 5.2 席のカード

周波数が設定された席ごとに、0.1 秒ごとの RSSI のグラフが出ます。

- 値は RotorHazard と同じ 0〜255（Widscan58 では 4 = 1 dB）
- **赤い線 = EnterAt**、**黄色い線 = ExitAt**。ドラッグして離すと保存されます。数値を入れて **Save** でも保存できます
- 点線はノードのピークとナディア（周波数を変えると測り直し）
- 通過中（RSSI が EnterAt を超えてから ExitAt を下回るまで）はカードの枠が緑
- カードの下に直近の通過（ピークの高さ、レース開始からの時刻、周回にしたかどうか）

### 5.3 EnterAt / ExitAt の決め方

1. ドローンをゲートから離れた所でホバリングさせ、RSSI の高さを見る（ExitAt はこれより上）
2. ゲートを通過させ、山の高さを見る（EnterAt はこれより下）
3. EnterAt を山の少し下に、ExitAt を EnterAt より 10〜20 下に置く

レースの後なら、マーシャル画面の **Auto Adjust** で RotorHazard に計算させるのが簡単です（6.2）。

---

## 6. マーシャル画面（`/marshal`）

保存したレースの RSSI の記録を見て、周回を直します。RotorHazard のマーシャル画面と同じ操作です。

### 6.1 基本の流れ

1. 上の一覧からレースを選び、席（パイロット）のボタンを押す
2. グラフ（RSSI と EnterAt / ExitAt）と周回の一覧を見る
3. 直す（下の表）
4. **Save Laps** で保存。直した周回は FPVTrackside にも送られる（Primary のみ）

| 操作 | 説明 |
|---|---|
| EnterAt / ExitAt の欄 | このレースの判定に使う値 |
| **Recalculate** | 上の値で周回を数え直す（RotorHazard の compute_laps）。手で足した周回は残る |
| **Auto Adjust** | RSSI の記録から EnterAt / ExitAt を計算し、数え直す（6.2） |
| **Load from Node** | 今の P4 の値を欄に読み込む |
| **Save EnterAt/ExitAt to Node** | 欄の値を P4 の今の設定にする |
| Min lap (s) | 最小ラップ（Auto Adjust が使う。RotorHazard の既定は 10 秒） |
| **Add lap** | オンにしてグラフをクリックした所に周回を足す（もう一度押すとオフ） |
| Delete / Restore | 周回を消す・戻す |
| **Discard Changes** | 保存前の変更を捨てる |
| **Download JSON** | この席のデータをダウンロード |

起動直後は P4 が SD のレースを読んでいる途中のことがあり、一覧に「Reading races on the SD card...」と出ます。数秒で全部出ます。

### 6.2 Auto Adjust

RotorHazard 4.6 の自動校正です。このパイロットの RSSI の記録から、周回が一番きれいに数えられる EnterAt / ExitAt を探します。
提案が出ないとき（通過が少ない、ノイズが多いなど）は理由が出ます。結果を見て **Save Laps** で保存してください。

### 6.3 Adaptive Calibration（レースのたびに自動）

RotorHazard の Adaptive Calibration（calibrationMode）と同じです。校正画面のチェックボックスで入り切りします（既定オン）。

FPVTrackside がパイロット付きでレースを始めると、席ごとに保存済みのレースから値を探して EnterAt / ExitAt に入れます。

1. 同じパイロット・同じ席・同じ周波数で、周回（削除していないもの）がある、いちばん新しいレース
2. なければ、同じ席・同じ周波数のいちばん新しいレース（パイロットは問わない）
3. どちらもなければ変えない（パイロットのいない席も変えない）

パイロットは FPVTrackside のパイロット ID（なければコールサイン）で見分けます。

**使い方**: レースの後にマーシャル画面で Auto Adjust（または手で直す）→ Save Laps。そのパイロットが同じ席・同じ周波数で飛ぶ次のレースから、その値が入ります。
lean mode（Prevent Race Saving）でも動きますが、レースが保存されないので値は増えません。

---

## 7. 区間ゲート（Split）

### 7.1 Split を足す

1. 2 台目の ws2trackside を同じ LAN につなぐ
2. その校正画面の **Role** で `Split 1` を選ぶ（再起動し、`ws2ts-split1.local` になる）
3. FPVTrackside で RotorHazard のタイマーをもう 1 つ追加し、Role = **Split**、Host = `ws2ts-split1.local`、Port = 5000

Split は FPVTrackside に「マーシャルなし」と名乗ります。マーシャルの修正は Primary だけで行います。

### 7.2 Sync to Splits（ゲイン）

Primary の **Sync to Splits** を押すと、Primary のゲインを Split 1〜3 に送り、読み戻して確かめます。結果が横に出ます。

### 7.3 Auto sync Enter/Exit to Splits

Primary でオンにすると、FPVTrackside がパイロット付きでレースを始めるたびに（Adaptive Calibration の後に）、Primary の各席の EnterAt / ExitAt を Split 1〜3 に送ります。

- Split の席の並びは Primary と同じとは限らないので、**周波数で合わせます**
- オンにした時にも 1 回送ります
- 結果はチェックボックスの横に出ます（`Split 1: OK`、`No Split found (…)`、`is set to Primary` など）
- 送るまで約 1 秒かかりますが、ドローンは Primary の後に Split を通るので問題ありません
- Split は、Primary から値を受けてから 5 秒間は自分の Adaptive Calibration を行いません

Split は **Name**（プレフィックス）が Primary と同じものを探します。1 組の中ではプレフィックスを揃えてください。

---

## 8. 保存されるもの

### 8.1 microSD

`races/<レース ID>.json`（周回・EnterAt / ExitAt・パイロット）と `races/<レース ID>.hist`（RSSI の記録）。
FPVTrackside でレースを終えるか、次のレースを始めると保存されます（lean mode では保存しません）。
SD を空にするときは、PC で `races` フォルダの中身を消してください（TinyRH の SD もそのまま使えます）。

### 8.2 P4 の内部（電源を切っても残る）

| 内容 | 変え方 |
|---|---|
| Role、Name、Adaptive calibration、Auto sync | 校正画面 |
| 周波数、EnterAt / ExitAt、ゲイン | 校正画面・FPVTrackside |
| レースの通し番号 | 自動 |

---

## 9. 困ったとき

| 症状 | 確かめること |
|---|---|
| Widscan58: OFFLINE、`power cycles` が増える | C5 が中継基板に挿さっているか。C5 のピン設定（2.2）。C5 の USB から何か送っていないか |
| `ws2ts-primary.local` につながらない | LAN ケーブル。USB ログに `eth: Link up` と IP の行が出るか。IP で開いてみる。DHCP がないなら 169.254.x.x（4.） |
| 山は出るが周回にならない | パイロットのチャンネルと VTX の周波数が同じか（3.）。FPVTrackside のログに `LapData` が出ていれば ws2trackside は送っている |
| 山が 253 に張り付く | Gain を下げる |
| 通過が二重になる・取りこぼす | EnterAt / ExitAt の間を広げる・狭める。マーシャル画面の Auto Adjust |
| No SD | FAT32 か（exFAT は不可）。挿し直して再起動 |
| マーシャル画面の一覧が出ない | 起動直後は SD を読んでいる途中。数秒待つ |
| Auto sync が No Split found | Split の Role とプレフィックス。同じ LAN か |

USB のシリアルログ（P4 の USB-C、115200 bps）には、接続・通過・保存・Adaptive Calibration（`node N calibration: …`）・Auto sync（`splitsync: …`）の様子が出ます。

---

## 10. API（参考）

| URI | 内容 |
|---|---|
| `GET /api/state` | 状態（席ごとの RSSI・EnterAt / ExitAt、直近の通過、設定） |
| `GET /api/set?n=席&en=&ex=` | 席の EnterAt / ExitAt |
| `GET /api/set?gain=` / `f=周波数,…` | ゲイン / 周波数 |
| `GET /api/set?role=` / `prefix=` | 役割 / プレフィックス（保存して再起動） |
| `GET /api/set?adaptive=0|1` / `autosync=0|1` | Adaptive calibration / Auto sync |
| `GET /api/set?lv=周波数:enter:exit,…` | （Split のみ）Primary から EnterAt / ExitAt を受ける |
| `GET /api/races` | 保存したレースの一覧 |
| `GET /api/race?id=` / `/api/hist?id=` | レースの周回 / RSSI の記録 |
| `POST /api/marshal` | マーシャルの保存 |
| `/socket.io/` | FPVTrackside（Connector-FPVTrackSide と同じイベント） |

---

## ライセンス

GPL-3.0。`calibration.js` は RotorHazard（MIT License）の calibration.py の移植です。Widscan58 のファームは含みません（シリアル越しに使うだけです）。
