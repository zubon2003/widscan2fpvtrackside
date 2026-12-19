// HTTP サーバ (port 5000)。Socket.IO (sio)、レース (race)、Web 画面 (web) が URI を登録する。
// 送信の混線を防ぐため、他のタスクからの仕事は queueWork で httpd タスクに集める。
#pragma once
#include <stdint.h>
#include "esp_http_server.h"

#ifdef __cplusplus
namespace srv {

void start();
httpd_handle_t handle();
bool queueWork(httpd_work_fn_t fn, void* arg);
// keepAlive = false: 1 リクエストごとに接続を閉じる。ブラウザの keep-alive 接続がソケットを埋めると、
// LRU 回収で送信の少ない FPVTrackside の WebSocket が閉じられることがあるため。
// keepAlive = true: 校正画面が 100ms ごとに読む /api/state 用 (張り直すと Windows の SYN 再送でグラフが止まる)
void addUri(const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*), bool keepAlive = false);
void touch();          // リクエストが来た (idle の計算用)

}  // namespace srv

extern "C" {
#endif
// FPVTrackside も Web も来ていない時間 (ms)。FPVTrackside が接続中なら 0。eth_init.c の DHCP の取り直しに使う
uint32_t server_idle_ms(void);
#ifdef __cplusplus
}
#endif
