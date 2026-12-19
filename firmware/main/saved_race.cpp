#include "saved_race.h"

#include <dirent.h>
#include <strings.h>
#include <algorithm>
#include <map>
#include <utility>
#include <vector>
#include "config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "json_util.h"
#include "recorder.h"

namespace saved {
namespace {
const char* TAG = "saved";

struct Hint {   // Adaptive Calibration 用: 周回のある席
    int node, freq, enterAt, exitAt;
    std::string pilot;
};
struct Summary {
    int seq;
    std::string json;
    std::vector<Hint> hints;
};
SemaphoreHandle_t imtx;
std::map<std::string, Summary> index;   // key -> 要約
volatile bool indexing = false;
volatile bool rescan = false;

struct IndexLock {
    IndexLock() { xSemaphoreTake(imtx, portMAX_DELAY); }
    ~IndexLock() { xSemaphoreGive(imtx); }
};
}

bool Race::load(const std::string& k) {
    key = k;
    std::string txt;
    if (!rec::validKey(k) || !rec::readFile(k, "json", &txt)) return false;
    cJSON_Delete(meta);
    meta = cJSON_Parse(txt.c_str());
    return meta != nullptr;
}

bool Race::save() const {
    const bool ok = rec::writeFile(key, "json", ju::print(meta));
    if (ok) indexUpdate(key);
    return ok;
}

cJSON* Race::seatByPilot(const std::string& tsPilotId) const {
    const std::string want = ju::lower(tsPilotId);
    if (want.empty()) return nullptr;
    cJSON* st;
    cJSON_ArrayForEach(st, seats()) if (ju::lower(ju::str(st, "trackside_pilot_ID")) == want) return st;
    return nullptr;
}

cJSON* Race::seatByNode(int n) const {
    cJSON* st;
    cJSON_ArrayForEach(st, seats()) {
        cJSON* ni = cJSON_GetObjectItem(st, "node_index");
        if (cJSON_IsNumber(ni) && ni->valueint == n) return st;
    }
    return nullptr;
}

bool resolve(const std::string& tsRaceId, Race* race) { return race->load(ju::lower(tsRaceId)) && !race->reset(); }

void resaveSeat(cJSON* seat, cJSON* laps, cJSON* enterAt, cJSON* exitAt) {
    if (cJSON_IsNumber(enterAt)) cJSON_ReplaceItemInObject(seat, "enter_at", cJSON_CreateNumber(enterAt->valueint));
    if (cJSON_IsNumber(exitAt)) cJSON_ReplaceItemInObject(seat, "exit_at", cJSON_CreateNumber(exitAt->valueint));
    if (!cJSON_IsArray(laps)) return;
    cJSON* out = cJSON_CreateArray();
    cJSON* l;
    cJSON_ArrayForEach(l, laps) {
        cJSON* ts = cJSON_GetObjectItem(l, "lap_time_stamp");
        cJSON* lt = cJSON_GetObjectItem(l, "lap_time");
        if (!cJSON_IsNumber(ts)) continue;
        cJSON* o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "lap_time_stamp", ts->valuedouble);
        cJSON_AddItemToObject(o, "lap_time", lt ? cJSON_Duplicate(lt, 1) : cJSON_CreateNull());
        const std::string f = ju::str(l, "lap_time_formatted");
        cJSON_AddStringToObject(o, "lap_time_formatted",
                                !f.empty() ? f.c_str() : cJSON_IsNumber(lt) ? ju::formatTime(lt->valuedouble).c_str() : "");
        cJSON* pk = cJSON_GetObjectItem(l, "peak_rssi");
        cJSON_AddItemToObject(o, "peak_rssi", cJSON_IsNumber(pk) ? cJSON_CreateNumber(pk->valueint) : cJSON_CreateNull());
        cJSON* src = cJSON_GetObjectItem(l, "source");
        cJSON_AddNumberToObject(o, "source", cJSON_IsNumber(src) ? src->valueint : 4);   // LapSource.API
        cJSON_AddBoolToObject(o, "deleted", cJSON_IsTrue(cJSON_GetObjectItem(l, "deleted")));
        cJSON_AddItemToArray(out, o);
    }
    cJSON_ReplaceItemInObject(seat, "laps", out);
    cJSON_DeleteItemFromObject(seat, "marshaled");
    cJSON_AddBoolToObject(seat, "marshaled", true);
}

