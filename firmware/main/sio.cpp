#include "sio.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "server.h"

namespace sio {
namespace {

const char* TAG = "sio";

// クライアント (httpd タスク内でのみ触る)
struct Client {
    int fd = -1;
    bool sio = false;   // Socket.IO の名前空間接続 (40) 済み
};
constexpr int kMaxClients = 8;
Client clients[kMaxClients];
EventHandler eventHandler;
ConnectHandler connectHandler;

std::string newSid() {
    char b[21];
    for (int i = 0; i < 20; ++i) b[i] = "0123456789abcdefghijklmnopqrstuvwxyz"[esp_random() % 36];
    b[20] = 0;
    return b;
}

Client* find(int fd) {
    for (auto& c : clients)
        if (c.fd == fd) return &c;
    return nullptr;
}

void add(int fd) {
    if (find(fd)) return;
    for (auto& c : clients)
        if (c.fd < 0) {
            c.fd = fd, c.sio = false;
            return;
        }
    ESP_LOGW(TAG, "too many socket.io clients");
}

esp_err_t sendText(int fd, const std::string& s) {
    httpd_ws_frame_t fr;
    memset(&fr, 0, sizeof fr);
    fr.final = true;
    fr.type = HTTPD_WS_TYPE_TEXT;
    fr.payload = (uint8_t*)s.data();
    fr.len = s.size();
    return httpd_ws_send_frame_async(srv::handle(), fd, &fr);
}

// sioOnly = false なら Engine.IO レベル (ping) にも使う
void broadcast(const std::string& s, bool sioOnly) {
    for (auto& c : clients) {
        if (c.fd < 0 || (sioOnly && !c.sio)) continue;
        if (httpd_ws_get_fd_info(srv::handle(), c.fd) != HTTPD_WS_CLIENT_WEBSOCKET || sendText(c.fd, s) != ESP_OK) {
            ESP_LOGI(TAG, "drop client fd %d", c.fd);
            c.fd = -1, c.sio = false;
        }
    }
}

std::string openPacket(bool advertiseWs, const std::string& sid) {
    return "0{\"sid\":\"" + sid + "\",\"upgrades\":[" + (advertiseWs ? "\"websocket\"" : "") +
           "],\"pingInterval\":25000,\"pingTimeout\":60000,\"maxPayload\":1000000}";
}

void handleSio(int fd, const char* p) {
    Client* c = find(fd);
    switch (p[0]) {
    case '0':   // CONNECT
        if (c) c->sio = true;
        sendText(fd, "40{\"sid\":\"" + newSid() + "\"}");
        ESP_LOGI(TAG, "socket.io client connected (fd %d)", fd);
        if (connectHandler) connectHandler(fd);
        break;
    case '1':   // DISCONNECT
        if (c) c->sio = false;
        break;
    case '2': {   // EVENT: 2[/ns,][id][...]
        const char* q = p + 1;
        if (*q == '/') {
            q = strchr(q, ',');
            if (!q) return;
            ++q;
        }
        long id = -1;
        if (isdigit((unsigned char)*q)) {
            char* end;
            id = strtol(q, &end, 10);
            q = end;
        }
        cJSON* root = cJSON_Parse(q);
        if (cJSON_IsArray(root)) {
            cJSON* nm = cJSON_GetArrayItem(root, 0);
            if (cJSON_IsString(nm) && eventHandler) eventHandler(fd, id, nm->valuestring, cJSON_GetArrayItem(root, 1));
        }
        cJSON_Delete(root);
        break;
    }
    default:
        break;
    }
}

void handleEio(int fd, const char* s) {
    switch (s[0]) {
    case '2': sendText(fd, std::string("3") + (s + 1)); break;   // ping -> pong
    case '3': break;                                              // pong
    case '1': closed(fd); break;                                  // close
    case '4': handleSio(fd, s + 1); break;                        // message
    default: break;
    }
}

// WebSocket のハンドシェイクが済んだ: クライアントを登録し Engine.IO の open を送る
esp_err_t wsOpened(httpd_req_t* req) {
    const int fd = httpd_req_to_sockfd(req);
    add(fd);
    sendText(fd, openPacket(false, newSid()));
    return ESP_OK;
}

esp_err_t handler(httpd_req_t* req) {
    srv::touch();
    const int fd = httpd_req_to_sockfd(req);
    if (req->method == HTTP_GET) {
        char q[200] = {0}, tr[16] = {0};
        bool ws = false;
        if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK &&
            httpd_query_key_value(q, "transport", tr, sizeof tr) == ESP_OK)
            ws = !strcmp(tr, "websocket");
        if (!ws) {
            // polling のハンドシェイク: 本文に "websocket" があればクライアントは WebSocket に切り替える
            const std::string body = openPacket(true, newSid());
            httpd_resp_set_type(req, "text/plain; charset=UTF-8");
            httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
            httpd_resp_set_hdr(req, "Connection", "close");
            const esp_err_t r = httpd_resp_send(req, body.c_str(), body.size());
            httpd_sess_trigger_close(req->handle, fd);
            return r;
        }
        // IDF v6 はハンドシェイク時にハンドラを呼ばない (ws_post_handshake_cb で処理)。v5.x はここに来る
#if CONFIG_HTTPD_WS_POST_HANDSHAKE_CB_SUPPORT
        return ESP_OK;
#else
        return wsOpened(req);
#endif
    }
    httpd_ws_frame_t fr;
    memset(&fr, 0, sizeof fr);
    esp_err_t r = httpd_ws_recv_frame(req, &fr, 0);
    if (r != ESP_OK) return r;
    if (fr.len == 0) return ESP_OK;
    if (fr.len > 65536) return ESP_FAIL;
    std::string buf(fr.len, '\0');
    fr.payload = (uint8_t*)&buf[0];
    r = httpd_ws_recv_frame(req, &fr, fr.len);
    if (r != ESP_OK) return r;
    if (fr.type == HTTPD_WS_TYPE_TEXT) handleEio(fd, buf.c_str());
    return ESP_OK;
}

}  // namespace

void start(EventHandler onEvent, ConnectHandler onConnect) {
    eventHandler = onEvent;
    connectHandler = onConnect;
    httpd_uri_t u = {};
    u.uri = "/socket.io/";
    u.method = HTTP_GET;
    u.handler = handler;
    u.is_websocket = true;
#if CONFIG_HTTPD_WS_POST_HANDSHAKE_CB_SUPPORT
    u.ws_post_handshake_cb = wsOpened;
#endif
    ESP_ERROR_CHECK(httpd_register_uri_handler(srv::handle(), &u));
}

void emit(const char* event, const std::string& jsonArg) {
    broadcast(std::string("42[\"") + event + "\"," + jsonArg + "]", true);
}

void emitTo(int fd, const char* event, const std::string& jsonArg) {
    sendText(fd, std::string("42[\"") + event + "\"," + jsonArg + "]");
}

void ack(int fd, long id, const std::string& payload) {
    if (id < 0) return;
    sendText(fd, "43" + std::to_string(id) + "[" + payload + "]");
}

void ping() { broadcast("2", false); }

int clientCount() {
    int n = 0;
    for (auto& c : clients)
        if (c.fd >= 0 && c.sio) ++n;
    return n;
}

void closed(int fd) {
    for (auto& c : clients)
        if (c.fd == fd) c.fd = -1, c.sio = false;
}

}  // namespace sio
