#include "storage_volume.h"

#include "esp_littlefs.h"
#include "esp_partition.h"
#include <algorithm>
#include <array>
#include <cstdint>

namespace flint::firmware {
namespace {
bool isErased(const esp_partition_t &partition) {
    if (!partition.size)
        return false;
    // One KiB of stack only on the provisioning path; visit every byte before formatting.
    alignas(uint32_t) std::array<uint8_t, 1024> buffer;
    constexpr auto programmed = [](uint8_t b) { return b != 0xff; };
    for (size_t offset = 0; offset < partition.size;) {
        const auto count = std::min(buffer.size(), size_t(partition.size) - offset);
        if (esp_partition_read(&partition, offset, buffer.data(), count) != ESP_OK)
            return false;
        if (std::any_of(buffer.begin(), buffer.begin() + count, programmed))
            return false;
        offset += count;
    }
    return true;
}
} // namespace

bool mountStorageVolume(const char *label, const char *path, bool readOnly) {
    const auto *partition =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label);
    if (!partition)
        return false;
    esp_vfs_littlefs_conf_t config{};
    config.base_path = path;
    config.partition = partition;
    config.read_only = readOnly;

    // The non-formatting mount path cleans up its context on error.
    const auto result = esp_vfs_littlefs_register(&config);
    if (result == ESP_OK)
        return true;
    if (readOnly || result != ESP_FAIL || !isErased(*partition))
        return false;

    config.format_if_mount_failed = true;
    return esp_vfs_littlefs_register(&config) == ESP_OK;
}
} // namespace flint::firmware
