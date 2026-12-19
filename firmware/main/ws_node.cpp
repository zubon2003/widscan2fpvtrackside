// Widscan58 受信機との UART。ws_node.h を参照
//
// やり取りの形 (RotorHazard の src/interface/serial_node.py, RHInterface.py と同じ):
//   読み取り: コマンド 1 バイト → データ + チェックサム 1 バイト
//   書き込み: コマンド + データ + チェックサム (返事なし。読み戻して確かめる)
//   チェックサム = データの合計の下位 8 ビット (コマンドは含めない)。16 ビット値はビッグエンディアン
//   8 席は WRITE_CURNODE_INDEX で選び、READ_CURNODE_INDEX で確かめる (check_set_multi_node_index)
// ゲインは Widscan58 のテキストコマンド "GAIN MANUAL <0..83>" (RotorHazard にはない。Widscan58 の機能)
#include "ws_node.h"

#include <string.h>
#include <algorithm>
#include "config.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

namespace node {
namespace {

const char* TAG = "ws58";

// ---- コマンド (RotorHazard src/node/commands.h) ----
constexpr uint8_t READ_FREQUENCY = 0x03;
constexpr uint8_t READ_LAP_PASS_STATS = 0x0D;
constexpr uint8_t READ_LAP_EXTREMUMS = 0x0E;
constexpr uint8_t READ_REVISION_CODE = 0x22;
constexpr uint8_t READ_ENTER_AT_LEVEL = 0x31;
constexpr uint8_t READ_EXIT_AT_LEVEL = 0x32;
constexpr uint8_t READ_MULTINODE_COUNT = 0x39;
constexpr uint8_t READ_CURNODE_INDEX = 0x3A;
constexpr uint8_t READ_FW_VERSION = 0x3D;
constexpr uint8_t WRITE_FREQUENCY = 0x51;
constexpr uint8_t WRITE_ENTER_AT_LEVEL = 0x71;
constexpr uint8_t WRITE_EXIT_AT_LEVEL = 0x72;
constexpr uint8_t FORCE_END_CROSSING = 0x78;
constexpr uint8_t WRITE_CURNODE_INDEX = 0x7A;
constexpr uint8_t LAPSTATS_FLAG_CROSSING = 0x01;
constexpr uint8_t LAPSTATS_FLAG_PEAK = 0x02;
constexpr uint16_t FREQ_OFF = 1111;        // RHInterface.set_frequency: API 24 以上で 0 (オフ) のとき送る値
constexpr int MAX_RETRY_COUNT = 4;         // RHInterface.py
constexpr int kOfflineFails = 10;          // 続けてこれだけ読めなければオフライン
constexpr int64_t kHistoryKeepUs = 60000000;   // process_history: レース中でなければ 60 秒分だけ残す

SemaphoreHandle_t lock;
struct Guard {
    Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
    ~Guard() { xSemaphoreGive(lock); }
};

// RotorHazard の Node のうち、ここで使うもの
struct Node {
    uint16_t frequency = 0;            // 0 = オフ
    uint8_t enterAt = DEFAULT_ENTER, exitAt = DEFAULT_EXIT;
    bool dirtyFreq = true, dirtyLevels = true, forceEnd = false;
    int nodeLapId = -1;
    bool lapCheckPending = false;      // rh_lap_check_pending
    uint8_t currentRssi = 0, nodePeak = 0, nodeNadir = 0, passPeak = 0, passNadir = 0;
    uint16_t loopTime = 0;
    bool crossing = false;
    double lapTimestamp = 0;
    std::vector<uint8_t> historyValues;
    std::vector<double> historyTimes;
    bool historyGap = false;           // history_gap_flag
    double historyGapSettle = -1;      // history_gap_settle_time
    double lastReadOk = -1;            // last_read_ok_time
    uint32_t readCount = 0, readRate = 0;
};
Node nodes[kNodes];
RaceStatus raceStatus = kReady;
int wantGain = DEFAULT_GAIN, sentGain = -1;
bool dirtyGain = true;
bool online, txOn;
uint32_t powerCycles;
int api;
char fwVersion[17];
Counters counters;
QueueHandle_t passQ;

double monotonic() { return esp_timer_get_time() / 1e6; }

// ---- NVS (RotorHazard ではプロファイルに当たる) ----
void saveSettings() {
    uint16_t f[kNodes];
    uint8_t en[kNodes], ex[kNodes];
    int g;
    {
        Guard l;
        for (int i = 0; i < kNodes; ++i) f[i] = nodes[i].frequency, en[i] = nodes[i].enterAt, ex[i] = nodes[i].exitAt;
        g = wantGain;
    }
    nvs_handle_t h;
    if (nvs_open("ws58", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "freq", f, sizeof f);
    nvs_set_blob(h, "enter8", en, sizeof en);
    nvs_set_blob(h, "exit8", ex, sizeof ex);
    nvs_set_i32(h, "gain", g);
    nvs_commit(h);
    nvs_close(h);
}

void loadSettings() {
    nvs_handle_t h;
    if (nvs_open("ws58", NVS_READONLY, &h) != ESP_OK) return;
    uint16_t f[kNodes] = {};
    uint8_t en[kNodes], ex[kNodes];
    size_t sz = sizeof f;
    if (nvs_get_blob(h, "freq", f, &sz) == ESP_OK)
        for (int i = 0; i < kNodes; ++i) nodes[i].frequency = (f[i] >= kMinMhz && f[i] <= kMaxMhz) ? f[i] : 0;
    sz = sizeof en;
    if (nvs_get_blob(h, "enter8", en, &sz) == ESP_OK)
        for (int i = 0; i < kNodes; ++i) nodes[i].enterAt = en[i];
    sz = sizeof ex;
    if (nvs_get_blob(h, "exit8", ex, &sz) == ESP_OK)
        for (int i = 0; i < kNodes; ++i) nodes[i].exitAt = ex[i];
    int32_t g;
    if (nvs_get_i32(h, "gain", &g) == ESP_OK) wantGain = g;
    nvs_close(h);
}

// ---- UART (serial_node.py の read_block / write_block) ----
uint8_t sum8(const uint8_t* d, int n) {
    unsigned s = 0;
    for (int i = 0; i < n; ++i) s += d[i];
    return (uint8_t)s;
}

double ioRequest, ioResponse;   // 最後の読み取りの要求・応答の時刻 (node.io_request / io_response)

bool readOnce(uint8_t cmd, uint8_t* out, int n) {
    uint8_t buf[24];
    uart_flush_input(C5_UART_NUM);
    const double a = monotonic();
    uart_write_bytes(C5_UART_NUM, &cmd, 1);
    const int got = uart_read_bytes(C5_UART_NUM, buf, n + 1, pdMS_TO_TICKS(WS_REPLY_TIMEOUT_MS));
    const double b = monotonic();
    if (got != n + 1 || sum8(buf, n) != buf[n]) return false;
    memcpy(out, buf, n);
    ioRequest = a;
    ioResponse = b;
    return true;
}

// read_block: 失敗したら 25ms 置いて、最大 MAX_RETRY_COUNT 回やり直す
bool readBlock(uint8_t cmd, uint8_t* out, int n, int retries = MAX_RETRY_COUNT) {
    for (int k = 0; k <= retries; ++k) {
        if (readOnce(cmd, out, n)) return true;
        ++counters.badReads;
        if (k < retries) vTaskDelay(pdMS_TO_TICKS(25));
    }
    return false;
}

void writeBlock(uint8_t cmd, const uint8_t* data, int n) {
    uint8_t buf[8];
    buf[0] = cmd;
    memcpy(buf + 1, data, n);
    buf[n + 1] = sum8(data, n);
    uart_write_bytes(C5_UART_NUM, buf, n + 2);
    uart_wait_tx_done(C5_UART_NUM, pdMS_TO_TICKS(10));
}

// Widscan58 のテキストコマンド。返事の 1 行 (OK ... / ERR ...) を out に入れる
bool textCmd(const char* line, char* out, size_t outSize) {
    uart_flush_input(C5_UART_NUM);
    uart_write_bytes(C5_UART_NUM, line, strlen(line));
    uart_write_bytes(C5_UART_NUM, "\n", 1);
    size_t k = 0;
    const int64_t until = esp_timer_get_time() + 300000;
    while (esp_timer_get_time() < until) {
        uint8_t c;
        if (uart_read_bytes(C5_UART_NUM, &c, 1, pdMS_TO_TICKS(20)) != 1) continue;
        if (c == '\n') break;
        if (c != '\r' && k + 1 < outSize) out[k++] = (char)c;
    }
    out[k] = 0;
    return !strncmp(out, "OK", 2);
}

// ---- 席の選択 (serial_node.py の check_set_multi_node_index) ----
int curIndex = -1;

bool selectNode(int i) {
    if (curIndex == i) return true;
    for (int tries = 0; tries <= MAX_RETRY_COUNT * 5; ++tries) {
        const uint8_t v = (uint8_t)i;
        writeBlock(WRITE_CURNODE_INDEX, &v, 1);
        uint8_t r;
        if (readBlock(READ_CURNODE_INDEX, &r, 1, 0) && r == i) {
            curIndex = i;
            return true;
        }
    }
    ++counters.selectFails;
    curIndex = -1;
    return false;
}

// set_and_validate_value_16 / _8: 書いて読み戻す。最大 MAX_RETRY_COUNT+1 回
bool setValidate16(uint8_t wcmd, uint8_t rcmd, uint16_t v) {
    const uint8_t d[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    for (int k = 0; k <= MAX_RETRY_COUNT; ++k) {
        writeBlock(wcmd, d, 2);
        uint8_t r[2];
        if (readBlock(rcmd, r, 2, 0) && ((r[0] << 8) | r[1]) == v) return true;
    }
    ++counters.writeFails;
    return false;
}

bool setValidate8(uint8_t wcmd, uint8_t rcmd, uint8_t v) {
    for (int k = 0; k <= MAX_RETRY_COUNT; ++k) {
        writeBlock(wcmd, &v, 1);
        uint8_t r;
        if (readBlock(rcmd, &r, 1, 0) && r == v) return true;
    }
    ++counters.writeFails;
    return false;
}

// 変わった設定を送る (RHInterface._check_restore_node_settings / set_frequency / set_enter_at_level ...)
void restoreSettings(int i) {
    bool df, dl, fe;
    uint16_t f;
    uint8_t en, ex;
    {
        Guard l;
        Node& n = nodes[i];
        df = n.dirtyFreq, dl = n.dirtyLevels, fe = n.forceEnd;
        f = n.frequency, en = n.enterAt, ex = n.exitAt;
        n.dirtyFreq = n.dirtyLevels = n.forceEnd = false;
    }
    if (df) {
        const bool ok = setValidate16(WRITE_FREQUENCY, READ_FREQUENCY, f ? f : FREQ_OFF);
        Guard l;
        if (ok) {
            // set_frequency: 周波数を変えたらピーク・ナディアを測り直す
            nodes[i].nodePeak = nodes[i].nodeNadir = 0;
        } else {
            nodes[i].dirtyFreq = true;
        }
    }
    if (dl) {
        const bool ok = setValidate8(WRITE_ENTER_AT_LEVEL, READ_ENTER_AT_LEVEL, en) &&
                        setValidate8(WRITE_EXIT_AT_LEVEL, READ_EXIT_AT_LEVEL, ex);
        if (!ok) {
            Guard l;
            nodes[i].dirtyLevels = true;
        }
    }
    if (fe) {
        const uint8_t z = 0;
        writeBlock(FORCE_END_CROSSING, &z, 1);   // force_end_crossing: set_value_8(FORCE_END_CROSSING, 0)
    }
    if (df || dl) {
        Guard l;
        Node& n = nodes[i];
        // 接続が切れた後の履歴は、設定を戻してから再開する (history_gap_settle_time)
        if (n.historyGap && n.historyGapSettle < 0) n.historyGapSettle = monotonic();
    }
}

void applyGain() {
    int g;
    {
        Guard l;
        if (!dirtyGain) return;
        dirtyGain = false;
        g = wantGain;
    }
    char line[32], reply[64];
    snprintf(line, sizeof line, "GAIN MANUAL %d", g);
    if (textCmd(line, reply, sizeof reply)) {
        Guard l;
        sentGain = g;
    } else {
        ESP_LOGW(TAG, "gain %d: \"%s\"", g, reply);
    }
    curIndex = -1;
}

// ---- PeakNadirHistory (BaseHardwareInterface.py) ----
struct PeakNadirHistory {
    int peakRssi = 0, peakFirstTime = 0, peakLastTime = 0;
    int nadirRssi = 0, nadirFirstTime = 0, nadirLastTime = 0;
};

// _addEntry: 直前の 2 つが同じ値なら最後の時刻だけ延ばす
void addEntry(Node& n, int value, double t) {
    const size_t len = n.historyValues.size();
    if (len >= 2 && n.historyValues[len - 1] == value && n.historyValues[len - 2] == value) {
        n.historyTimes[len - 1] = t;
    } else {
        n.historyValues.push_back((uint8_t)value);
        n.historyTimes.push_back(t);
    }
}

void addSpan(Node& n, int i, int value, int firstMs, int lastMs, double readtime, const char* what) {
    if (firstMs > lastMs) {
        addEntry(n, value, readtime - firstMs / 1000.0);
        addEntry(n, value, readtime - lastMs / 1000.0);
    } else if (firstMs == lastMs) {
        addEntry(n, value, readtime - lastMs / 1000.0);
    } else {
        ESP_LOGW(TAG, "Ignoring corrupted %s history times (%d < %d) on node %d", what, firstMs, lastMs, i + 1);
    }
}

void addHistory(Node& n, int i, const PeakNadirHistory& h, double readtime) {
    const auto peak = [&] { addSpan(n, i, h.peakRssi, h.peakFirstTime, h.peakLastTime, readtime, "peak"); };
    const auto nadir = [&] { addSpan(n, i, h.nadirRssi, h.nadirFirstTime, h.nadirLastTime, readtime, "nadir"); };
    if (h.peakRssi > 0) {
        if (h.nadirRssi > 0) {
            if (h.peakLastTime > h.nadirFirstTime) {
                peak();
                nadir();
            } else {
                nadir();
                peak();
            }
        } else {
            peak();
        }
    } else if (h.nadirRssi > 0) {
        nadir();
    }
}

// add_history_gap_entry
void addGapEntry(Node& n, int rssi, double t) {
    if (raceStatus != kDone && (n.historyTimes.empty() || t > n.historyTimes.back())) {
        n.historyValues.push_back((uint8_t)rssi);
        n.historyTimes.push_back(t);
    }
}

bool validRssi(int v) { return v > 0 && v < 255; }   // Node.is_valid_rssi (max_rssi_value = 255)

// ---- update() の 1 席分 (API 33 以上) ----
struct Update {
    int node;
    int lapId;
    double lapTimestamp;
};

bool readNode(int i, std::vector<Update>* upd) {
    uint8_t d[16];
    if (!readBlock(READ_LAP_PASS_STATS, d, 8)) return false;
    if (!readBlock(READ_LAP_EXTREMUMS, d + 8, 8)) return false;   // 2 つ目が読めなければこの席は飛ばす
    // 読み取りの時刻 = 応答 - 往復の半分 (最後の読み取り、つまり LAP_EXTREMUMS のもの)
    const double readtime = ioResponse - (ioResponse - ioRequest) / 2;
    ++counters.reads;

    Guard l;
    Node& n = nodes[i];
    ++n.readCount;
    n.lastReadOk = readtime;
    const int lapId = d[0];
    if (n.lapCheckPending) {   // 接続し直した後の最初の読み取り
        n.lapCheckPending = false;
        if (n.nodeLapId != -1 && lapId < n.nodeLapId) n.nodeLapId = -1;   // 周回数が戻った = ノードが再起動した
    }
    const int rssi = d[3];
    n.currentRssi = (uint8_t)rssi;   // 範囲外でも表示用に残す
    if (!validRssi(rssi)) {
        ++counters.badRssi;
        return true;
    }

    const int msVal = (d[1] << 8) | d[2];
    PeakNadirHistory h;
    const uint8_t flags = d[8];
    if (flags & LAPSTATS_FLAG_PEAK) {
        const int v = d[11];
        if (validRssi(v)) {
            h.peakRssi = v;
            h.peakFirstTime = (d[12] << 8) | d[13];               // 最初のピークからの ms
            h.peakLastTime = h.peakFirstTime - ((d[14] << 8) | d[15]);   // 最後のピークからの ms (API 33 以上は長さ)
        }
    } else {
        const int v = d[11];
        if (validRssi(v)) {
            h.nadirRssi = v;
            h.nadirFirstTime = (d[12] << 8) | d[13];
            h.nadirLastTime = h.nadirFirstTime - ((d[14] << 8) | d[15]);
        }
    }
    if (validRssi(d[4])) n.nodePeak = d[4];
    if (validRssi(d[5])) n.passPeak = d[5];
    n.loopTime = (uint16_t)((d[6] << 8) | d[7]);
    const bool cross = (flags & LAPSTATS_FLAG_CROSSING) != 0;
    if (validRssi(d[9])) n.passNadir = d[9];
    if (validRssi(d[10])) n.nodeNadir = d[10];

    // process_lap_stats
    n.crossing = cross;
    n.lapTimestamp = readtime - msVal / 1000.0;
    if (lapId != n.nodeLapId) upd->push_back({i, lapId, n.lapTimestamp});

    // process_history
    if (raceStatus == kReady && !n.historyTimes.empty()) {
        const double cutoff = monotonic() - kHistoryKeepUs / 1e6;
        size_t prune = 0;
        while (prune < n.historyTimes.size() && n.historyTimes[prune] < cutoff) ++prune;
        if (prune) {
            n.historyValues.erase(n.historyValues.begin(), n.historyValues.begin() + prune);
            n.historyTimes.erase(n.historyTimes.begin(), n.historyTimes.begin() + prune);
        }
    }
    if (raceStatus != kDone) addHistory(n, i, h, readtime);
    if (n.historyGap && n.historyGapSettle >= 0 && readtime >= n.historyGapSettle) {
        n.historyGap = false;
        addGapEntry(n, n.currentRssi, readtime);
    }
    return true;
}

// process_updates: 周回の時刻順に、最初の値 (node_lap_id == -1) は通過にしない
void processUpdates(std::vector<Update>& upd) {
    std::sort(upd.begin(), upd.end(), [](const Update& a, const Update& b) { return a.lapTimestamp < b.lapTimestamp; });
    for (const Update& u : upd) {
        Pass p;
        bool send;
        {
            Guard l;
            Node& n = nodes[u.node];
            send = n.nodeLapId != -1;
            p.node = (uint8_t)u.node;
            p.freq = n.frequency;
            p.peak = n.passPeak;
            p.timeS = u.lapTimestamp;
            n.nodeLapId = u.lapId;
        }
        if (send && xQueueSend(passQ, &p, 0) != pdTRUE) ESP_LOGW(TAG, "pass queue full");
    }
}

// ---- C5 の電源と TX ----
void txAttach(bool on) {
    if (on == txOn) return;
    if (on) {
        uart_set_pin(C5_UART_NUM, C5_UART_TX_GPIO, C5_UART_RX_GPIO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    } else {
        // 電源の切れた C5 に TX の High が回り込まないよう、ハイインピーダンスにする
        gpio_reset_pin((gpio_num_t)C5_UART_TX_GPIO);
        gpio_pullup_dis((gpio_num_t)C5_UART_TX_GPIO);
        gpio_pulldown_dis((gpio_num_t)C5_UART_TX_GPIO);
    }
    txOn = on;
}

void powerCycle() {
#if C5_POWER_GPIO >= 0
    txAttach(false);
    gpio_set_level((gpio_num_t)C5_POWER_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(C5_POWER_OFF_MS));
    gpio_set_level((gpio_num_t)C5_POWER_GPIO, 1);
    ++powerCycles;
    ESP_LOGW(TAG, "C5 power cycled (%u)", (unsigned)powerCycles);
#endif
    vTaskDelay(pdMS_TO_TICKS(WS_BOOT_MS));
    txAttach(true);
}

// ---- 接続 (serial_node.discover と RHInterface._init_node の必要な所) ----
bool connect() {
    uint8_t r[16];
    if (!readBlock(READ_REVISION_CODE, r, 2, 2)) return false;
    if (r[0] != 0x25) {
        ESP_LOGW(TAG, "not a RotorHazard node (revision 0x%02x%02x)", r[0], r[1]);
        return false;
    }
    const int a = r[1];
    if (a < 33) {
        ESP_LOGW(TAG, "node API %d not supported (33 or later needed)", a);
        return false;
    }
    uint8_t cnt = 0;
    if (!readBlock(READ_MULTINODE_COUNT, &cnt, 1)) return false;
    if (cnt < kNodes) ESP_LOGW(TAG, "node reports %u seats (expected %d)", cnt, kNodes);
    char fw[17] = {};
    if (readBlock(READ_FW_VERSION, r, 16)) memcpy(fw, r, 16);
    ESP_LOGI(TAG, "connected: API %d, %u seats, fw \"%s\"", a, cnt, fw);
    curIndex = -1;
    Guard l;
    api = a;
    memcpy(fwVersion, fw, sizeof fwVersion);
    for (Node& n : nodes) {
        n.dirtyFreq = n.dirtyLevels = true;
        n.lapCheckPending = true;
    }
    dirtyGain = true;
    return true;
}

// 接続が切れた: 履歴に切れた時刻の印を付ける (RHInterface.update の history_gap_flag)
void markLost() {
    Guard l;
    for (Node& n : nodes) {
        if (n.historyGap) continue;
        n.historyGap = true;
        n.historyGapSettle = -1;
        if (n.lastReadOk >= 0 && !n.historyTimes.empty()) addGapEntry(n, n.currentRssi, n.lastReadOk);
    }
}

void linkTask(void*) {
    int fails = 0;
    int64_t offlineSince = esp_timer_get_time(), lastReset = 0, lastKeepAlive = 0, rateSince = esp_timer_get_time();
    std::vector<Update> upd;
    upd.reserve(kNodes);
    for (;;) {
        const int64_t now = esp_timer_get_time();
        if (now - rateSince >= 1000000) {
            Guard l;
            for (Node& n : nodes) n.readRate = n.readCount, n.readCount = 0;
            rateSince = now;
        }

        if (!online) {
            if (connect()) {
                Guard l;
                online = true;
                fails = 0;
            } else {
#if C5_POWER_GPIO >= 0
                if (now - offlineSince >= C5_POWER_CYCLE_AFTER_MS * 1000LL && now - lastReset >= C5_POWER_CYCLE_INTERVAL_MS * 1000LL) {
                    lastReset = now;
                    powerCycle();
                }
#endif
                vTaskDelay(pdMS_TO_TICKS(200));
                continue;
            }
        }

        applyGain();
        upd.clear();
        bool any = false;
        for (int i = 0; i < kNodes; ++i) {
            bool dirty, enabled;
            {
                Guard l;
                dirty = nodes[i].dirtyFreq || nodes[i].dirtyLevels || nodes[i].forceEnd;
                enabled = nodes[i].frequency != 0;
            }
            if (!dirty && !enabled) continue;
            if (!selectNode(i)) {
                ++fails;
                continue;
            }
            restoreSettings(i);
            if (!enabled) continue;
            any = true;
            if (readNode(i, &upd)) fails = 0;
            else ++fails;
        }
        processUpdates(upd);
        if (!any && now - lastKeepAlive >= 500000) {
            // 席が 1 つもない: Widscan58 は 5 秒コマンドがないと止まるので、つながっているかだけ確かめる
            uint8_t r[2];
            lastKeepAlive = now;
            if (readBlock(READ_REVISION_CODE, r, 2, 0)) fails = 0;
            else ++fails;
        }
        if (fails >= kOfflineFails) {
            ESP_LOGW(TAG, "C5 not answering: offline");
            markLost();
            Guard l;
            online = false;
            offlineSince = esp_timer_get_time();
            curIndex = -1;
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(UPDATE_INTERVAL_MS));   // RH_UPDATE_INTERVAL
    }
}

}  // namespace

void start() {
    lock = xSemaphoreCreateMutex();
    passQ = xQueueCreate(64, sizeof(Pass));
    loadSettings();

    uart_config_t uc = {};
    uc.baud_rate = WS_BAUD;
    uc.data_bits = UART_DATA_8_BITS;
    uc.parity = UART_PARITY_DISABLE;
    uc.stop_bits = UART_STOP_BITS_1;
    uc.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    uc.source_clk = UART_SCLK_DEFAULT;
    ESP_ERROR_CHECK(uart_driver_install(C5_UART_NUM, 1024, 0, 0, nullptr, 0));
    ESP_ERROR_CHECK(uart_param_config(C5_UART_NUM, &uc));
    uart_set_rx_timeout(C5_UART_NUM, 2);
    uart_set_pin(C5_UART_NUM, UART_PIN_NO_CHANGE, C5_UART_RX_GPIO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    gpio_pullup_dis((gpio_num_t)C5_UART_RX_GPIO);
    txOn = true;
    txAttach(false);

#if C5_POWER_GPIO >= 0
    gpio_config_t rc = {};
    rc.pin_bit_mask = 1ULL << C5_POWER_GPIO;
    rc.mode = GPIO_MODE_OUTPUT;
    gpio_set_level((gpio_num_t)C5_POWER_GPIO, 0);
    ESP_ERROR_CHECK(gpio_config(&rc));
    vTaskDelay(pdMS_TO_TICKS(C5_POWER_OFF_MS));
    gpio_set_level((gpio_num_t)C5_POWER_GPIO, 1);
    ESP_LOGI(TAG, "C5 power on (GPIO%d)", C5_POWER_GPIO);
#endif
    vTaskDelay(pdMS_TO_TICKS(WS_BOOT_MS));
    txAttach(true);
    xTaskCreatePinnedToCore(linkTask, "ws58link", 6144, nullptr, 12, nullptr, 1);
}

int setFrequencies(const uint16_t mhz[kNodes]) {
    int off = 0;
    {
        Guard l;
        for (int i = 0; i < kNodes; ++i) {
            uint16_t f = mhz[i];
            if (f && (f < kMinMhz || f > kMaxMhz)) f = 0, ++off;
            if (f != nodes[i].frequency) nodes[i].frequency = f, nodes[i].dirtyFreq = true;
        }
    }
    saveSettings();
    return off;
}

void setEnterAt(int n, uint8_t level) {
    if (n < 0 || n >= kNodes) return;
    {
        Guard l;
        nodes[n].enterAt = level;
        nodes[n].dirtyLevels = true;
    }
    saveSettings();
}

void setExitAt(int n, uint8_t level) {
    if (n < 0 || n >= kNodes) return;
    {
        Guard l;
        nodes[n].exitAt = level;
        nodes[n].dirtyLevels = true;
    }
    saveSettings();
}

void setGain(int gain) {
    {
        Guard l;
        wantGain = std::clamp(gain, 0, 83);
        dirtyGain = true;
    }
    saveSettings();
}

void setRaceStatus(RaceStatus s) {
    Guard l;
    raceStatus = s;
}

void raceStart() {
    Guard l;
    for (Node& n : nodes) {
        n.historyValues.clear();
        n.historyTimes.clear();
        if (n.crossing && n.frequency > 0) {
            ESP_LOGI(TAG, "Forcing end crossing at start (rssi=%u, enterAt=%u, exitAt=%u)", n.currentRssi, n.enterAt, n.exitAt);
            n.forceEnd = true;
        }
    }
}

void snapshot(Snapshot* s) {
    memset(s, 0, sizeof *s);
    Guard l;
    for (int i = 0; i < kNodes; ++i) {
        const Node& n = nodes[i];
        s->freq[i] = n.frequency;
        s->currentRssi[i] = n.currentRssi;
        s->nodePeak[i] = n.nodePeak;
        s->nodeNadir[i] = n.nodeNadir;
        s->passPeak[i] = n.passPeak;
        s->passNadir[i] = n.passNadir;
        s->loopTime[i] = n.loopTime;
        s->crossing[i] = n.crossing;
        s->enter[i] = n.enterAt;
        s->exit[i] = n.exitAt;
        s->reads[i] = n.frequency ? n.readRate : 0;
    }
    s->gain = wantGain;
    s->sentGain = sentGain;
    s->online = online;
    s->powerCycles = powerCycles;
    s->api = api;
    memcpy(s->fwVersion, fwVersion, sizeof fwVersion);
    s->counters = counters;
}

void copyHistory(int n, std::vector<uint8_t>* values, std::vector<double>* times) {
    values->clear();
    times->clear();
    if (n < 0 || n >= kNodes) return;
    Guard l;
    *values = nodes[n].historyValues;
    *times = nodes[n].historyTimes;
}

QueueHandle_t passQueue() { return passQ; }

}  // namespace node
