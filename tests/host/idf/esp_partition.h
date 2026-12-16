#pragma once
#include "esp_err.h"
#include <cstddef>
#include <cstdint>

inline constexpr int ESP_PARTITION_TYPE_DATA = 1, ESP_PARTITION_SUBTYPE_ANY = 0xff;
struct esp_partition_t {
    uint32_t size;
};
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label);
esp_err_t esp_partition_read(
    const esp_partition_t *partition, size_t offset, void *data, size_t count);
