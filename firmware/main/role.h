// この ws2trackside の役割: Primary (周回のゲート) か Split 1..3 (区間ゲート)。Web 画面で選び NVS に保存
// ホスト名は <プレフィックス>-primary / <プレフィックス>-split<N>。プレフィックスの既定は ws2ts (config.h)、Web 画面で変えられる
// (同じ LAN に別の組を置くとき用。Sync to Splits は自分と同じプレフィックスの Split を探す)
//
// Split にすると:
//   - ホスト名が <プレフィックス>-split<N> になる (FPVTrackside で別のタイマーとして登録するため)
//   - FPVTrackside にマーシャル機能なしと名乗る。FPVTrackside はマーシャルの修正を全タイマーに送るので、
//     受けると Split の記録が Primary の周回で上書きされ、送り返すと区間の通過が周回になってしまう
//   - 通過 (ts_lap_data) はそのまま送る。FPVTrackside は Role が Split のタイマーの通過を区間タイムにする
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WS2TRACKSIDE_ROLE_PRIMARY 0
#define WS2TRACKSIDE_ROLE_MAX_SPLIT 3
#define WS2TRACKSIDE_PREFIX_MAX 20     // 英小文字・数字・'-' (先頭と末尾は '-' 以外)

void ws2trackside_role_load(void);          // nvs_flash_init の後、eth_start の前に呼ぶ
int ws2trackside_role(void);                // 0 = Primary, 1..3 = Split N
bool ws2trackside_is_split(void);
const char* ws2trackside_prefix(void);      // "ws2ts"
const char* ws2trackside_hostname(void);    // "ws2ts-primary" / "ws2ts-split1" ...
bool ws2trackside_prefix_valid(const char* prefix);
const char* ws2trackside_role_name(void);   // "Primary" / "Split 1" ...
bool ws2trackside_role_save(int role, const char* prefix);   // prefix = NULL で変えない。次の起動から有効

#ifdef __cplusplus
}
#endif
