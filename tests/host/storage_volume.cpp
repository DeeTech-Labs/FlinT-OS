#include "core/storage_volume.h"
#include "esp_littlefs.h"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition))                                                                          \
            throw std::runtime_error(#condition);                                                  \
    } while (false)

namespace {
constexpr uint32_t SparkStorageBytes = 1728 * 1024;
struct Fake {
    esp_partition_t partition{};
    std::vector<uint8_t> flash;
    bool present = true;
    bool readOnly{};
    bool initialized{};
    bool interruptFormat{};
    esp_err_t mountError = ESP_OK;
    size_t failRead = SIZE_MAX;
    size_t reads{}, bytesRead{}, plainMounts{}, formatMounts{};
} fake;

void reset(uint32_t bytes) {
    fake = {};
    fake.partition.size = bytes;
    fake.flash.assign(bytes, 0xff);
}

bool mount(bool readOnly = false) {
    fake.readOnly = readOnly;
    return flint::firmware::mountStorageVolume(
        readOnly ? "factory" : "storage", readOnly ? "/factory" : "/storage", readOnly);
}
} // namespace

const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label) {
    CHECK(type == ESP_PARTITION_TYPE_DATA && subtype == ESP_PARTITION_SUBTYPE_ANY);
    CHECK(label == std::string_view(fake.readOnly ? "factory" : "storage"));
    return fake.present ? &fake.partition : nullptr;
}

esp_err_t esp_partition_read(
    const esp_partition_t *partition, size_t offset, void *data, size_t count) {
    CHECK(partition == &fake.partition);
    CHECK(count && offset == fake.bytesRead && count <= partition->size - offset);
    ++fake.reads;
    if (fake.failRead >= offset && fake.failRead - offset < count)
        return ESP_FAIL;
    std::memcpy(data, fake.flash.data() + offset, count);
    fake.bytesRead += count;
    return ESP_OK;
}

esp_err_t esp_vfs_littlefs_register(const esp_vfs_littlefs_conf_t *config) {
    CHECK(config->base_path == std::string_view(fake.readOnly ? "/factory" : "/storage"));
    CHECK(config->read_only == fake.readOnly && !config->dont_mount && !config->grow_on_mount);
    const auto *partition = config->partition;
    if (config->partition_label)
        partition = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, config->partition_label);
    if (!partition)
        return ESP_ERR_INVALID_ARG;
    CHECK(partition == &fake.partition);
    if (config->format_if_mount_failed) {
        ++fake.formatMounts;
        CHECK(!fake.readOnly && fake.bytesRead == fake.partition.size);
    } else
        ++fake.plainMounts;
    if (fake.mountError != ESP_OK)
        return fake.mountError;
    if (fake.initialized)
        return ESP_OK;
    if (!config->format_if_mount_failed)
        return ESP_FAIL;
    // An interrupted format has programmed a byte but no readable filesystem.
    fake.flash.back() = 0;
    if (fake.interruptFormat)
        return ESP_FAIL;
    fake.initialized = true;
    return ESP_OK;
}

int main() {
    try {
        reset(SparkStorageBytes);
        fake.initialized = true;
        fake.flash.front() = 0;
        CHECK(mount());
        const auto normalReads = fake.reads;
        CHECK(fake.formatMounts == 0);
        reset(SparkStorageBytes);
        CHECK(mount());
        const auto blankReads = fake.reads;
        CHECK(fake.bytesRead == SparkStorageBytes && fake.formatMounts == 1);
        std::cout << "Spark raw reads: ordinary " << normalReads << ", erased " << blankReads
                  << std::endl;
        CHECK(normalReads == 0 && blankReads == 1728);

        // Factory is never scanned or formatted, even if blank or unreadable.
        reset(4096);
        fake.initialized = true;
        CHECK(mount(true) && fake.plainMounts == 1 && fake.reads == 0);
        fake.initialized = false;
        CHECK(!mount(true) && fake.plainMounts == 2 && fake.reads == 0 && !fake.formatMounts);
        reset(4096);
        fake.present = false;
        CHECK(!mount() && !fake.plainMounts && !fake.formatMounts && !fake.reads);
        reset(4096);
        fake.mountError = ESP_ERR_NO_MEM;
        CHECK(!mount() && fake.plainMounts == 1 && !fake.formatMounts && !fake.reads);
        reset(0);
        CHECK(!mount() && fake.plainMounts == 1 && !fake.formatMounts && !fake.reads);

        // Any programmed byte or failed read prevents formatting, including at the tail.
        constexpr size_t ShortVolume = 3 * 1024 + 1;
        for (auto offset : {size_t(0), size_t(1023), size_t(1024), ShortVolume - 1}) {
            reset(ShortVolume);
            fake.flash[offset] = 0;
            CHECK(!mount() && fake.plainMounts == 1 && !fake.formatMounts);
            reset(ShortVolume);
            fake.failRead = offset;
            CHECK(!mount() && fake.plainMounts == 1 && !fake.formatMounts);
        }
        reset(ShortVolume);
        CHECK(mount() && fake.plainMounts == 1 && fake.formatMounts == 1 &&
            fake.bytesRead == ShortVolume && fake.reads == 4);

        // A rebuild attempt after a failed flash read can proceed if the volume is still erased.
        reset(4096);
        fake.failRead = 4095;
        CHECK(!mount() && !fake.formatMounts);
        fake.bytesRead = 0;
        fake.failRead = SIZE_MAX;
        CHECK(mount() && fake.formatMounts == 1);
        // If the first format left programmed bytes, do not format again on the next boot.
        reset(4096);
        fake.interruptFormat = true;
        CHECK(!mount() && fake.formatMounts == 1 && !fake.initialized);
        fake.bytesRead = 0;
        fake.interruptFormat = false;
        CHECK(!mount() && fake.formatMounts == 1 && !fake.initialized);
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
