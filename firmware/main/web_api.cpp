#include "web_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <algorithm>
#include <string>
#include "config.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "json_util.h"
#include "race.h"
#include "recorder.h"
#include "role.h"
#include "split_sync.h"
#include "saved_race.h"
#include "server.h"
#include "sio.h"
#include "web_marshal.h"
#include "web_ui.h"
#include "ws_node.h"

extern "C" const char calibration_js_start[] asm("_binary_calibration_js_start");
extern "C" const char calibration_js_end[] asm("_binary_calibration_js_end");

namespace web {
namespace {

const char* TAG = "web";

esp_err_t sendJson(httpd_req_t* req, const std::string& j, const char* status = nullptr) {
    if (status) httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, j.data(), j.size());
}

int queryInt(httpd_req_t* req, const char* key, int def) {
    char q[128] = {0}, v[16];
    if (httpd_req_get_url_query_str(req, q, sizeof q) != ESP_OK) return def;
    if (httpd_query_key_value(q, key, v, sizeof v) != ESP_OK) return def;
    return atoi(v);
}

std::string queryKey(httpd_req_t* req) {
    char q[128] = {0}, v[48] = {0};
    if (httpd_req_get_url_query_str(req, q, sizeof q) != ESP_OK) return "";
    if (httpd_query_key_value(q, "id", v, sizeof v) != ESP_OK) return "";
    const std::string k = ju::lower(v);
    return rec::validKey(k) ? k : "";
}

esp_err_t page(httpd_req_t* req, const char* html) {
    httpd_resp_set_type(req, "text/html; charset=UTF-8");
    return httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
}

esp_err_t rootHandler(httpd_req_t* req) { return page(req, kWebUi); }
esp_err_t marshalPageHandler(httpd_req_t* req) { return page(req, kMarshalUi); }

esp_err_t calibrationJsHandler(httpd_req_t* req) {
    httpd_resp_set_type(req, "application/javascript; charset=UTF-8");
    return httpd_resp_send(req, calibration_js_start, calibration_js_end - calibration_js_start - 1);   // 末尾の NUL を除く
}

esp_err_t stateHandler(httpd_req_t* req) {
    node::Snapshot s;
    node::snapshot(&s);
    std::string j = "{\"role\":" + std::to_string(ws2trackside_role()) + ",\"prefix\":\"" + ws2trackside_prefix() + "\",\"host\":\"" + ws2trackside_hostname() +
                    "\",\"online\":" + (s.online ? "true" : "false") + ",\"api\":" + std::to_string(s.api) +
                    ",\"fwv\":" + ju::quote(s.fwVersion) + ",\"gain\":" + std::to_string(s.gain) +
                    ",\"sentGain\":" + std::to_string(s.sentGain) + ",\"powerCycles\":" + std::to_string(s.powerCycles) +
                    ",\"clients\":" + std::to_string(sio::clientCount()) + ",\"race\":\"" + race::statusName() +
                    "\",\"laps\":" + std::to_string(race::totalLaps()) + ",\"lean\":" + (race::leanMode() ? "true" : "false") + ",\"adaptive\":" + (race::adaptiveCalibration() ? "true" : "false") + ",\"autosync\":" + (splitsync::enabled() ? "true" : "false") +
                    ",\"syncResult\":" + ju::quote(splitsync::lastResult()) +
                    ",\"sd\":" + (rec::ready() ? "true" : "false") + ",\"cnt\":{\"reads\":" + std::to_string(s.counters.reads) +
                    ",\"select\":" + std::to_string(s.counters.selectFails) + ",\"bad\":" + std::to_string(s.counters.badReads) +
                    ",\"write\":" + std::to_string(s.counters.writeFails) + ",\"badRssi\":" + std::to_string(s.counters.badRssi) +
                    "},\"nodes\":[";
    for (int i = 0; i < node::kNodes; ++i) {
        j += std::string(i ? "," : "") + "{\"f\":" + std::to_string(s.freq[i]) + ",\"r\":" + std::to_string(s.currentRssi[i]) +
             ",\"pk\":" + std::to_string(s.nodePeak[i]) + ",\"nd\":" + std::to_string(s.nodeNadir[i]) +
             ",\"en\":" + std::to_string(s.enter[i]) + ",\"ex\":" + std::to_string(s.exit[i]) +
             ",\"x\":" + (s.crossing[i] ? "1" : "0") + ",\"hz\":" + std::to_string(s.reads[i]) +
             ",\"p\":" + ju::quote(race::callsign(i)) + "}";
    }
    j += "],\"passes\":[";
    race::RecentPass rp[16];
    const int n = race::recentPasses(rp, 16);
    for (int k = 0; k < n; ++k) {
        char b[96];
        snprintf(b, sizeof b, "%s{\"n\":%d,\"pk\":%d,\"t\":%.3f,\"lap\":%s}", k ? "," : "", rp[k].node, rp[k].peak, rp[k].sinceStart,
                 rp[k].counted ? "true" : "false");
        j += b;
    }
    j += "]}";
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");   // Primary の「Sync to Splits」が読み戻す
    return sendJson(req, j);
}

esp_err_t setHandler(httpd_req_t* req) {
    char q[320] = {0}, v[160];
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");   // Primary の「Sync to Splits」から呼ばれる
    httpd_req_get_url_query_str(req, q, sizeof q);
    if (httpd_query_key_value(q, "n", v, sizeof v) == ESP_OK) {
        const int n = atoi(v);
        char x[8] = {0};
        if (httpd_query_key_value(q, "en", x, sizeof x) == ESP_OK) node::setEnterAt(n, (uint8_t)std::clamp(atoi(x), 0, 255));
        if (httpd_query_key_value(q, "ex", x, sizeof x) == ESP_OK) node::setExitAt(n, (uint8_t)std::clamp(atoi(x), 0, 255));
    }
    if (httpd_query_key_value(q, "gain", v, sizeof v) == ESP_OK) node::setGain(atoi(v));
    if (httpd_query_key_value(q, "adaptive", v, sizeof v) == ESP_OK) race::setAdaptiveCalibration(atoi(v) != 0);
    if (httpd_query_key_value(q, "autosync", v, sizeof v) == ESP_OK) {
        splitsync::setEnabled(atoi(v) != 0);
        if (atoi(v)) splitsync::trigger();   // オンにしたら今の値をすぐ送る
    }
    // ?lv=周波数:enter:exit,...  Primary の Auto sync to Splits から。同じ周波数の席に入れる
    if (httpd_query_key_value(q, "lv", v, sizeof v) == ESP_OK) {
        if (!ws2trackside_is_split()) return sendJson(req, "{\"ok\":false,\"error\":\"Not a Split\"}");
        node::Snapshot sn;
        node::snapshot(&sn);
        int applied = 0;
        char* save = nullptr;
        for (char* tok = strtok_r(v, ",", &save); tok; tok = strtok_r(nullptr, ",", &save)) {
            int f, en, ex;
            if (sscanf(tok, "%d:%d:%d", &f, &en, &ex) != 3 || f <= 0) continue;
            for (int i = 0; i < node::kNodes; ++i) {
                if (sn.freq[i] != f) continue;
                if (sn.enter[i] != en) node::setEnterAt(i, (uint8_t)std::clamp(en, 0, 255));
                if (sn.exit[i] != ex) node::setExitAt(i, (uint8_t)std::clamp(ex, 0, 255));
                ++applied;
            }
        }
        race::levelsPushed();
        ESP_LOGI(TAG, "levels from the Primary: %d seats", applied);
        return sendJson(req, "{\"ok\":true,\"applied\":" + std::to_string(applied) + "}");
    }
    // ?role=N (0 = Primary, 1..3 = Split N) と ?prefix=名前 (ホスト名のプレフィックス)。保存して再起動 (ホスト名が変わる)
    char pf[WS2TRACKSIDE_PREFIX_MAX + 2] = {0};
    const bool hasPrefix = httpd_query_key_value(q, "prefix", pf, sizeof pf) == ESP_OK;
    const bool hasRole = httpd_query_key_value(q, "role", v, sizeof v) == ESP_OK;
    if (hasRole || hasPrefix) {
        if (race::status() != race::Status::Ready) return sendJson(req, "{\"ok\":false,\"error\":\"Not during a race\"}");
        const int role = hasRole ? atoi(v) : ws2trackside_role();
        if (hasPrefix && !ws2trackside_prefix_valid(pf))
            return sendJson(req, "{\"ok\":false,\"error\":\"Prefix: 1-20 of a-z, 0-9 and '-' (not at either end)\"}");
        if (!ws2trackside_role_save(role, hasPrefix ? pf : nullptr)) return sendJson(req, "{\"ok\":false,\"error\":\"Bad role\"}");
        ESP_LOGI(TAG, "role -> %d, prefix -> %s, restarting", role, hasPrefix ? pf : ws2trackside_prefix());
        sendJson(req, "{\"ok\":true,\"restart\":true}");
        xTaskCreate([](void*) { vTaskDelay(pdMS_TO_TICKS(500)); esp_restart(); }, "restart", 2048, nullptr, 5, nullptr);
        return ESP_OK;
    }
    if (httpd_query_key_value(q, "f", v, sizeof v) == ESP_OK) {
        uint16_t f[node::kNodes] = {};
        char* save = nullptr;
        int i = 0;
        for (char* tok = strtok_r(v, ",", &save); tok && i < node::kNodes; tok = strtok_r(nullptr, ",", &save))
            f[i++] = (uint16_t)atoi(tok);
        node::setFrequencies(f);
    }
    return sendJson(req, "{\"ok\":true}");
}

esp_err_t racesHandler(httpd_req_t* req) { return sendJson(req, saved::listJson(60)); }

esp_err_t fileHandler(httpd_req_t* req, const char* ext) {
    std::string txt;
    if (!rec::readFile(queryKey(req), ext, &txt)) return sendJson(req, "{}", "404 Not Found");
    return sendJson(req, txt);
}
esp_err_t raceHandler(httpd_req_t* req) { return fileHandler(req, "json"); }
esp_err_t histHandler(httpd_req_t* req) { return fileHandler(req, "hist"); }

// RotorHazard のマーシャル画面の resave_laps と同じ: 保存して、Connector の laps_resave で FPVTrackside に送る
esp_err_t marshalHandler(httpd_req_t* req) {
    const std::string id = queryKey(req);
    if (id.empty() || req->content_len <= 0 || req->content_len > 65536)
        return sendJson(req, "{\"ok\":false,\"error\":\"bad request\"}", "400 Bad Request");
    std::string body(req->content_len, '\0');
    size_t got = 0;
    while (got < body.size()) {
        const int r = httpd_req_recv(req, &body[got], body.size() - got);
        if (r <= 0) return ESP_FAIL;
        got += (size_t)r;
    }
    saved::Race r;
    if (!r.load(id)) return sendJson(req, "{\"ok\":false,\"error\":\"no race\"}", "404 Not Found");
    cJSON* in = cJSON_Parse(body.c_str());
    cJSON* ni = in ? cJSON_GetObjectItem(in, "node_index") : nullptr;
    cJSON* seat = cJSON_IsNumber(ni) ? r.seatByNode(ni->valueint) : nullptr;
    if (!seat) {
        cJSON_Delete(in);
        return sendJson(req, "{\"ok\":false,\"error\":\"bad data\"}", "400 Bad Request");
    }
    saved::resaveSeat(seat, cJSON_GetObjectItem(in, "laps"), cJSON_GetObjectItem(in, "enter_at"), cJSON_GetObjectItem(in, "exit_at"));
    cJSON_Delete(in);
    const bool saved = r.save();
    std::string err;
    const bool sent = saved && race::sendSavedLaps(r, seat, &err);
    return sendJson(req, std::string("{\"ok\":") + (saved ? "true" : "false") + ",\"sent\":" + (sent ? "true" : "false") +
                             (err.empty() ? "" : ",\"error\":" + ju::quote(err)) + "}");
}

// SD に 64KB 書いて読み戻し、消す (レース中は不可)。?khz=10000&width=1 で SD の電源を入れ直してマウントし直してから
esp_err_t sdtestHandler(httpd_req_t* req) {
    if (race::status() != race::Status::Ready) return sendJson(req, "{\"ok\":false,\"error\":\"Cannot test during a race\"}");
    const int khz = queryInt(req, "khz", 0), width = queryInt(req, "width", 4);
    if (khz > 0) {
        if (khz < 400 || khz > 40000 || (width != 1 && width != 4))
            return sendJson(req, "{\"ok\":false,\"error\":\"khz 400-40000, width 1 or 4\"}");
        if (!rec::remount(khz, width)) return sendJson(req, "{\"ok\":false,\"error\":\"remount failed\"}");
        saved::indexRebuild();
    }
    if (!rec::ready()) return sendJson(req, "{\"ok\":false,\"error\":\"no SD\"}");
    static uint8_t buf[4096];   // 内部 RAM
    const char* p = SD_MOUNT "/sdtest.tmp";
    const int kChunks = 16;
    const int64_t t0 = esp_timer_get_time();
    std::string err;
    if (FILE* f = fopen(p, "wb")) {
        for (int c = 0; c < kChunks && err.empty(); ++c) {
            for (size_t i = 0; i < sizeof buf; ++i) buf[i] = (uint8_t)(i * 7 + c * 13);
            if (fwrite(buf, 1, sizeof buf, f) != sizeof buf) err = "write";
        }
        if (err.empty() && (fflush(f) != 0 || fsync(fileno(f)) != 0)) err = "sync";
        if (fclose(f) != 0 && err.empty()) err = "close";
    } else {
        err = "open";
    }
    const int64_t t1 = esp_timer_get_time();
    if (err.empty()) {
        if (FILE* f = fopen(p, "rb")) {
            for (int c = 0; c < kChunks && err.empty(); ++c) {
                if (fread(buf, 1, sizeof buf, f) != sizeof buf) err = "read";
                for (size_t i = 0; i < sizeof buf && err.empty(); ++i)
                    if (buf[i] != (uint8_t)(i * 7 + c * 13)) err = "verify";
            }
            fclose(f);
        } else {
            err = "reopen";
        }
    }
    unlink(p);
    char j[160];
    snprintf(j, sizeof j, "{\"ok\":%s,\"error\":\"%s\",\"bytes\":%d,\"write_ms\":%d}", err.empty() ? "true" : "false",
             err.c_str(), kChunks * (int)sizeof buf, (int)((t1 - t0) / 1000));
    return sendJson(req, j);
}

}  // namespace

void start() {
    srv::addUri("/", HTTP_GET, rootHandler);
    srv::addUri("/marshal", HTTP_GET, marshalPageHandler);
    srv::addUri("/calibration.js", HTTP_GET, calibrationJsHandler);
    srv::addUri("/api/state", HTTP_GET, stateHandler, true);
    srv::addUri("/api/set", HTTP_GET, setHandler);
    srv::addUri("/api/races", HTTP_GET, racesHandler);
    srv::addUri("/api/race", HTTP_GET, raceHandler);
    srv::addUri("/api/hist", HTTP_GET, histHandler);
    srv::addUri("/api/marshal", HTTP_POST, marshalHandler);
    srv::addUri("/api/sdtest", HTTP_GET, sdtestHandler);
}

}  // namespace web
