// ボード配線・動作パラメータ。必要に応じて書き換えてください。
#pragma once

// ---- Widscan58 (XIAO ESP32-C5) との UART (P4 側) ----
// P4 の GPIO マトリクスで任意のピンに割り当て可能。ヘッダーに出ている空きピンを選ぶ。
// Ethernet(28-31,34,35,49-52) / USB(24-27) / UART0コンソール(37,38) は避ける。
// TinyRH と同じ中継基板では C5 側が GPIO23 (C5 の RX) / GPIO24 (C5 の TX)。Widscan58 の既定 (TX=11, RX=12) から
// USB で一度だけ "GPIO 23 RX" "GPIO 24 TX" "GPIO SAVE" を送って変えておく (README)
#define C5_UART_NUM        UART_NUM_1
#define C5_UART_TX_GPIO    20   // P4 TX -> C5 RX (xiaoc5: GPIO23)
#define C5_UART_RX_GPIO    21   // P4 RX <- C5 TX (xiaoc5: GPIO24)
#define WS_BAUD            921600       // Widscan58 のホスト UART
#define WS_REPLY_TIMEOUT_MS 20          // 1 回の読み取りの応答を待つ時間
#define WS_BOOT_MS         1500         // C5 の電源を入れてから話しかけるまで
#define UPDATE_INTERVAL_MS 100          // 全席を 1 回読んでから次までの間 (RotorHazard の RH_UPDATE_INTERVAL の既定 0.1 秒)

// 起動直後に何もしない時間 (ms)。Ethernet・SD・C5 の電流が一度に重ならないようにする
#define BOOT_IDLE_MS       1000
// C5 の電源スイッチの GPIO (-1 = 使わない)。中継基板 v3 では GPIO22 (ヘッダー 32 番): High で電源が入り、Low で切れる。
// 基板にプルダウンがあるので、ここで High にするまで C5 の電源は切れている (P4 が先に起動する)。
// 電源が切れている間は P4 の TX をハイインピーダンスにする (C5 への回り込み防止)
#define C5_POWER_GPIO          22
#define C5_POWER_CYCLE_AFTER_MS 5000    // 応答がこれだけないと電源を入れ直す
#define C5_POWER_OFF_MS        1000     // 電源を切っておく時間 (XIAO の 5V が抜けきるまで)
#define C5_POWER_CYCLE_INTERVAL_MS 15000   // 入れ直しの最短間隔

// ---- Ethernet (Waveshare ESP32-P4-ETH / IP101GRI) ----
// RMII データピンと 50MHz 参照クロック(GPIO50)は IDF の P4 既定値を使用
#define ETH_MDC_GPIO       31
#define ETH_MDIO_GPIO      52
#define ETH_PHY_RST_GPIO   51
#define ETH_PHY_ADDR       1

// ---- ネットワーク ----
#define HOSTNAME_PREFIX    "ws2ts"        // ホスト名の既定のプレフィックス (Web 画面で変更可)。ws2ts-primary.local / ws2ts-split<N>.local
#define NVS_NAMESPACE      "ws2t"         // 役割・レースの通し番号 (受信の設定は ws_node.cpp の "ws58")
#define USE_STATIC_IP      0            // 1 で下の固定IPを使用
// DHCP が優先。リンクアップからこれだけたってもアドレスが取れなければ 169.254.x.x (MAC から決める) を使う。
// lwIP の AutoIP は DHCP のアドレスを後から上書きすることがあるので使わない。
// DHCP は取ったアドレスの重複確認 (ACD) があり、リンクアップから 7〜10 秒かかる (実測)
#define DHCP_FALLBACK_MS   20000
// 169.254.x.x の間、Trackside も Web も これだけ来なければ DHCP を取り直してみる (取れなければ同じ 169.254 に戻る)
#define DHCP_RETRY_IDLE_MS 30000
#define STATIC_IP          "192.168.1.50"
#define STATIC_NETMASK     "255.255.255.0"
#define STATIC_GW          "192.168.1.1"

// ---- RotorHazard エミュレーション ----
#define HTTP_PORT          5000         // FPVTrackside の RotorHazard の既定ポート
#define CONNECTOR_VERSION  "1.2.1"      // 合わせてある Connector-FPVTrackSide の版 (ts_server_info の plugin_version)
#define RH_VERSION_STRING  "4.6.0-ws58" // ts_server_info の release_version
#define HEARTBEAT_MS       100          // RotorHazard の heartbeat と同じ 0.1 秒

// ---- 受信既定値 (初回のみ。以後は NVS 保存値) ----
#define DEFAULT_GAIN       45           // Widscan58 の GAIN MANUAL (0..83)。Widscan58 の既定と同じ
#define DEFAULT_ENTER      125          // EnterAt (0..255、RotorHazard と同じ目盛り)。Widscan58 の既定と同じ
#define DEFAULT_EXIT       105          // ExitAt。Widscan58 の既定と同じ

// ---- microSD (Waveshare ESP32-P4-ETH: SDMMC slot0 = GPIO39-44 固定, 電源 = LDO4 + GPIO45 Low) ----
#define SD_ENABLE          1
#define SD_LDO_CHAN        4
#define SD_PWR_EN_GPIO     45           // Low で SD に 3.3V を供給 (Q1)
#define SD_MOUNT           "/sdcard"
#define SD_POWER_SETTLE_MS 250          // SD の電源を入れてからマウントまで待つ時間
// 4 本 (20MHz / 10MHz) では書き込みで CRC エラーになった (読み込みは正常)。1 本なら 20MHz / 10MHz / 5MHz /
// 400kHz とも書ける (2026-10-16、/api/sdtest)。記録は数 KB/s なので余裕をみて 10MHz・1 本にする
#define SD_FREQ_KHZ        10000        // SD のクロック
#define SD_BUS_WIDTH       1            // データ線の本数 (1 or 4)
#define SD_RACE_DIR        "/sdcard/races"

