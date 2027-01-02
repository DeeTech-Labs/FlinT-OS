cmake_minimum_required(VERSION 3.21)
project(FlintOSHostTests LANGUAGES C CXX)
enable_testing()
set(FLINT_PLATFORM_TESTS OFF CACHE BOOL "" FORCE)
set(FLINT_SDK_TOOLS OFF CACHE BOOL "" FORCE)
set(FLINT_PLATFORM_DIR "${CMAKE_CURRENT_LIST_DIR}/../../platform" CACHE PATH "IgniteSDK checkout (defaults to the pinned submodule)")
add_subdirectory("${FLINT_PLATFORM_DIR}" platform)
file(GLOB_RECURSE _flint_host_device_settings CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/../../config/devices/flint_spark/device.toml"
    "${CMAKE_CURRENT_LIST_DIR}/../../src/modules/*/module.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/../../tools/select_device.py" ${_flint_host_device_settings})
find_package(Python3 3.11 COMPONENTS Interpreter REQUIRED)
execute_process(COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_LIST_DIR}/../../tools/select_device.py"
    --device flint_spark --build-dir "${CMAKE_CURRENT_BINARY_DIR}" --quiet COMMAND_ERROR_IS_FATAL ANY)
add_executable(display_tests display.cpp
    ../../src/modules/st7789/st7789.cpp
    ../../src/modules/st7789/display.cpp
    ../../src/input/touch_state.cpp)
