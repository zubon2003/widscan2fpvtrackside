#include "recorder.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <algorithm>
#include "config.h"
#include "sdkconfig.h"

// ファイル名はレース ID (最長 41 文字) なので FATFS の長いファイル名が必須
#if !defined(CONFIG_FATFS_LFN_HEAP) && !defined(CONFIG_FATFS_LFN_STACK)
#error "FATFS の長いファイル名が無効です。sdkconfig を削除して再ビルドするか、menuconfig で FAT Filesystem support -> Long filename support を有効にしてください"
#endif
#if defined(CONFIG_FATFS_MAX_LFN) && CONFIG_FATFS_MAX_LFN < 48
#error "CONFIG_FATFS_MAX_LFN は 48 以上にしてください"
#endif
#include "esp_log.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

extern "C" bool sd_mount(void);
extern "C" bool sd_mount_with(int khz, int width, bool power_cycle);

namespace rec {
namespace {

const char* TAG = "rec";
bool sdOk = false;
SemaphoreHandle_t fmtx;   // SD の読み書きを一度に 1 つにする
uint8_t iobuf[4096];      // 内部 RAM

struct Lock {
    Lock() { xSemaphoreTake(fmtx, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(fmtx); }
};

}  // namespace

void start() {
    fmtx = xSemaphoreCreateMutex();
    sdOk = sd_mount();
}

bool ready() { return sdOk; }

bool remount(int khz, int width) {
    Lock l;
    sdOk = sd_mount_with(khz, width, true);
    return sdOk;
}

bool validKey(const std::string& k) {
    if (k.size() < 2 || k.size() > 40) return false;
    for (char c : k)
        if (!isxdigit((unsigned char)c) && c != '-' && c != 'x') return false;
    return true;
}

int nextSeq() {
    nvs_handle_t h;
    int32_t id = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return 1;
    nvs_get_i32(h, "racectr", &id);
    ++id;
    nvs_set_i32(h, "racectr", id);
    nvs_commit(h);
    nvs_close(h);
    return (int)id;
}

std::string path(const std::string& key, const char* ext) {
    return std::string(SD_RACE_DIR "/") + key + "." + ext;
}

bool writeFile(const std::string& key, const char* ext, const std::string& data) {
    if (!sdOk || !validKey(key)) return false;
    Lock l;
    const std::string p = path(key, ext), tmp = path(key, "tmp");
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = true;
    for (size_t o = 0; ok && o < data.size(); o += sizeof iobuf) {
        const size_t n = std::min(sizeof iobuf, data.size() - o);
        memcpy(iobuf, data.data() + o, n);
        ok = fwrite(iobuf, 1, n, f) == n;
    }
    if (fclose(f) != 0 || !ok) {   // 書けなかったら元のファイルは消さない
        unlink(tmp.c_str());
        ESP_LOGW(TAG, "write %s failed", p.c_str());
        return false;
    }
    unlink(p.c_str());
    return rename(tmp.c_str(), p.c_str()) == 0;
}

bool readFile(const std::string& key, const char* ext, std::string* out) {
    if (!sdOk || !validKey(key)) return false;
    Lock l;
    FILE* f = fopen(path(key, ext).c_str(), "rb");
    if (!f) return false;
    size_t n;
    out->clear();
    while ((n = fread(iobuf, 1, sizeof iobuf, f)) > 0) out->append((const char*)iobuf, n);
    fclose(f);
    return true;
}

}  // namespace rec
