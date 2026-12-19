// Primary から Split へ EnterAt / ExitAt を送る (RotorHazard にはない機能)。
// 「Auto sync to Splits」をオンにすると、FPVTrackside がパイロット付きでレースを始めるたび (ts_race_stage、
// Adaptive Calibration の後) に、Primary の各席の EnterAt / ExitAt を <プレフィックス>-split1..3.local に送る。
// Split の席の並びは Primary と同じとは限らないので、周波数で合わせる (/api/set?lv=周波数:enter:exit,...)。
// 送るのは別タスクで、httpd (FPVTrackside の通信) は待たせない。
#pragma once
#include <string>

namespace splitsync {

void start();                  // NVS から設定を読み、送信タスクを作る (eth_start の後)
bool enabled();
void setEnabled(bool on);      // NVS に保存
void trigger();                // 今の値を送る (Primary のときだけ。送信中なら終わった後にもう一度)
std::string lastResult();      // 校正画面に出す直近の結果

}  // namespace splitsync