std::string waveformJson(const Race& race, cJSON* seat) {
    std::string txt;
    if (!rec::readFile(race.key, "hist", &txt)) return "";
    cJSON* hist = cJSON_Parse(txt.c_str());
    txt.clear();
    cJSON* ni = cJSON_GetObjectItem(seat, "node_index");
    cJSON* hs = nullptr;
    cJSON* it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(hist, "seats")) {
        cJSON* n = cJSON_GetObjectItem(it, "node_index");
        if (cJSON_IsNumber(n) && cJSON_IsNumber(ni) && n->valueint == ni->valueint) hs = it;
    }
    cJSON* hv = hs ? cJSON_GetObjectItem(hs, "history_values") : nullptr;
    cJSON* ht = hs ? cJSON_GetObjectItem(hs, "history_times") : nullptr;
    std::string out;
    if (cJSON_GetArraySize(hv) > 0 && cJSON_GetArraySize(ht) > 0) {
        cJSON* st = cJSON_GetObjectItem(race.meta, "start_time");
        cJSON* en = cJSON_GetObjectItem(seat, "enter_at");
        cJSON* ex = cJSON_GetObjectItem(seat, "exit_at");
        char b[96];
        snprintf(b, sizeof b, ",\"enter_at\":%d,\"exit_at\":%d,\"race_start_time\":%.6f}", cJSON_IsNumber(en) ? en->valueint : 0,
                 cJSON_IsNumber(ex) ? ex->valueint : 0, cJSON_IsNumber(st) ? st->valuedouble : 0);
        out = "{\"history_values\":" + ju::print(hv) + ",\"history_times\":" + ju::print(ht) + b;
    } else {
        ESP_LOGW(TAG, "no RSSI history for %s", race.key.c_str());
    }
    cJSON_Delete(hist);
    return out;
}

// Connector の _pilot_map: FPVTrackside のパイロット ID、なければコールサインで同じパイロットとみなす
std::string pilotKey(const std::string& tsPilotId, const std::string& callsign) {
    if (!tsPilotId.empty() && tsPilotId != "00000000-0000-0000-0000-000000000000") return "id:" + ju::lower(tsPilotId);
    return callsign.empty() ? "" : "cs:" + callsign;
}

