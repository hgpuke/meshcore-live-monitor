#include "board_storage.hpp"
#include "board.h"
#include "memory.hpp"

#include "esp_vfs_fat.h"
#if CONFIG_IDF_TARGET_ESP32S3
#include "driver/sdmmc_host.h"
#include "esp_littlefs.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <array>
#else
#include "driver/sdspi_host.h"
#endif

namespace board_storage {
namespace {
#if CONFIG_IDF_TARGET_ESP32S3
bool blank_partition(const esp_partition_t* partition) {
    std::array<uint8_t, 512> bytes;
    for (size_t offset = 0; offset < partition->size; offset += bytes.size()) {
        const auto size = std::min<size_t>(bytes.size(), partition->size - offset);
        if (esp_partition_read(partition, offset, bytes.data(), size) != ESP_OK ||
            !std::all_of(bytes.begin(), bytes.begin() + size, [](uint8_t byte) { return byte == 0xff; })) return false;
        if (offset % (64 * 1024) == 0) vTaskDelay(1);
    }
    return true;
}

bool mount_littlefs(const char* root, const char* label) {
    const auto* partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_LITTLEFS, label);
    if (!partition) {
        ESP_LOGE(tag, "Missing %s flash partition", label);
        return false;
    }
    esp_vfs_littlefs_conf_t config{};
    config.base_path = root;
    config.partition_label = label;
    auto result = esp_vfs_littlefs_register(&config);
    if (result == ESP_FAIL && blank_partition(partition)) {
        config.format_if_mount_failed = true;
        result = esp_vfs_littlefs_register(&config);
    }
    if (result != ESP_OK) ESP_LOGE(tag, "Could not mount %s: %s", label, esp_err_to_name(result));
    return result == ESP_OK;
}
#endif
} // namespace

esp_err_t mount_sd() {
    esp_vfs_fat_sdmmc_mount_config_t config{};
    config.max_files = 2;
    sdmmc_card_t* card = nullptr;
#if CONFIG_IDF_TARGET_ESP32S3
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = board::sd_khz;
    auto slot = sdmmc_slot_config_t SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = static_cast<gpio_num_t>(board::sd_clock);
    slot.cmd = static_cast<gpio_num_t>(board::sd_cmd);
    slot.d0 = static_cast<gpio_num_t>(board::sd_d0);
    return esp_vfs_fat_sdmmc_mount(sd_root, &host, &slot, &config, &card);
#else
    spi_bus_config_t bus{};
    bus.mosi_io_num = board::sd_mosi;
    bus.miso_io_num = board::sd_miso;
    bus.sclk_io_num = board::sd_clock;
    bus.quadwp_io_num = bus.quadhd_io_num = -1;
    bus.data4_io_num = bus.data5_io_num = bus.data6_io_num = bus.data7_io_num = -1;
    const auto result = spi_bus_initialize(board::sd_host, &bus, SPI_DMA_CH_AUTO);
    if (result != ESP_OK) return result;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = board::sd_host;
    host.max_freq_khz = board::sd_khz;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = board::sd_host;
    slot.gpio_cs = static_cast<gpio_num_t>(board::sd_cs);
    const auto mounted = esp_vfs_fat_sdspi_mount(sd_root, &host, &slot, &config, &card);
    if (mounted != ESP_OK) spi_bus_free(board::sd_host);
    return mounted;
#endif
}

bool mount_state() {
#if CONFIG_IDF_TARGET_ESP32S3
    return mount_littlefs("/state", "state");
#else
    return false;
#endif
}

bool mount_history() {
#if CONFIG_IDF_TARGET_ESP32S3
    return mount_littlefs(history_root, "history");
#else
    return false;
#endif
}
} // namespace board_storage
