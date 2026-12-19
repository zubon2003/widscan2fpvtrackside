// Widscan58 受信機 (XIAO ESP32-C5) との UART。RotorHazard のノード処理をそのまま移したもの:
//   - 読み方: src/interface/RHInterface.py の update() (API 32 以上: READ_LAP_PASS_STATS と READ_LAP_EXTREMUMS)
//   - 周回・履歴: src/interface/BaseHardwareInterface.py の process_lap_stats / process_history /
//     process_updates / PeakNadirHistory
//   - 読む間隔: RH_UPDATE_INTERVAL の既定 0.1 秒
// 値は RotorHazard と同じ 0..255 (API 18 以上の RSSI)。時刻は esp_timer の秒 (RotorHazard の monotonic() に当たる)。
#pragma once
#include <stdint.h>
#include <vector>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

namespace node {

constexpr int kNodes = 8;
// 受け付ける周波数 (MHz)。範囲外は 0 (オフ)
constexpr uint16_t kMinMhz = 5000;
constexpr uint16_t kMaxMhz = 6100;

// RotorHazard の race_status (BaseHardwareInterface.RACE_STATUS_*)
enum RaceStatus { kReady = 0, kRacing = 1, kDone = 2 };

// pass_record_callback(node, lap_timestamp_absolute, LAP_SOURCE_REALTIME, peak=pass_peak_rssi) に当たる
struct Pass {
    uint8_t node;
    uint16_t freq;
    uint8_t peak;       // pass_peak_rssi
    double timeS;       // lap_timestamp (秒)
};

struct Counters {
    uint32_t reads;         // 読めた周回情報
    uint32_t selectFails;   // 席の切り替えに失敗
    uint32_t badReads;      // 応答なし・チェックサム違い
    uint32_t writeFails;    // 書き込みの確認に失敗
    uint32_t badRssi;       // 範囲外の RSSI (bad_rssi_count)
};

struct Snapshot {
    uint16_t freq[kNodes];
    uint8_t currentRssi[kNodes];
    uint8_t nodePeak[kNodes], nodeNadir[kNodes];
    uint8_t passPeak[kNodes], passNadir[kNodes];
    uint16_t loopTime[kNodes];
    bool crossing[kNodes];
    uint8_t enter[kNodes], exit[kNodes];
    uint32_t reads[kNodes];     // 1 秒あたりの読み取り数
    int gain;
    int sentGain;               // Widscan58 に送って OK が返ったゲイン (-1 = まだ)
    bool online;
    uint32_t powerCycles;       // C5 の電源を入れ直した回数
    int api;
    char fwVersion[17];
    Counters counters;
};

void start();
// 範囲外は 0 にして適用。戻り値: 0 にした数
int setFrequencies(const uint16_t mhz[kNodes]);
void setEnterAt(int n, uint8_t level);
void setExitAt(int n, uint8_t level);
void setGain(int gain);
void setRaceStatus(RaceStatus s);
// RHRace のレース開始: 履歴を消し、通過中の席は FORCE_END_CROSSING で通過を終わらせる
void raceStart();
void snapshot(Snapshot* s);
// その席の RSSI 履歴 (history_values / history_times) の写し
void copyHistory(int n, std::vector<uint8_t>* values, std::vector<double>* times);
QueueHandle_t passQueue();

}  // namespace node
