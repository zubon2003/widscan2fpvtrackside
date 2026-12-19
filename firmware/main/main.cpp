// Widscan58 (XIAO ESP32-C5) -> FPVTrackside 用 RotorHazard 互換タイマー (Waveshare ESP32-P4-ETH-PoE)
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "config.h"
#include "esp_log.h"
#include "ws_node.h"
#include "race.h"
#include "server.h"
#include "web_api.h"
#include "recorder.h"
#include "role.h"
#include "saved_race.h"
#include "split_sync.h"

extern "C" void eth_start(void);

extern "C" void app_main(void)
{
    // C5 を先に起動させる (GPIO にもまだ触らない)
    vTaskDelay(pdMS_TO_TICKS(BOOT_IDLE_MS));

    esp_err_t r = nvs_flash_init();
    if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        r = nvs_flash_init();
    }
    ESP_ERROR_CHECK(r);

    ws2trackside_role_load();   // Primary / Split N (ホスト名が決まるので eth_start の前)
    eth_start();
    rec::start();    // microSD (なければ記録なしで動作)
    node::start();   // Widscan58 との UART (RotorHazard ノードプロトコル)
    srv::start();    // HTTP サーバ
    race::start();   // RotorHazard のレースと Connector-FPVTrackSide (Socket.IO)
    splitsync::start();   // Primary → Split の EnterAt / ExitAt (Auto sync to Splits)
    web::start();    // 校正画面・マーシャル画面
    saved::indexStart();   // 保存したレースの一覧の索引 (裏で SD を読む)
    ESP_LOGI("main", "ws2trackside started");
}
