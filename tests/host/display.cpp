#include "display/display.h"
#include "board/device_config.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "hardware/peripherals.h"
#include "modules/st7789/st7789.h"
#include <array>
#include <climits>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition))                                                                          \
            throw std::runtime_error(#condition);                                                  \
    } while (false)

namespace {
struct Transfer {
    bool data;
    std::vector<uint8_t> bytes;
    bool operator==(const Transfer &) const = default;
};
struct Fake {
    bool bus{}, dc{}, failAllocation{}, noPsram{}, failBus{}, failDevice{};
    bool failBacklight{};
    int backlightCalls{}, backlightAtTransfer{};
    int failTransfer{}, attempts{}, allocations{}, frees{}, busFrees{}, deviceRemovals{};
    int command{}, x0{}, x1{}, y0{}, y1{}, x{}, y{};
    size_t pixelBytes{}, pixelWrites{};
    spi_bus_config_t busConfig{};
    spi_device_interface_config_t deviceConfig{};
    std::vector<Transfer> transfers;
    std::vector<unsigned> delays, resetLevels;
    std::array<uint16_t, 280 * 240> gram{};
};
Fake &fake() {
    // Outlive firmware singletons whose destructors release the simulated bus.
    static auto *state = new Fake;
    return *state;
}
void clearTransfers() {
    auto &s = fake();
    s.transfers.clear();
    s.attempts = 0;
    s.pixelBytes = 0;
    s.pixelWrites = 0;
}
const Transfer &commandData(uint8_t command) {
    const auto &transfers = fake().transfers;
    for (size_t i = 0; i + 1 < transfers.size(); ++i)
        if (!transfers[i].data && transfers[i].bytes == std::vector<uint8_t>{command})
            return transfers[i + 1];
    throw std::runtime_error("command not found");
}
bool hasCommand(uint8_t command) {
    for (const auto &transfer : fake().transfers)
        if (!transfer.data && transfer.bytes == std::vector<uint8_t>{command})
            return true;
    return false;
}
void driverTests() {
    auto &s = fake();
    const std::vector<Transfer> init{{false, {0x01}}, {false, {0x11}}, {false, {0x13}},
        {false, {0x21}}, {false, {0x3a}}, {true, {0x55}}, {false, {0x36}}, {true, {0x70}}};
    {
        flint::modules::St7789 panel;
        CHECK(panel.setWindow(0, 0, 1, 1) == ESP_ERR_INVALID_STATE);
        CHECK(panel.begin() == ESP_OK);
        CHECK(s.busConfig.mosi_io_num == 7 && s.busConfig.sclk_io_num == 6);
        CHECK(s.busConfig.miso_io_num == -1 && s.busConfig.max_transfer_sz == 3360);
        CHECK(s.deviceConfig.spics_io_num == 5 && s.deviceConfig.clock_speed_hz == 40000000);
        CHECK(s.deviceConfig.flags == SPI_DEVICE_HALFDUPLEX);
        CHECK(s.resetLevels == (std::vector<unsigned>{0, 1}));
        CHECK(s.delays == (std::vector<unsigned>{8, 64, 150, 255, 10}));
        CHECK(s.transfers == init);
        const auto attempts = s.attempts;
        CHECK(panel.begin() == ESP_OK && s.attempts == attempts);
        clearTransfers();
        CHECK(panel.setWindow(0, 0, 280, 240) == ESP_OK);
        CHECK(commandData(0x2a).bytes == (std::vector<uint8_t>{0, 20, 1, 43}));
        CHECK(commandData(0x2b).bytes == (std::vector<uint8_t>{0, 0, 0, 239}));
        CHECK(panel.displayOn() == ESP_ERR_INVALID_STATE);
        CHECK(panel.setWindow(279, 239, 1, 1) == ESP_OK);
        alignas(4) const uint16_t pixel[]{FlintRender::swap(0xf800)};
        CHECK(panel.writePixels(pixel) == ESP_OK);
        CHECK(s.gram.back() == 0xf800);
        CHECK(panel.writePixels(pixel) == ESP_ERR_INVALID_STATE);
        CHECK(panel.displayOn() == ESP_OK);
        CHECK(panel.setWindow(-1, 0, 1, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(0, 0, 0, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(INT_MAX, 0, 1, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(1, 1, INT_MAX, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(279, 239, 2, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(279, 239, 1, 2) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(0, 0, 280, 240) == ESP_OK);
        alignas(4) const uint16_t oversized[flint::modules::St7789::MaxTransferPixels + 1]{};
        CHECK(panel.writePixels(oversized) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(0, 0, 1, 1) == ESP_OK);
        CHECK(panel.writePixels({}) == ESP_ERR_INVALID_ARG);
        alignas(4) const uint16_t tooMany[2]{};
        CHECK(panel.writePixels(tooMany) == ESP_ERR_INVALID_ARG);
        s.failTransfer = s.attempts + 1;
        CHECK(panel.writePixels(pixel) == ESP_FAIL);
        CHECK(panel.writePixels(pixel) == ESP_ERR_INVALID_STATE);
        s.failTransfer = 0;
    }
    CHECK(!s.bus && s.busFrees == 1 && s.deviceRemovals == 1);
    for (int attempt = 1; attempt <= int(init.size()); ++attempt) {
        clearTransfers();
        s.failTransfer = attempt;
        flint::modules::St7789 panel;
        CHECK(panel.begin() == ESP_FAIL);
        CHECK(!panel.ready() && !s.bus);
        s.failTransfer = 0;
        CHECK(panel.begin() == ESP_OK);
    }
    CHECK(!s.bus);
    s.failBus = true;
    const int frees = s.busFrees;
    {
        flint::modules::St7789 panel;
        CHECK(panel.begin() == ESP_FAIL);
    }
    CHECK(s.busFrees == frees);
    s.failBus = false;
    s.failDevice = true;
    {
        flint::modules::St7789 panel;
        CHECK(panel.begin() == ESP_FAIL);
    }
    CHECK(s.busFrees == frees + 1 && !s.bus);
    s.failDevice = false;
}
void displayTests() {
    auto &s = fake();
    CHECK(FLINT_HAS_BACKLIGHT && FLINT_BACKLIGHT_OUTPUT == 15);
    s.failBus = true;
    displayBegin();
    CHECK(s.backlightCalls == 0);
    s.failBus = false;
    clearTransfers();
    displayBegin();
    CHECK(s.pixelBytes == 280 * 240 * 2);
    CHECK(s.pixelWrites == 40);
    CHECK(s.transfers.back().bytes == std::vector<uint8_t>{0x29});
    CHECK(s.backlightCalls == 1 && s.backlightAtTransfer == s.attempts);
    CHECK(std::all_of(s.gram.begin(), s.gram.end(), [](auto c) { return c == 0x1082; }));
    flint::Core core("", "", {});
    FlintRender::Scene scene;
    FlintRender::rect(scene, 0, 0, 280, 240, 0x0842);
    FlintRender::rect(scene, 17, 35, 11, 9, 0xf800);
    FlintRender::text(scene, 12, 90, "FlinT", 0xffff);
    std::array<uint16_t, 280 * 240> expected{};
    FlintRender::Canvas canvas(expected.data(), 280, 240);
    core.paint(scene, canvas);
    // A failed brightness request is reported but does not disable rendering.
    flint::Values diagnostics;
    displayDiagnostics(diagnostics);
    const auto errors = std::stoul(diagnostics.at("display_errors"));
    s.failBacklight = true;
    displayBegin();
    s.failBacklight = false;
    displayDiagnostics(diagnostics);
    CHECK(std::stoul(diagnostics.at("display_errors")) == errors + 1);
    clearTransfers();
    const auto allocations = s.allocations;
    displayScene(core, scene);
    CHECK(s.gram == expected);
    CHECK(s.allocations == allocations);
    CHECK(s.pixelBytes == 280 * 240 * 2);
    CHECK(s.transfers.size() == 5 + 40); // Six-row synchronous stripes.
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.transfers.empty());
    scene.ops[1].x = 19;
    const auto old = s.gram;
    FlintRender::Canvas changed(expected.data(), 280, 240);
    core.paint(scene, changed);
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.gram == expected && s.gram != old);
    CHECK(s.pixelBytes == 13 * 9 * 2); // union of old and new odd-width rectangles
    CHECK(s.pixelWrites == 1 && s.transfers.size() == 6);
    CHECK(commandData(0x2a).bytes == (std::vector<uint8_t>{0, 37, 0, 49}));
    clearTransfers();
    displayRecovery("Test error");
    CHECK(s.allocations == allocations);
    CHECK(s.pixelBytes == 280 * 240 * 2);
    CHECK(s.pixelWrites == 40);
    expected.fill(0x1082);
    FlintRender::Canvas recovery(expected.data(), 280, 240);
    const int ascent = FlintRender::be32(FlintRender::fontData(FlintRender::Body) + 16);
    for (const auto &[text, top] : {std::pair{"Recovery", 24}, std::pair{"Test error", 74},
             std::pair{"Connect USB", 180}, std::pair{"Open Flare to recover", 207}})
        recovery.label(20, top + ascent, reinterpret_cast<const uint8_t *>(text),
            std::char_traits<char>::length(text), top == 24 || top == 180 ? 0x8f3d : 0xf7bf,
            FlintRender::Body, false);
    CHECK(s.gram == expected);
    const std::string longReason(2000, 'W');
    displayRecovery(longReason.c_str());
    CHECK(std::equal(s.gram.begin() + 174 * 280, s.gram.end(), expected.begin() + 174 * 280));
    displayRecovery("Test error");
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.pixelBytes == 280 * 240 * 2); // recovery forces full repaint
    CHECK(s.gram != expected);
    clearTransfers();
    scene.ops[1].color = 0x07e0;
    s.failTransfer = 6; // first pixel transfer, after CASET/RASET/RAMWR
    displayScene(core, scene);
    CHECK(s.pixelBytes == 280 * 240 * 2); // independent recovery after failed transfer
    s.failTransfer = 0;
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.pixelBytes == 280 * 240 * 2); // failed frame was never cached
    clearTransfers();
    auto invalid = scene;
    invalid.width = 320;
    displayScene(core, invalid);
    CHECK(s.pixelBytes == 280 * 240 * 2);
    s.noPsram = true;
    displayBegin();
    CHECK(s.allocations == allocations + 2); // preferred PSRAM, then internal fallback
    s.failAllocation = true;
    displayBegin();
    const auto recoveryPixels = s.gram;
    CHECK(std::any_of(s.gram.begin(), s.gram.end(), [](auto c) { return c != 0x1082; }));
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.transfers.empty() && s.gram == recoveryPixels);
    s.failAllocation = false;
    s.noPsram = false;
    clearTransfers();
    displayBegin();
    const int enableTransfer = s.attempts; // The panel is initialized; DISPON follows the fill.
    CHECK(hasCommand(0x29));
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.pixelBytes == 280 * 240 * 2);
    const int deferredEnable = s.attempts + 1; // Full scene followed by DISPON.

