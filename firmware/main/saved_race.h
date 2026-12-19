// 保存したレース。RotorHazard がデータベースに置くもの (SavedRaceMeta / SavedPilotRace / SavedRaceLap) を
// SD のファイルに置く (recorder.h):
//   <key>.json  {key, seq, runs, trackside_race_ID, race_name, race_number, round_number, start_time, end_time, gain, reset,
//                seats: [{node_index, frequency, callsign, trackside_pilot_ID, enter_at, exit_at, marshaled,
//                         laps: [{lap_time_stamp, lap_time, lap_time_formatted, peak_rssi, source, deleted}]}]}
//   <key>.hist  {seats: [{node_index, history_values, history_times}]}
#pragma once
#include <string>
#include "cJSON.h"

namespace saved {

struct Race {
    std::string key;
    cJSON* meta = nullptr;
    Race() = default;
    Race(const Race&) = delete;
    Race& operator=(const Race&) = delete;
    ~Race() { cJSON_Delete(meta); }

    bool load(const std::string& key);
    bool save() const;
    cJSON* seats() const { return cJSON_GetObjectItem(meta, "seats"); }
    bool reset() const { return cJSON_IsTrue(cJSON_GetObjectItem(meta, "reset")); }
    cJSON* seatByPilot(const std::string& tsPilotId) const;   // trackside_pilot_ID (大文字小文字は問わない)
    cJSON* seatByNode(int nodeIndex) const;
};

// Connector の _resolve_pilotrun: FPVTrackside のレース ID の保存済みレース。
// FPVTrackside でやり直したレース (Connector は紐付けを外す) は見つからない扱い
bool resolve(const std::string& tsRaceId, Race* race);

// RHData.resave_pilotrun: 席の EnterAt/ExitAt と周回を差し替える。lap_time_formatted がなければ作る、source の既定は API
void resaveSeat(cJSON* seat, cJSON* laps, cJSON* enterAt, cJSON* exitAt);

// Connector の race_marshal_waveform の返事。履歴がなければ ""
std::string waveformJson(const Race& race, cJSON* seat);

// 一覧用の要約の索引 (RAM)。全部のファイルを読むと数百件で十数秒かかり、その間 httpd (FPVTrackside の通信も) が止まるため、
// 起動時に裏のタスクで一度だけ作り、保存のたびにその 1 件を更新する
void indexStart();                          // rec::start の後
void indexUpdate(const std::string& key);   // <key>.json を書いた後
void indexRebuild();                        // SD を付け直した後

// RotorHazard の Calibration.find_best_calibration_values (Adaptive Calibration)。周回 (削除していないもの) が 1 つ以上ある
// 保存済みの席から、新しい順に (1) 同じパイロット・同じ席・同じ周波数、(2) 同じ席・同じ周波数 を探す。
// RotorHazard の「同じヒート」「同じクラス」の段は、Connector が毎回新しいヒートを作りクラスもないので (1) と同じ結果になる。
// pilot は pilotKey() で作る。見つかれば true と、どの段で見つかったか (rule: 1 / 2)
std::string pilotKey(const std::string& tsPilotId, const std::string& callsign);
bool findCalibration(int nodeIndex, int frequency, const std::string& pilot, int* enterAt, int* exitAt, int* rule);
bool indexReady();   // 起動時の SD の読み込みが終わった

// 新しい順に最大 max 件の要約 {"sd":..,"indexing":..,"races":[{id, seq, runs, race_name, race_number, round_number, reset, pilots}]}
std::string listJson(int max);

}  // namespace saved
