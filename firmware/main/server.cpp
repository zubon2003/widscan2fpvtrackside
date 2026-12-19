#include "server.h"

#include <unistd.h>
#include "config.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sio.h"

namespace srv {
namespace {

const char* TAG = "srv";
httpd_handle_t server = nullptr;
volatile int64_t lastSeenUs = 0;

esp_err_t oneShot(httpd_req_t* req) {
    touch();
    httpd_resp_set_hdr(req, "Connection", "close");
    const esp_err_t r = ((esp_err_t (*)(httpd_req_t*))req->user_ctx)(req);
    httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
    return r;
}

esp_err_t keepAlive(httpd_req_t* req) {
    touch();
    return ((esp_err_t (*)(httpd_req_t*))req->user_ctx)(req);
}

void onClose(httpd_handle_t, int fd) {
    sio::closed(fd);
    close(fd);
}

}  // namespace

void start() {
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = HTTP_PORT;
    cfg.ctrl_port = 32770;
    cfg.max_open_sockets = 12;
    cfg.lru_purge_enable = true;
    cfg.close_fn = onClose;
    cfg.stack_size = 8192;
    cfg.core_id = 0;
    cfg.max_uri_handlers = 16;
    ESP_ERROR_CHECK(httpd_start(&server, &cfg));
    ESP_LOGI(TAG, "HTTP server on port %d", HTTP_PORT);
}

httpd_handle_t handle() { return server; }

bool queueWork(httpd_work_fn_t fn, void* arg) { return server && httpd_queue_work(server, fn, arg) == ESP_OK; }

void addUri(const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*), bool keep) {
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
    u.handler = keep ? keepAlive : oneShot;
    u.user_ctx = (void*)handler;
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &u));
}

void touch() { lastSeenUs = esp_timer_get_time(); }

}  // namespace srv

extern "C" uint32_t server_idle_ms(void) {
    if (sio::clientCount()) return 0;
    return (uint32_t)((esp_timer_get_time() - srv::lastSeenUs) / 1000);
}