    // A transient window, row or DISPON failure must not disable rendering for this boot.
    core.paint(scene, canvas);
    for (const int failure : {1, 6, enableTransfer}) {
        clearTransfers();
        s.failTransfer = failure;
        displayBegin();
        CHECK(!hasCommand(0x29));
        if (failure == enableTransfer) {
            // A second failed DISPON must not cache the still invisible scene.
            clearTransfers();
            s.failTransfer = deferredEnable;
            displayScene(core, scene);
            CHECK(s.attempts == deferredEnable && !hasCommand(0x29));
        }
        s.failTransfer = 0;
        clearTransfers();
        displayScene(core, scene);
        CHECK(s.pixelBytes == 280 * 240 * 2 && s.gram == expected);
        CHECK(!s.transfers.back().data && s.transfers.back().bytes == std::vector<uint8_t>{0x29});
        clearTransfers();
        displayScene(core, scene);
        CHECK(s.transfers.empty());
    }

    // Recovery can be the first complete frame, even without a framebuffer.
    clearTransfers();
    s.failAllocation = true;
    s.failTransfer = 6;
    displayBegin();
    CHECK(s.gram == recoveryPixels && hasCommand(0x29));
    s.failAllocation = false;
    s.failTransfer = 0;
    displayBegin();

    // Exercise both union members repeatedly with a full scene payload. The
    // cached scene must survive unchanged frames and be rebuilt after DMA/recovery.
    FlintRender::Scene dense;
    FlintRender::rect(dense, 0, 0, 280, 240, 0x0842);
    for (int i = 1; i < FlintRender::MaxOps - 1; ++i)
        FlintRender::rect(dense, 8 * i, 8 + i, 7, 5, 0x07e0);
    std::array<uint8_t, FlintRender::MaxData> text;
    text.fill('A');
    FlintRender::Op label;
    label.kind = FlintRender::Text;
    label.y = 120;
    label.color = 0xffff;
    CHECK(dense.add(label, text.data(), text.size()));
    CHECK(dense.count == FlintRender::MaxOps && dense.used == FlintRender::MaxData);
    const int denseAllocations = s.allocations;
    for (int i = 0; i < 20; ++i) {
        dense.data[i] = uint8_t('B' + i);
        dense.ops[1].x = int16_t(8 + i);
        core.paint(dense, canvas);
        clearTransfers();
        displayScene(core, dense);
        CHECK(s.gram == expected);
        clearTransfers();
        displayScene(core, dense);
        CHECK(s.transfers.empty());
        if (i % 4 == 0) {
            displayRecovery("Test error");
            clearTransfers();
            displayScene(core, dense);
            CHECK(s.pixelBytes == 280 * 240 * 2 && s.gram == expected);
        }
        CHECK(s.allocations == denseAllocations);
    }

