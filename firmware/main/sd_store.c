// microSD のマウント (Waveshare ESP32-P4-ETH)
#include <stdbool.h>
#include <sys/stat.h>
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "driver/gpio.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "config.h"

static const char *TAG = "sd";

static sdmmc_card_t *s_card = NULL;
static sd_pwr_ctrl_handle_t s_pwr = NULL;

void sd_unmount(void)
{
    if (s_card) {
        esp_vfs_fat_sdcard_unmount(SD_MOUNT, s_card);
        s_card = NULL;
    }
    if (s_pwr) {
        sd_pwr_ctrl_del_on_chip_ldo(s_pwr);
        s_pwr = NULL;
    }
}

// khz: SD のクロック、width: データ線の本数 (1 or 4)。power_cycle でカードの電源を入れ直す
// (書き込みエラーで止まったカードを、P4 を再起動せずに戻すため)
bool sd_mount_with(int khz, int width, bool power_cycle)
{
#if SD_ENABLE
    sd_unmount();
    gpio_config_t io = {0};
    io.pin_bit_mask = 1ULL << SD_PWR_EN_GPIO;
    io.mode = GPIO_MODE_OUTPUT;
    gpio_config(&io);
    if (power_cycle) {
        gpio_set_level(SD_PWR_EN_GPIO, 1);   // High = カードの電源オフ
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    gpio_set_level(SD_PWR_EN_GPIO, 0);

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = khz;

    sd_pwr_ctrl_ldo_config_t ldo = {0};
    ldo.ldo_chan_id = SD_LDO_CHAN;
    if (sd_pwr_ctrl_new_on_chip_ldo(&ldo, &s_pwr) != ESP_OK) {
        ESP_LOGE(TAG, "LDO%d init failed", SD_LDO_CHAN);
        s_pwr = NULL;
        return false;
    }
    host.pwr_ctrl_handle = s_pwr;
    vTaskDelay(pdMS_TO_TICKS(SD_POWER_SETTLE_MS));   // 電源が安定してからカードを初期化する

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = width;

    esp_vfs_fat_sdmmc_mount_config_t mc = {0};
    mc.format_if_mount_failed = false;
    mc.max_files = 6;
    mc.allocation_unit_size = 16 * 1024;

    esp_err_t r = esp_vfs_fat_sdmmc_mount(SD_MOUNT, &host, &slot, &mc, &s_card);
    if (r != ESP_OK) {
        ESP_LOGW(TAG, "no SD card (%s) - recording disabled", esp_err_to_name(r));
        s_card = NULL;
        sd_pwr_ctrl_del_on_chip_ldo(s_pwr);
        s_pwr = NULL;
        return false;
    }
    sdmmc_card_print_info(stdout, s_card);
    ESP_LOGI(TAG, "mounted at %d kHz, %d-bit", khz, width);
    mkdir(SD_RACE_DIR, 0775);
    return true;
#else
    return false;
#endif
}

bool sd_mount(void)
{
    return sd_mount_with(SD_FREQ_KHZ, SD_BUS_WIDTH, false);
}
