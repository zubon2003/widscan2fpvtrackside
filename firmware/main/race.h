// レース: RotorHazard の RHRace のうち Connector-FPVTrackSide が使う所と、Connector-FPVTrackSide のイベント。
//   - 周回の受け付け: RHRace.add_lap。Connector はレースを「セカンダリ形式」で始めるので最小ラップ・最小初回通過は 0、
//     時間無制限。開始前の通過と、前の周回より前の通過 (lap_time <= 0) は捨てる
//   - ts_lap_data: Connector の race_lap_recorded (seat / frequency / peak_rssi / lap_time = lap_time_stamp/1000)
//   - レースの保存: RHRace.save (saved_race.h)
//   - ts_race_marshal_waveform / ts_race_marshal_update / ts_race_reset / ts_race_marshal (laps_resave): Connector と同じ
//   - heartbeat: RotorHazard の heartbeat_thread_function (get_heartbeat_json を 0.1 秒ごと)
// 状態は httpd タスクの中でだけ触る (Web 画面の API も httpd タスクで動く)。
#pragma once
#include <string>
#include "cJSON.h"
#include "saved_race.h"

namespace race {

enum class Status { Ready, Staging, Racing, Done };   // RaceStatus

void start();   // Socket.IO のイベント、周回のタスク、heartbeat を始める (srv::start の後)

Status status();
const char* statusName();
int totalLaps();
bool leanMode();
// Adaptive Calibration (RotorHazard の calibrationMode): ts_race_stage で保存済みのレースから EnterAt / ExitAt を入れる。NVS に保存
bool adaptiveCalibration();
void setAdaptiveCalibration(bool on);
void levelsPushed();   // Split: Primary から EnterAt / ExitAt を受けた (直後の Adaptive Calibration を飛ばす)
std::string callsign(int seat);

// 校正画面に出す直近の通過 (受け付けなかったものも)
struct RecentPass {
    int node;
    int peak;
    double sinceStart;   // レース開始からの秒 (レースがなければ P4 の時計)
    bool counted;
};
int recentPasses(RecentPass* out, int max);   // 新しい順

// Connector の laps_resave: 保存した席の周回を FPVTrackside に送り返す (ts_race_marshal)。送れなければ err に理由
bool sendSavedLaps(const saved::Race& race, cJSON* seat, std::string* err);

}  // namespace race
