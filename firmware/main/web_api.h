// Web 画面と API (http://ws2ts-primary.local:5000/)
//   /                 校正画面 (web_ui.h)
//   /marshal          マーシャル画面 (web_marshal.h)
//   /calibration.js   RotorHazard の calibration.py の JS 版 (calibration.js)
//   /api/state        受信機と席の状態 (校正画面が 100ms ごとに読む)
//   /api/set          ?n=0&en=125&ex=105  ?gain=45  ?f=5658,5695,...  ?role=1
//   /api/races        保存したレースの一覧 / /api/race?id=K  レースと周回 / /api/hist?id=K  RSSI 履歴
//   /api/marshal      POST ?id=K  {"node_index":N,"laps":[..],"enter_at":..,"exit_at":..}  (RotorHazard の resave_laps)
//   /api/sdtest       SD の書き込みの確認 (?khz=10000&width=1 でマウントし直してから)
#pragma once

namespace web {

void start();   // URI を登録する (srv::start の後)

}  // namespace web
