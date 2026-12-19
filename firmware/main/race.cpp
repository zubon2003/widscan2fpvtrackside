#include "race.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "config.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "json_util.h"
#include "nvs.h"
#include "recorder.h"
#include "role.h"
#include "server.h"
#include "sio.h"
#include "split_sync.h"
#include "ws_node.h"

namespace race {
namespace {

const char* TAG = "race";

double monotonic() { return (double)esp_timer_get_time() / 1e6; }

// RotorHazard の Crossing / SavedRaceLap
struct Lap {
    double lapTimeStamp;   // ms (レース開始から)
    double lapTime;        // ms
    int peak;              // peak_rssi (-1 = なし)
    int source;            // LapSource: 0 REALTIME, 1 MANUAL, 2 RECALC, 3 AUTOMATIC, 4 API
    bool deleted;
};

struct State {
    Status status = Status::Ready;
    double startTime = 0;   // start_time_monotonic (秒)
    double endTime = 0;     // end_time
    std::vector<Lap> laps[node::kNodes];   // node_laps
    uint16_t freq[node::kNodes] = {};      // 始めたときの周波数 (RotorHazard のプロファイルの周波数に当たる)
    // Connector: ts_race_stage の内容。p / p_id は FPVTrackside の "Sync Pilot Names" がオンのときだけ来る
    std::string tsRaceId, raceName;
    int raceNumber = 0, roundNumber = 0;
    std::string callsign[node::kNodes], tsPilotId[node::kNodes];
} st;

bool lean = false;   // Connector の _ts_lean_mode (「Prevent Race Saving」)
int64_t levelsPushedUs = -1;   // Split: Primary から EnterAt / ExitAt を受けた時刻
bool adaptive = true;   // RotorHazard の TIMING calibrationMode (既定 1)。NVS_NAMESPACE の "adaptive"
esp_timer_handle_t startTimer;

constexpr int kRecent = 16;
RecentPass recent[kRecent];
int recentHead = 0, recentCount = 0;

int activeLaps(int seat) {
    int n = 0;
    for (const Lap& l : st.laps[seat]) n += !l.deleted;
    return n;
}

// ---- RotorHazard のペイロード ----

// BaseHardwareInterface.get_heartbeat_json
std::string heartbeatJson() {
    node::Snapshot s;
    node::snapshot(&s);
    std::string rssi, freq, loop, cross;
    for (int i = 0; i < node::kNodes; ++i) {
        const char* sep = i ? "," : "";
        rssi += sep + std::to_string(s.currentRssi[i]);
        freq += sep + std::to_string(s.freq[i]);
        loop += sep + std::to_string(s.loopTime[i]);
        cross += std::string(sep) + (s.crossing[i] ? "true" : "false");
    }
    return "{\"current_rssi\":[" + rssi + "],\"frequency\":[" + freq + "],\"loop_time\":[" + loop +
           "],\"crossing_flag\":[" + cross + "]}";
}

// Connector の server_info (RotorHazard の server_info + plugin_version)
std::string serverInfoJson() {
    node::Snapshot s;
    node::snapshot(&s);
    std::string levels, fws;
    for (int i = 0; i < node::kNodes; ++i) {
        levels += std::string(i ? "," : "") + std::to_string(s.api);
        fws += std::string(i ? "," : "") + ju::quote(s.fwVersion);
    }
    char epoch[24];
    snprintf(epoch, sizeof epoch, "%lld", (long long)(esp_timer_get_time() / 1000));
    // plugin_version 1.2.0 以上で FPVTrackside がマーシャル (波形の表示と修正) を使う。Split には使わせない:
    // FPVTrackside はマーシャルの修正を全タイマーに送るので、Split の記録が Primary の周回で上書きされる
    return std::string("{\"name\":\"ws2trackside ") + ws2trackside_role_name() + "\",\"logo\":\"\",\"release_version\":\"" +
           RH_VERSION_STRING + "\",\"plugin_version\":\"" + (ws2trackside_is_split() ? "1.0.0" : CONNECTOR_VERSION) +
           "\",\"server_api\":46,\"json_api\":3,\"node_api_match\":true,\"node_api_lowest\":" + std::to_string(s.api) +
           ",\"node_api_levels\":[" + levels + "],\"node_version_match\":true,\"node_fw_versions\":[" + fws +
           "],\"node_api_best\":" + std::to_string(s.api) + ",\"prog_start_epoch\":\"" + epoch + "\",\"prog_start_time\":\"\"}";
}

std::string frequencyDataJson(const uint16_t freq[node::kNodes], cJSON* b, cJSON* c) {
    std::string out = "{\"fdata\":[";
    for (int i = 0; i < node::kNodes; ++i) {
        cJSON* bi = cJSON_IsArray(b) ? cJSON_GetArrayItem(b, i) : nullptr;
        cJSON* ci = cJSON_IsArray(c) ? cJSON_GetArrayItem(c, i) : nullptr;
        std::string band = cJSON_IsString(bi) && freq[i] ? ju::quote(bi->valuestring) : "null";
        std::string ch = cJSON_IsNumber(ci) && freq[i] ? std::to_string(ci->valueint) : "null";
        out += std::string(i ? "," : "") + "{\"band\":" + band + ",\"channel\":" + ch + ",\"frequency\":" + std::to_string(freq[i]) + "}";
    }
    return out + "]}";
}

// ---- RHRace ----

// レース開始: 履歴を消し、通過中の席は通過を終わらせる
void startWork(void*) {
    if (st.status != Status::Staging) return;
    st.status = Status::Racing;
    node::setRaceStatus(node::kRacing);
    node::raceStart();
    ESP_LOGI(TAG, "race started");
}

void startTimerCb(void*) { srv::queueWork(startWork, nullptr); }

// stage({'secondary_format': True, 'start_time_s': ...})
void stage(double start) {
    const double now = monotonic();
    node::Snapshot sn;
    node::snapshot(&sn);
    for (int i = 0; i < node::kNodes; ++i) {
        st.laps[i].clear();
        st.freq[i] = sn.freq[i];
    }
    st.startTime = start;
    st.endTime = 0;
    st.status = Status::Staging;
    if (start <= now) startWork(nullptr);
    else esp_timer_start_once(startTimer, (uint64_t)((start - now) * 1e6));
    ESP_LOGI(TAG, "race staged: start at %.3f (now %.3f)", start, now);
    char b[200];
    snprintf(b, sizeof b,
             "{\"hide_stage_timer\":false,\"pi_staging_at_s\":%.6f,\"staging_tones\":0,"
             "\"pi_starts_at_s\":%.6f,\"unlimited_time\":1,\"race_time_sec\":0}",
             now, start);
    sio::emit("stage_ready", b);
}

// stop(): 時計を止める。以後の通過は終了時刻より前のものだけ受け付ける
void stop() {
    esp_timer_stop(startTimer);
    if (st.status == Status::Staging) {   // 始まる前に止めた: 何も記録されていない
        st.status = Status::Done;
        st.endTime = 0;
    } else if (st.status == Status::Racing) {
        st.status = Status::Done;
        st.endTime = monotonic();
    }
    node::setRaceStatus(node::kDone);
}

// clear(): 周回を捨てて READY に戻る
void clear() {
    esp_timer_stop(startTimer);
    for (auto& v : st.laps) v.clear();
    st.status = Status::Ready;
    st.startTime = st.endTime = 0;
    node::setRaceStatus(node::kReady);
}

void appendLapJson(std::string& o, const Lap& l) {
    char b[200];
    snprintf(b, sizeof b, "{\"lap_time_stamp\":%.3f,\"lap_time\":%.3f,\"lap_time_formatted\":\"%s\",\"peak_rssi\":",
             l.lapTimeStamp, l.lapTime, ju::formatTime(l.lapTime).c_str());
    o += b;
    o += l.peak >= 0 ? std::to_string(l.peak) : "null";
    o += ",\"source\":" + std::to_string(l.source) + ",\"deleted\":" + (l.deleted ? "true" : "false") + "}";
}

// save(): 席ごとの履歴・EnterAt/ExitAt・周波数・周回を保存して READY に戻る (start_time のないレースは保存しない)
void save() {
    if (st.startTime > 0 && st.endTime > 0 && rec::ready()) {
        const int seq = rec::nextSeq();
        std::string key = ju::lower(st.tsRaceId);
        if (key.empty() || key == "00000000-0000-0000-0000-000000000000" || !rec::validKey(key)) key = "x" + std::to_string(seq);
        int runs = 1;
        {
            saved::Race old;
            if (old.load(key)) {
                cJSON* r = cJSON_GetObjectItem(old.meta, "runs");
                runs = (cJSON_IsNumber(r) ? r->valueint : 1) + 1;
            }
        }
        node::Snapshot sn;
        node::snapshot(&sn);
        char b[160];
        std::string meta = "{\"key\":" + ju::quote(key) + ",\"seq\":" + std::to_string(seq) + ",\"runs\":" + std::to_string(runs) +
                           ",\"trackside_race_ID\":" + ju::quote(st.tsRaceId) + ",\"race_name\":" + ju::quote(st.raceName) +
                           ",\"race_number\":" + std::to_string(st.raceNumber) + ",\"round_number\":" + std::to_string(st.roundNumber);
        snprintf(b, sizeof b, ",\"start_time\":%.6f,\"end_time\":%.6f,\"gain\":%d,\"reset\":false,\"seats\":[", st.startTime,
                 st.endTime, sn.gain);
        meta += b;
        std::string hist = "{\"seats\":[";
        bool first = true;
        std::vector<uint8_t> hv;
        std::vector<double> ht;
        for (int i = 0; i < node::kNodes; ++i) {
            if (!st.freq[i]) continue;   // FREQUENCY_ID_NONE の席は保存しない
            meta += std::string(first ? "" : ",") + "{\"node_index\":" + std::to_string(i) + ",\"frequency\":" +
                    std::to_string(st.freq[i]) + ",\"callsign\":" + ju::quote(st.callsign[i]) +
                    ",\"trackside_pilot_ID\":" + ju::quote(st.tsPilotId[i]) + ",\"enter_at\":" + std::to_string(sn.enter[i]) +
                    ",\"exit_at\":" + std::to_string(sn.exit[i]) + ",\"laps\":[";
            for (size_t k = 0; k < st.laps[i].size(); ++k) {
                if (k) meta += ",";
                appendLapJson(meta, st.laps[i][k]);
            }
            meta += "]}";
            node::copyHistory(i, &hv, &ht);
            hist += std::string(first ? "" : ",") + "{\"node_index\":" + std::to_string(i) + ",\"history_values\":[";
            for (size_t k = 0; k < hv.size(); ++k) hist += (k ? "," : "") + std::to_string(hv[k]);
            hist += "],\"history_times\":[";
            for (size_t k = 0; k < ht.size(); ++k) {
                snprintf(b, sizeof b, "%s%.4f", k ? "," : "", ht[k]);
                hist += b;
            }
            hist += "]}";
            first = false;
        }
        meta += "]}";
        hist += "]}";
        const bool ok = rec::writeFile(key, "hist", hist) && rec::writeFile(key, "json", meta);
        if (ok) saved::indexUpdate(key);
        ESP_LOGI(TAG, "race saved as %s (%d laps)%s", key.c_str(), totalLaps(), ok ? "" : " - save failed");
    }
    clear();
}

// add_lap (セカンダリ形式: 最小ラップ 0、時間無制限、パイロットの有無を問わない)
void addLap(const node::Pass& p) {
    bool counted = false;
    if (st.freq[p.node] != 0 && (st.status == Status::Racing || (st.status == Status::Done && p.timeS < st.endTime)) &&
        p.timeS >= st.startTime) {
        const double stamp = (p.timeS - st.startTime) * 1000;
        const int lapNumber = activeLaps(p.node);
        double lapTime = stamp;   // 最初の通過 (スタートからゲートを最初にくぐるまで)
        bool ok = true;
        if (lapNumber) {
            double last = 0;
            for (const Lap& l : st.laps[p.node])
                if (!l.deleted) last = l.lapTimeStamp;
            lapTime = stamp - last;
            if (lapTime <= 0) {   // 前の周回より前の通過
                ESP_LOGI(TAG, "Ignoring lap prior to already recorded lap: Node=%d, lap=%d, sinceStart=%s", p.node + 1, lapNumber,
                         ju::formatTime(stamp).c_str());
                ok = false;
            }
        }
        if (ok) {
            st.laps[p.node].push_back({stamp, lapTime, p.peak, 0, false});
            char b[160];
            snprintf(b, sizeof b, "{\"seat\":%d,\"frequency\":%u,\"peak_rssi\":%u,\"lap_time\":%.6f}", p.node, (unsigned)p.freq,
                     (unsigned)p.peak, stamp / 1000);
            sio::emit("ts_lap_data", b);
            counted = true;
            ESP_LOGI(TAG, "Lap pass: Node=%d, lap=%d, lapTime=%s, sinceStart=%s", p.node + 1, lapNumber,
                     ju::formatTime(lapTime).c_str(), ju::formatTime(stamp).c_str());
        }
    }
    recent[recentHead] = {p.node, p.peak, st.startTime > 0 ? p.timeS - st.startTime : p.timeS, counted};
    recentHead = (recentHead + 1) % kRecent;
    if (recentCount < kRecent) ++recentCount;
}

// ---- Connector-FPVTrackSide ----

// RotorHazard の Calibration.auto_calibrate: Connector がヒートを設定すると (ts_race_stage にパイロットがあるとき)
// RHRace.finalize_heat_set から呼ばれ、席ごとに保存済みのレースから EnterAt / ExitAt を入れる
void autoCalibrate() {
    // Split: Primary の Auto sync が先に届いていたら、そちらを優先する (同じ ts_race_stage で両方が動くため)
    if (ws2trackside_is_split() && levelsPushedUs >= 0 && esp_timer_get_time() - levelsPushedUs < 5000000) {
        ESP_LOGI(TAG, "calibration: skipped, levels just came from the Primary");
        return;
    }
    node::Snapshot sn;
    node::snapshot(&sn);
    int changed = 0;
    for (int i = 0; i < node::kNodes; ++i) {
        int en, ex, rule;
        if (!saved::findCalibration(i, sn.freq[i], saved::pilotKey(st.tsPilotId[i], st.callsign[i]), &en, &ex, &rule)) {
            if (sn.freq[i] && !st.callsign[i].empty())
                ESP_LOGI(TAG, "node %d calibration: no calibration hints found, no change", i + 1);
            continue;
        }
        ESP_LOGI(TAG, "node %d calibration: %s -> enter %d exit %d", i + 1,
                 rule == 1 ? "found same pilot+node" : "found same node", en, ex);
        if (en != sn.enter[i]) node::setEnterAt(i, (uint8_t)en), ++changed;
        if (ex != sn.exit[i]) node::setExitAt(i, (uint8_t)ex), ++changed;
    }
    ESP_LOGI(TAG, "Updated calibration with best discovered values (%d changed%s)", changed,
             saved::indexReady() ? "" : ", SD still being read");
}

void raceStage(cJSON* arg) {
    if (st.status != Status::Ready) {
        stop();
        if (lean) clear();
        else save();
    }
    if (st.status != Status::Ready && !totalLaps()) clear();

    cJSON* pa = cJSON_GetObjectItem(arg, "p");
    if (cJSON_IsArray(pa) && cJSON_GetArraySize(pa) > 0) {
        cJSON* pid = cJSON_GetObjectItem(arg, "p_id");
        for (int i = 0; i < node::kNodes; ++i) {
            st.callsign[i] = ju::item(pa, i);
            st.tsPilotId[i] = ju::item(pid, i);
        }
        if (adaptive) autoCalibrate();   // lean mode でも (Connector は使い回しのヒートを設定し直す)
        if (splitsync::enabled()) splitsync::trigger();   // Primary の値を Split へ (Primary のときだけ)
    }
    st.raceName = ju::str(arg, "race_name");
    cJSON* num = cJSON_GetObjectItem(arg, "race_number");
    st.raceNumber = cJSON_IsNumber(num) ? num->valueint : 0;
    cJSON* rnd = cJSON_GetObjectItem(arg, "round_number");
    st.roundNumber = cJSON_IsNumber(rnd) ? rnd->valueint : 0;
    cJSON* t = cJSON_GetObjectItem(arg, "start_time_s");
    stage(cJSON_IsNumber(t) && t->valuedouble > 0 ? t->valuedouble : monotonic());
    st.tsRaceId = ju::str(arg, "race_id");   // stage の後に (前のレースを保存する間は前の ID)
}

std::string marshalWaveform(cJSON* arg) {
    saved::Race r;
    const std::string tsRace = ju::str(arg, "race_id"), tsPilot = ju::str(arg, "pilot_id");
    cJSON* seat = saved::resolve(tsRace, &r) ? r.seatByPilot(tsPilot) : nullptr;
    if (!seat) {
        ESP_LOGW(TAG, "Trackside marshal: no pilot run for race %s / pilot %s", tsRace.c_str(), tsPilot.c_str());
        return "";
    }
    return saved::waveformJson(r, seat);
}

void marshalUpdate(cJSON* arg) {
    saved::Race r;
    const std::string tsRace = ju::str(arg, "race_id"), tsPilot = ju::str(arg, "pilot_id");
    cJSON* laps = arg ? cJSON_GetObjectItem(arg, "laps") : nullptr;
    if (tsRace.empty() || tsPilot.empty() || !laps) {
        ESP_LOGW(TAG, "Trackside marshal update missing race_id/pilot_id/laps");
        return;
    }
    cJSON* seat = saved::resolve(tsRace, &r) ? r.seatByPilot(tsPilot) : nullptr;
    if (!seat) {
        ESP_LOGW(TAG, "Trackside marshal: no pilot run for race %s / pilot %s", tsRace.c_str(), tsPilot.c_str());
        return;
    }
    // Connector は lap_time から lap_time_formatted を作り直す
    cJSON* fixed = cJSON_Duplicate(laps, 1);
    cJSON* l;
    cJSON_ArrayForEach(l, fixed) cJSON_DeleteItemFromObject(l, "lap_time_formatted");
    saved::resaveSeat(seat, fixed, cJSON_GetObjectItem(arg, "enter_at"), cJSON_GetObjectItem(arg, "exit_at"));
    cJSON_Delete(fixed);
    if (!r.save()) {
        ESP_LOGW(TAG, "Trackside marshal update: save failed for %s", r.key.c_str());
        return;
    }
    std::string err;
    if (!sendSavedLaps(r, seat, &err)) ESP_LOGI(TAG, "ts_race_marshal not sent: %s", err.c_str());
}

void raceReset(cJSON* arg) {
    saved::Race r;
    const std::string tsRace = ju::str(arg, "race_id");
    if (tsRace.empty() || !r.load(ju::lower(tsRace))) return;
    cJSON_DeleteItemFromObject(r.meta, "reset");
    cJSON_AddBoolToObject(r.meta, "reset", true);
    r.save();
    ESP_LOGI(TAG, "ts_race_reset race %s", r.key.c_str());
}

void frequencySetup(cJSON* arg) {
    uint16_t f[node::kNodes] = {};
    cJSON* fa = arg ? cJSON_GetObjectItem(arg, "f") : nullptr;
    const int n = cJSON_IsArray(fa) ? cJSON_GetArraySize(fa) : 0;
    for (int i = 0; i < n && i < node::kNodes; ++i) {
        cJSON* it = cJSON_GetArrayItem(fa, i);
        if (cJSON_IsNumber(it) && it->valueint > 0) f[i] = (uint16_t)it->valueint;
    }
    const int rejected = node::setFrequencies(f);
    for (int i = 0; i < node::kNodes; ++i)   // 受けられない周波数は 0 として報告
        if (f[i] && (f[i] < node::kMinMhz || f[i] > node::kMaxMhz)) f[i] = 0;
    ESP_LOGI(TAG, "ts_frequency_setup: %d freqs (%d out of range)", n, rejected);
    sio::emit("frequency_data", frequencyDataJson(f, arg ? cJSON_GetObjectItem(arg, "b") : nullptr,
                                                  arg ? cJSON_GetObjectItem(arg, "c") : nullptr));
}

std::string leanModeReply(cJSON* arg, bool set) {
    std::string err;
    if (set) {
        cJSON* lm = arg ? cJSON_GetObjectItem(arg, "lean_mode") : nullptr;
        if (!cJSON_IsBool(lm)) err = "lean_mode must be a boolean";
        else if (cJSON_IsTrue(lm) != lean && st.status != Status::Ready) err = "Race must be ready before changing lean mode";
        else lean = cJSON_IsTrue(lm);
    }
    return std::string("{\"lean_mode\":") + (lean ? "true" : "false") + (err.empty() ? "" : ",\"error\":" + ju::quote(err)) + "}";
}

void onEvent(int fd, long id, const char* name, cJSON* arg) {
    ESP_LOGD(TAG, "event %s id %ld", name, id);
    std::string reply;
    if (!strcmp(name, "ts_server_time")) {
        char b[32];
        snprintf(b, sizeof b, "%.6f", monotonic());
        reply = b;
    } else if (!strcmp(name, "ts_server_info")) {
        reply = serverInfoJson();
    } else if (!strcmp(name, "ts_frequency_setup")) {
        sio::ack(fd, id, "");   // RotorHazard と同じく先に ack、その後 frequency_data
        frequencySetup(arg);
        return;
    } else if (!strcmp(name, "ts_race_stage")) {
        if (arg) raceStage(arg);   // stage_ready を先に送り、その後 ack (FPVTrackside は ack の後に開始時刻を読む)
    } else if (!strcmp(name, "ts_race_stop")) {
        if (st.status != Status::Ready) {   // READY なら何もしない (stop() は READY を DONE にしてしまう)
            stop();
            if (!lean) save();
        }
    } else if (!strcmp(name, "ts_race_abort")) {
        clear();
    } else if (!strcmp(name, "ts_get_lean_mode") || !strcmp(name, "ts_set_lean_mode")) {
        reply = leanModeReply(arg, !strcmp(name, "ts_set_lean_mode"));
    } else if (!strcmp(name, "ts_race_marshal_waveform")) {
        reply = marshalWaveform(arg);
    } else if (!strcmp(name, "ts_race_marshal_update")) {
        if (ws2trackside_is_split()) ESP_LOGW(TAG, "ts_race_marshal_update ignored (Split timer)");
        else marshalUpdate(arg);
    } else if (!strcmp(name, "ts_race_reset")) {
        raceReset(arg);
    }
    // それ以外 (ts_color_setup / ts_event_info など) は受理だけする
    sio::ack(fd, id, reply);
}

void onConnect(int fd) { sio::emitTo(fd, "heartbeat", heartbeatJson()); }

// ---- 他のタスクから ----

void passWork(void* arg) {
    node::Pass* p = (node::Pass*)arg;
    addLap(*p);
    free(p);
}

void passTask(void*) {
    node::Pass p;
    for (;;) {
        if (xQueueReceive(node::passQueue(), &p, portMAX_DELAY) != pdTRUE) continue;
        node::Pass* c = (node::Pass*)malloc(sizeof p);
        if (!c) continue;
        *c = p;
        if (!srv::queueWork(passWork, c)) free(c);
    }
}

void heartbeatWork(void*) {
    static uint32_t n = 0;
    if (sio::clientCount()) sio::emit("heartbeat", heartbeatJson());
    if (++n % (25000 / HEARTBEAT_MS) == 0) sio::ping();   // Engine.IO の ping (25 秒ごと)
}

void heartbeatTimer(void*) { srv::queueWork(heartbeatWork, nullptr); }

}  // namespace

void start() {
    {
        nvs_handle_t h;
        uint8_t v = 1;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
            nvs_get_u8(h, "adaptive", &v);
            nvs_close(h);
        }
        adaptive = v != 0;
    }
    esp_timer_create_args_t sa = {};
    sa.callback = startTimerCb;
    sa.name = "racestart";
    ESP_ERROR_CHECK(esp_timer_create(&sa, &startTimer));