target_include_directories(display_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated" idf ../../src ../../config)
target_link_libraries(display_tests PRIVATE Flint::Platform)
if(MSVC)
    target_compile_options(display_tests PRIVATE /W4)
else()
    target_compile_options(display_tests PRIVATE -Wall -Wextra -Werror)
endif()
add_test(NAME st7789_display COMMAND display_tests)
add_test(NAME display_settings COMMAND display_tests
    "${CMAKE_CURRENT_SOURCE_DIR}/../../temp" "${CMAKE_CURRENT_BINARY_DIR}/platform/generated/factory")
add_executable(usb_tests usb.cpp ../../src/usb/usb_link.cpp)
target_compile_definitions(usb_tests PRIVATE FLINT_USB_TEST_CLOCK)
target_include_directories(usb_tests PRIVATE idf ../../src)
target_link_libraries(usb_tests PRIVATE Flint::Platform)
add_test(NAME usb_transport COMMAND usb_tests)

add_executable(ble_address_tests ble_address.cpp)
target_include_directories(ble_address_tests PRIVATE ../../src)
target_compile_features(ble_address_tests PRIVATE cxx_std_20)
add_test(NAME ble_peer_address COMMAND ble_address_tests)

# Also compile and link the actual adapter with NimBLE disabled.
add_executable(ble_state_tests ble_state.cpp ../../src/ble/ble_link.cpp)
target_include_directories(ble_state_tests PRIVATE peripherals_idf ../../src)
target_link_libraries(ble_state_tests PRIVATE Flint::Platform)
add_test(NAME ble_link_state COMMAND ble_state_tests)

add_executable(touch_tests touch.cpp ../../src/input/touch_state.cpp)
target_include_directories(touch_tests PRIVATE ../../src)
target_link_libraries(touch_tests PRIVATE Flint::Platform)
add_test(NAME touch_input COMMAND touch_tests)

add_executable(cst816_tests cst816.cpp ../../src/modules/cst816/cst816.cpp
    ../../src/modules/cst816/touch.cpp ../../src/input/touch_state.cpp)
target_include_directories(cst816_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated"
    cst816_idf peripherals_idf idf ../../src)
target_link_libraries(cst816_tests PRIVATE Flint::Platform)
add_test(NAME cst816_driver COMMAND cst816_tests
    "${CMAKE_CURRENT_SOURCE_DIR}/../../temp" "${CMAKE_CURRENT_BINARY_DIR}/platform/generated/factory")

# Compile absent-device adapters without any peripheral driver headers/dependencies.
add_library(disabled_device_adapters OBJECT ../../src/display/disabled.cpp ../../src/input/disabled.cpp)
target_include_directories(disabled_device_adapters PRIVATE idf ../../src)
target_link_libraries(disabled_device_adapters PRIVATE Flint::Platform)

add_executable(peripherals_tests peripherals.cpp ../../src/hardware/i2c.cpp
    ../../src/hardware/peripherals.cpp
    ../../src/modules/pcf85063/pcf85063.cpp ../../src/modules/qmi8658/qmi8658.cpp)
target_include_directories(peripherals_tests PRIVATE rtc_idf peripherals_idf cst816_idf idf ../../src)
target_compile_definitions(peripherals_tests PRIVATE FLINT_HAS_I2C=1 FLINT_HAS_RTC=1
    FLINT_BATTERY_ENABLED=0 FLINT_RTC_ADDRESS=81)
target_link_libraries(peripherals_tests PRIVATE Flint::Platform)
target_compile_features(peripherals_tests PRIVATE cxx_std_20)
add_test(NAME i2c_peripherals COMMAND peripherals_tests)

add_executable(peripheral_output_tests peripheral_outputs.cpp ../../src/hardware/pwm.cpp
    ../../src/modules/battery_adc/battery_adc.cpp ../../src/modules/pwm_buzzer/pwm_buzzer.cpp
    ../../src/modules/pwm_backlight/pwm_backlight.cpp ../../src/modules/power_button/power_button.cpp)
target_include_directories(peripheral_output_tests PRIVATE peripherals_idf cst816_idf ../../src)
target_compile_features(peripheral_output_tests PRIVATE cxx_std_20)
add_test(NAME peripheral_outputs COMMAND peripheral_output_tests)

# ADC-equipped board with the default USB-only configuration. Deliberately
# omit the ADC driver so an accidental dependency on it also fails the link.
add_executable(battery_policy_tests battery_policy.cpp ../../src/hardware/peripherals.cpp)
target_include_directories(battery_policy_tests PRIVATE peripherals_idf idf cst816_idf ../../src)
target_compile_definitions(battery_policy_tests PRIVATE FLINT_HAS_BATTERY=1)
target_link_libraries(battery_policy_tests PRIVATE Flint::Platform)
add_test(NAME battery_policy COMMAND battery_policy_tests)

add_executable(environmental_tests environmental_sensors.cpp ../../src/hardware/i2c.cpp
    ../../src/hardware/bosch280.cpp ../../src/modules/veml7700/veml7700.cpp)
target_include_directories(environmental_tests PRIVATE peripherals_idf cst816_idf ../../src)
target_compile_features(environmental_tests PRIVATE cxx_std_20)
add_test(NAME environmental_sensors COMMAND environmental_tests)

add_executable(sensor_mailbox_tests sensor_mailbox.cpp ../../src/input/touch_state.cpp)
target_include_directories(sensor_mailbox_tests PRIVATE ../../src)
target_link_libraries(sensor_mailbox_tests PRIVATE Flint::Platform)
add_test(NAME sensor_mailbox COMMAND sensor_mailbox_tests)

add_executable(storage_volume_tests storage_volume.cpp ../../src/core/storage_volume.cpp)
target_include_directories(storage_volume_tests PRIVATE idf ../../src)
target_compile_features(storage_volume_tests PRIVATE cxx_std_20)
add_test(NAME storage_volume COMMAND storage_volume_tests)

add_executable(worker_wait_tests worker_wait.cpp)
target_include_directories(worker_wait_tests PRIVATE ../../src)
target_compile_features(worker_wait_tests PRIVATE cxx_std_20)
add_test(NAME worker_wait COMMAND worker_wait_tests)

# Exercise the owner-task debounce and the real power-button adapter without an I2C worker.
add_executable(wake_button_tests wake_buttons.cpp ../../src/hardware/peripherals.cpp
    ../../src/modules/power_button/power_button.cpp)
target_include_directories(wake_button_tests PRIVATE peripherals_idf idf cst816_idf ../../src)
target_compile_definitions(wake_button_tests PRIVATE FLINT_HAS_POWER_BUTTON=1
    FLINT_POWER_BUTTON_HOLD=41 FLINT_POWER_BUTTON_BUTTON=40 FLINT_POWER_BUTTON_BOOT=0
    FLINT_BUTTON_TEST_CLOCK)
target_link_libraries(wake_button_tests PRIVATE Flint::Platform)
add_test(NAME display_wake_button COMMAND wake_button_tests)
add_test(NAME display_missing_irq COMMAND wake_button_tests fail-irq)
