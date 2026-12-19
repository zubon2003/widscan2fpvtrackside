// JSON と文字列の小物
#pragma once
#include <string>
#include "cJSON.h"

namespace ju {

std::string str(cJSON* obj, const char* key);      // 文字列でなければ ""
const char* item(cJSON* arr, int i);               // 配列の i 番目の文字列 (なければ "")
std::string quote(const std::string& s);           // JSON の文字列リテラル
std::string print(cJSON* j);                       // 1 行の JSON (null なら "")
std::string lower(std::string s);
// RotorHazard の RHUtils.format_time_to_str (既定の '{m}:{s}.{d}')
std::string formatTime(double millis);

}  // namespace ju
