// Socket.IO (Engine.IO v4) サーバ。FPVTrackside (SocketIOClient 3.0.8, EIO=4) の接続手順:
//   1. GET /socket.io/?EIO=4&transport=polling  -> 応答本文に "websocket" があれば
//   2. 新しい WebSocket で /socket.io/?EIO=4&transport=websocket に接続
//      server: 0{open}  client: 40  server: 40{"sid":..}
// その後のイベントは start() に渡した関数が受ける。すべて httpd タスクで呼ばれる。
#pragma once
#include <string>
#include "cJSON.h"

namespace sio {

using EventHandler = void (*)(int fd, long id, const char* name, cJSON* arg);
using ConnectHandler = void (*)(int fd);

// /socket.io/ を登録する (srv::start の後)
void start(EventHandler onEvent, ConnectHandler onConnect);
void emit(const char* event, const std::string& jsonArg);                 // 全クライアントへ
void emitTo(int fd, const char* event, const std::string& jsonArg);
void ack(int fd, long id, const std::string& payload);                    // id < 0 なら何もしない
void ping();                                                              // Engine.IO の ping
int clientCount();
void closed(int fd);                                                      // ソケットが閉じた (srv から)

}  // namespace sio
