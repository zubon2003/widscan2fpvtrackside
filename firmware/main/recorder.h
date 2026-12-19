// 保存したレース (microSD)。RotorHazard がレースを保存するとき (RHRace.save) にデータベースに書くものを、
// ファイルに置く:
//   races/<key>.json  レースと席ごとの周回 (SavedRaceMeta / SavedPilotRace / SavedRaceLap に当たる)
//   races/<key>.hist  席ごとの RSSI 履歴 (SavedPilotRace の history_values / history_times)
// key は Trackside のレース ID (GUID)。Trackside でやり直したレースは同じ ID で来るので上書きする
// (RotorHazard は新しいレースを作り、いちばん新しいものを使う。結果は同じ)。ID がないときは x<通し番号>。
#pragma once
#include <stdint.h>
#include <string>

namespace rec {

void start();                 // SD をマウント
bool ready();                 // SD が使えるか
// SD の電源を入れ直して、指定のクロック (kHz) とデータ線の本数でマウントし直す
bool remount(int khz, int width);

bool validKey(const std::string& key);   // ファイル名に使える (GUID か x+数字)
int nextSeq();                // 一覧の並び順用の通し番号
std::string path(const std::string& key, const char* ext);
// 書きかけで壊れないよう tmp に書いてから差し替える。PSRAM から大きく書くと SDMMC が異常になるので 4KB ずつ
bool writeFile(const std::string& key, const char* ext, const std::string& data);
bool readFile(const std::string& key, const char* ext, std::string* out);

}  // namespace rec
