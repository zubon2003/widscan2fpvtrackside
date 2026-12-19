#include "split_sync.h"

#include <stdio.h>
#include <string.h>
#include "config.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mdns.h"
#include "nvs.h"
#include "role.h"
#include "ws_node.h"

namespace splitsync {
namespace {
const char* TAG = "splitsync";
constexpr int kResolveMs = 1500;
constexpr int kHttpMs = 2000;

TaskHandle_t task;
SemaphoreHandle_t rmtx;
bool on = false;
std::string result;

void setResult(const std::string& r) {
    xSemaphoreTake(rmtx, portMAX_DELAY);
    result = r;
    xSemaphoreGive(rmtx);
}

// 3 台を同時に問い合わせる (順番にやると見つからない台ごとに待つ)
void resolveAll(esp_ip4_addr_t ip[WS2TRACKSIDE_ROLE_MAX_SPLIT], bool found[WS2TRACKSIDE_ROLE_MAX_SPLIT]) {
    mdns_search_once_t* q[WS2TRACKSIDE_ROLE_MAX_SPLIT] = {};
    char host[48];
    for (int n = 0; n < WS2TRACKSIDE_ROLE_MAX_SPLIT; ++n) {
        found[n] = false;
        snprintf(host, sizeof host, "%s-split%d", ws2trackside_prefix(), n + 1);
        q[n] = mdns_query_async_new(host, nullptr, nullptr, MDNS_TYPE_A, kResolveMs, 1, nullptr);
    }
    for (int n = 0; n < WS2TRACKSIDE_ROLE_MAX_SPLIT; ++n) {
        if (!q[n]) continue;
        mdns_result_t* res = nullptr;
        uint8_t cnt = 0;
        mdns_query_async_get_results(q[n], kResolveMs + 500, &res, &cnt);
        for (mdns_result_t* r = res; r && !found[n]; r = r->next)
            for (mdns_ip_addr_t* a = r->addr; a; a = a->next)
                if (a->addr.type == ESP_IPADDR_TYPE_V4) {
                    ip[n] = a->addr.u_addr.ip4;
                    found[n] = true;
                    break;
                }
        if (res) mdns_query_results_free(res);
        mdns_query_async_delete(q[n]);
    }
}

// HTTP/1.0 の GET を 1 回。esp_http_client は HTTPS (mbedTLS) まで引き込みアプリが 200KB 以上大きくなるので使わない
bool httpGet(const esp_ip4_addr_t& ip, const std::string& path, std::string* body) {
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return false;
    timeval tv{kHttpMs / 1000, (kHttpMs % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(HTTP_PORT);
    a.sin_addr.s_addr = ip.addr;
    std::string resp;
    bool ok = false;
    if (connect(fd, (sockaddr*)&a, sizeof a) == 0) {
        const std::string req = "GET " + path + " HTTP/1.0\r\nHost: split\r\nConnection: close\r\n\r\n";
        if (send(fd, req.data(), req.size(), 0) == (int)req.size()) {
            char buf[256];
            int n;
            while ((n = recv(fd, buf, sizeof buf, 0)) > 0 && resp.size() < 2048) resp.append(buf, n);
            ok = resp.compare(0, 12, "HTTP/1.1 200") == 0 || resp.compare(0, 12, "HTTP/1.0 200") == 0;
        }
    }
    close(fd);
    const size_t hdrEnd = resp.find("\r\n\r\n");
    if (hdrEnd != std::string::npos) *body = resp.substr(hdrEnd + 4);
    return ok;
}

void syncOnce() {
    node::Snapshot sn;
    node::snapshot(&sn);
    std::string lv;
    for (int i = 0; i < node::kNodes; ++i) {
        if (!sn.freq[i]) continue;
        char b[24];
        snprintf(b, sizeof b, "%s%d:%d:%d", lv.empty() ? "" : ",", sn.freq[i], sn.enter[i], sn.exit[i]);
        lv += b;
    }
    if (lv.empty()) {
        setResult("No frequencies set");
        return;
    }
    esp_ip4_addr_t ip[WS2TRACKSIDE_ROLE_MAX_SPLIT];
    bool found[WS2TRACKSIDE_ROLE_MAX_SPLIT];
    resolveAll(ip, found);
    std::string res;
    for (int n = 0; n < WS2TRACKSIDE_ROLE_MAX_SPLIT; ++n) {
        if (!found[n]) continue;
        std::string body;
        const bool ok = httpGet(ip[n], "/api/set?lv=" + lv, &body) && body.find("\"ok\":true") != std::string::npos;
        const char* why = ok ? "OK" : body.find("Not a Split") != std::string::npos ? "is set to Primary" : "failed";
        res += (res.empty() ? "" : ", ") + std::string("Split ") + std::to_string(n + 1) + ": " + why;
        ESP_LOGI(TAG, "split%d (" IPSTR "): %s %s", n + 1, IP2STR(&ip[n]), why, body.c_str());
    }
    if (res.empty()) res = "No Split found (" + std::string(ws2trackside_prefix()) + "-split1..3.local)";
    ESP_LOGI(TAG, "%s  [%s]", res.c_str(), lv.c_str());
    setResult(res);
}

void syncTask(void*) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);   // 送信中に来た trigger はまとめて 1 回
        syncOnce();
    }
}
}  // namespace

void start() {
    rmtx = xSemaphoreCreateMutex();
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "autosync", &v);
        nvs_close(h);
    }
    on = v != 0;
    xTaskCreate(syncTask, "split_sync", 6144, nullptr, 3, &task);
}

bool enabled() { return on; }

void setEnabled(bool v) {
    on = v;
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "autosync", v ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

void trigger() {
    if (task && !ws2trackside_is_split()) xTaskNotifyGive(task);
}

std::string lastResult() {
    if (!rmtx) return "";
    xSemaphoreTake(rmtx, portMAX_DELAY);
    std::string r = result;
    xSemaphoreGive(rmtx);
    return r;
}

}  // namespace splitsync