    sio::start(onEvent, onConnect);
    xTaskCreatePinnedToCore(passTask, "racepass", 3072, nullptr, 5, nullptr, 0);

    esp_timer_create_args_t ta = {};
    ta.callback = heartbeatTimer;
    ta.name = "heartbeat";
    esp_timer_handle_t t;
    ESP_ERROR_CHECK(esp_timer_create(&ta, &t));
    ESP_ERROR_CHECK(esp_timer_start_periodic(t, HEARTBEAT_MS * 1000));
}

Status status() { return st.status; }

const char* statusName() {
    switch (st.status) {
    case Status::Staging: return "staging";
    case Status::Racing: return "racing";
    case Status::Done: return "done";
    default: return "ready";
    }
}

int totalLaps() {
    int n = 0;
    for (int i = 0; i < node::kNodes; ++i) n += activeLaps(i);
    return n;
}

bool leanMode() { return lean; }
bool adaptiveCalibration() { return adaptive; }
void levelsPushed() { levelsPushedUs = esp_timer_get_time(); }

void setAdaptiveCalibration(bool on) {
    adaptive = on;
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "adaptive", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

std::string callsign(int seat) { return seat >= 0 && seat < node::kNodes ? st.callsign[seat] : ""; }

int recentPasses(RecentPass* out, int max) {
    int n = 0;
    for (int k = 0; k < recentCount && n < max; ++k) out[n++] = recent[(recentHead - 1 - k + kRecent) % kRecent];
    return n;
}

bool sendSavedLaps(const saved::Race& r, cJSON* seat, std::string* err) {
    const std::string tsRace = ju::str(r.meta, "trackside_race_ID"), tsPilot = ju::str(seat, "trackside_pilot_ID");
    if (ws2trackside_is_split()) *err = "Split timer: not sent (FPVTrackside takes laps from the Primary)";
    else if (tsRace.empty() || r.reset()) *err = "Not linked to a FPVTrackside race";
    else if (tsPilot.empty()) *err = "No FPVTrackside pilot (turn on Sync Pilot Names in FPVTrackside)";
    else if (!sio::clientCount()) *err = "FPVTrackside is not connected";
    if (!err->empty()) return false;
    cJSON* pl = cJSON_CreateObject();
    cJSON_AddStringToObject(pl, "race_id", tsRace.c_str());
    cJSON_AddStringToObject(pl, "callsign", ju::str(seat, "callsign").c_str());
    cJSON_AddStringToObject(pl, "ts_pilot_id", tsPilot.c_str());
    cJSON* la = cJSON_AddArrayToObject(pl, "laps");
    cJSON* l;
    cJSON_ArrayForEach(l, cJSON_GetObjectItem(seat, "laps")) {
        cJSON* o = cJSON_CreateObject();
        const char* keys[] = {"deleted", "lap_time", "lap_time_formatted", "lap_time_stamp"};
        for (const char* k : keys)
            if (cJSON* v = cJSON_GetObjectItem(l, k)) cJSON_AddItemToObject(o, k, cJSON_Duplicate(v, 1));
        cJSON_AddItemToArray(la, o);
    }
    sio::emit("ts_race_marshal", ju::print(pl));
    cJSON_Delete(pl);
    return true;
}

}  // namespace race