    // Compare narrow updates with the full renderer, including a partial last stripe.
    struct Update {
        int width;
        size_t writes;
    };
    constexpr Update updates[]{{1, 1}, {13, 2}, {140, 20}, {279, 40}};
    for (const auto [width, writes] : updates) {
        FlintRender::Scene strip;
        FlintRender::rect(strip, 0, 0, 280, 240, 0x0842);
        FlintRender::rect(strip, 1, 0, width, 240, 0x07e0);
        FlintRender::text(strip, 1, 90, "FlinT", 0xffff);
        displayScene(core, strip);
        strip.ops[1].color = 0xf800;
        core.paint(strip, canvas);
        clearTransfers();
        displayScene(core, strip);
        CHECK(s.pixelBytes == size_t(width * 240 * 2) && s.gram == expected);
        CHECK(s.pixelWrites == writes);
        for (size_t i = 5; i + 1 < s.transfers.size(); ++i)
            CHECK(s.transfers[i].bytes.size() % 4 == 0);
        CHECK(s.allocations == denseAllocations);
    }
}
} // namespace

esp_err_t spi_bus_initialize(int host, const spi_bus_config_t *config, int dma) {
    auto &s = fake();
    CHECK(host == SPI2_HOST && dma == SPI_DMA_CH_AUTO && !s.bus);
    if (s.failBus)
        return ESP_FAIL;
    s.bus = true;
    s.busConfig = *config;
    return ESP_OK;
}
esp_err_t spi_bus_add_device(
    int, const spi_device_interface_config_t *config, spi_device_handle_t *device) {
    if (fake().failDevice)
        return ESP_FAIL;
    fake().deviceConfig = *config;
    *device = new spi_device_t;
    return ESP_OK;
}
esp_err_t spi_bus_remove_device(spi_device_handle_t device) {
    ++fake().deviceRemovals;
    delete device;
    return ESP_OK;
}
esp_err_t spi_bus_free(int) {
    fake().bus = false;
    ++fake().busFrees;
    return ESP_OK;
}
esp_err_t spi_device_transmit(spi_device_handle_t, spi_transaction_t *transaction) {
    auto &s = fake();
    if (++s.attempts == s.failTransfer)
        return ESP_FAIL;
    const auto *bytes = (transaction->flags & SPI_TRANS_USE_TXDATA)
        ? transaction->tx_data
        : static_cast<const uint8_t *>(transaction->tx_buffer);
    const auto size = transaction->length / 8;
    CHECK(size && size <= size_t(s.busConfig.max_transfer_sz) && transaction->length % 8 == 0);
    s.transfers.push_back({s.dc, {bytes, bytes + size}});
    if (!s.dc) {
        CHECK(size == 1);
        s.command = bytes[0];
        if (s.command == 0x2c) {
            s.x = s.x0;
            s.y = s.y0;
        }
    } else if (s.command == 0x2a || s.command == 0x2b) {
        CHECK(size == 4);
        const int first = (bytes[0] << 8) | bytes[1], last = (bytes[2] << 8) | bytes[3];
        if (s.command == 0x2a) {
            s.x0 = first;
            s.x1 = last;
        } else {
            s.y0 = first;
            s.y1 = last;
        }
    } else if (s.command == 0x2c) {
        CHECK(size % 2 == 0);
        ++s.pixelWrites;
        s.pixelBytes += size;
        for (size_t i = 0; i < size; i += 2) {
            CHECK(s.x >= 20 && s.x < 300 && s.y >= 0 && s.y < 240 && s.y <= s.y1);
            s.gram[s.y * 280 + s.x - 20] = uint16_t((bytes[i] << 8) | bytes[i + 1]);
            if (++s.x > s.x1) {
                s.x = s.x0;
                ++s.y;
            }
        }
    }
    return ESP_OK;
}
esp_err_t gpio_config(const gpio_config_t *config) {
    CHECK(config->pin_bit_mask == ((1ULL << 4) | (1ULL << 8)));
    CHECK(config->mode == GPIO_MODE_OUTPUT);
    return ESP_OK;
}
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t value) {
    if (pin == 4)
        fake().dc = value != 0;
    else {
        CHECK(pin == 8);
        fake().resetLevels.push_back(value);
    }
    return ESP_OK;
}
esp_err_t deviceBacklight(unsigned percent) {
    auto &s = fake();
    CHECK(percent == 100);
    ++s.backlightCalls;
    s.backlightAtTransfer = s.attempts;
    if (s.failBacklight)
        return ESP_FAIL;
    return ESP_OK;
}
void vTaskDelay(TickType_t ticks) {
    fake().delays.push_back(ticks);
}
void *heap_caps_malloc(size_t size, uint32_t caps) {
    auto &s = fake();
    ++s.allocations;
    CHECK(size == 280 * 240 * 2);
    if (s.failAllocation || (s.noPsram && (caps & MALLOC_CAP_SPIRAM)))
        return nullptr;
    return std::malloc(size);
}
void heap_caps_free(void *buffer) {
    ++fake().frees;
    std::free(buffer);
}

int main() {
    try {
        driverTests();
        displayTests();
        std::cout
            << "ST7789 initialization, RGB565, dirty regions, recovery and failures: passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
