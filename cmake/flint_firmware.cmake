# Keep SPI validation/error returns and IRAM handlers; omit detailed check-macro
# messages to reduce IRAM code. FlinT still logs propagated errors. Scope this
# policy to SPI; assertions and other ESP-IDF components keep their diagnostics.
idf_component_get_property(_flint_spi_lib esp_driver_spi COMPONENT_LIB)
target_compile_definitions(${_flint_spi_lib} PRIVATE CONFIG_COMPILER_OPTIMIZATION_CHECKS_SILENT=1)

# Match the resolved model, including selection via environment or the default registry.
include("${CMAKE_BINARY_DIR}/generated/board/device.cmake")
if(FLINT_DEVICE_ID STREQUAL "flint_spark")
    idf_build_get_property(_flint_elf EXECUTABLE)
    idf_component_get_property(_flint_wifi_lib esp_wifi COMPONENT_LIB)
    idf_component_get_property(_flint_wifi_dir esp_wifi COMPONENT_DIR)
    set(_flint_wifi_check "${CMAKE_CURRENT_LIST_DIR}/../tools/check_spark_wifi.py")
    set_property(TARGET ${_flint_elf} APPEND PROPERTY LINK_DEPENDS "${_flint_wifi_check}")
    add_custom_command(TARGET ${_flint_elf} POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" "${_flint_wifi_check}"
            --nm "${CMAKE_NM}" --elf "$<TARGET_FILE:${_flint_elf}>"
            --component "$<TARGET_FILE:${_flint_wifi_lib}>"
            --libraries "${_flint_wifi_dir}/lib/${IDF_TARGET}"
        COMMENT "Checking the Spark ELF for Wi-Fi driver code"
        VERBATIM)
endif()