namespace {
Summary summarize(const Race& r) {
    cJSON* sum = cJSON_CreateObject();
    cJSON_AddStringToObject(sum, "id", r.key.c_str());
    const char* keys[] = {"seq", "runs", "race_name", "race_number", "round_number", "reset"};
    for (const char* k : keys)
        if (cJSON* v = cJSON_GetObjectItem(r.meta, k)) cJSON_AddItemToObject(sum, k, cJSON_Duplicate(v, 1));
    cJSON* pil = cJSON_AddArrayToObject(sum, "pilots");
    cJSON* st;
    cJSON_ArrayForEach(st, r.seats()) {
        const std::string cs = ju::str(st, "callsign");
        if (!cs.empty()) cJSON_AddItemToArray(pil, cJSON_CreateString(cs.c_str()));
    }
    cJSON* sq = cJSON_GetObjectItem(r.meta, "seq");
    Summary out{cJSON_IsNumber(sq) ? sq->valueint : 0, ju::print(sum), {}};
    cJSON_Delete(sum);
    cJSON_ArrayForEach(st, r.seats()) {
        bool active = false;   // get_active_savedRaceLaps: 削除していない周回がある
        cJSON* l;
        cJSON_ArrayForEach(l, cJSON_GetObjectItem(st, "laps")) if (!cJSON_IsTrue(cJSON_GetObjectItem(l, "deleted"))) active = true;
        cJSON* ni = cJSON_GetObjectItem(st, "node_index");
        cJSON* fr = cJSON_GetObjectItem(st, "frequency");
        cJSON* en = cJSON_GetObjectItem(st, "enter_at");
        cJSON* ex = cJSON_GetObjectItem(st, "exit_at");
        if (!active || !cJSON_IsNumber(ni) || !cJSON_IsNumber(fr) || !cJSON_IsNumber(en) || !cJSON_IsNumber(ex)) continue;
        out.hints.push_back({ni->valueint, fr->valueint, en->valueint, ex->valueint,
                             pilotKey(ju::str(st, "trackside_pilot_ID"), ju::str(st, "callsign"))});
    }
    return out;
}

void indexTask(void*) {
    do {
        rescan = false;
        {
            IndexLock l;
            index.clear();
        }
        int n = 0;
        const int64_t t0 = esp_timer_get_time();
        if (DIR* d = rec::ready() ? opendir(SD_RACE_DIR) : nullptr) {
            while (dirent* e = readdir(d)) {
                std::string name = e->d_name;
                const size_t dot = name.rfind('.');
                if (dot == std::string::npos || strcasecmp(name.c_str() + dot, ".json")) continue;
                const std::string key = ju::lower(name.substr(0, dot));   // FAT は大文字で返すことがある
                {
                    IndexLock l;
                    if (index.count(key)) continue;   // 走査中に保存された
                }
                Race r;
                if (!r.load(key)) continue;
                Summary s = summarize(r);
                IndexLock l;
                index.emplace(key, std::move(s));
                ++n;
            }
            closedir(d);
        }
        ESP_LOGI(TAG, "index: %d races in %d ms", n, (int)((esp_timer_get_time() - t0) / 1000));
    } while (rescan);
    indexing = false;
    vTaskDelete(nullptr);
}
}  // namespace

void indexStart() {
    if (!imtx) imtx = xSemaphoreCreateMutex();
    indexRebuild();
}

void indexRebuild() {
    if (indexing) {
        rescan = true;
        return;
    }
    indexing = true;
    xTaskCreate(indexTask, "race_index", 8192, nullptr, 2, nullptr);   // httpd (5) より低く
}

void indexUpdate(const std::string& key) {
    Race r;
    if (!imtx || !r.load(key)) return;
    Summary s = summarize(r);
    IndexLock l;
    index[key] = std::move(s);
}

bool findCalibration(int nodeIndex, int frequency, const std::string& pilot, int* enterAt, int* exitAt, int* rule) {
    if (!imtx || pilot.empty() || frequency <= 0) return false;   // 席が空 / 周波数なし: 変えない
    IndexLock l;
    std::vector<const Summary*> races;
    for (const auto& kv : index) races.push_back(&kv.second);
    std::sort(races.begin(), races.end(), [](const Summary* a, const Summary* b) { return a->seq > b->seq; });
    for (int r = 1; r <= 2; ++r) {
        for (const Summary* s : races) {
            for (const Hint& h : s->hints) {
                if (h.node != nodeIndex || h.freq != frequency || (r == 1 && h.pilot != pilot)) continue;
                *enterAt = h.enterAt;
                *exitAt = h.exitAt;
                *rule = r;
                return true;
            }
        }
    }
    return false;
}

bool indexReady() { return imtx && !indexing; }

std::string listJson(int max) {
    if (!rec::ready()) return "{\"sd\":false,\"indexing\":false,\"races\":[]}";
    std::vector<const Summary*> items;
    IndexLock l;
    for (const auto& kv : index) items.push_back(&kv.second);
    std::sort(items.begin(), items.end(), [](const Summary* a, const Summary* b) { return a->seq > b->seq; });
    if ((int)items.size() > max) items.resize(max);
    std::string out = std::string("{\"sd\":true,\"indexing\":") + (indexing ? "true" : "false") + ",\"races\":[";
    for (size_t i = 0; i < items.size(); ++i) out += (i ? "," : "") + items[i]->json;
    return out + "]}";
}

}  // namespace saved
