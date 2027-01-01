[English translation](../../en/development/configuration.md)

# Конфигурация прошивки

Общие настройки `config/sdkconfig.defaults` выбирают ESP32-S3, 16 МиБ Flash QIO,
8 МиБ Octal PSRAM на 80 МГц, бинарный native USB, аутентифицированный NimBLE и LittleFS.
Таблица `config/partitions.csv` использует первые 4 МиБ Flash. Два слота приложений
занимают по 1024 КиБ, заводские пакеты — 192 КиБ, пользовательское хранилище — 1728 КиБ.

При переходе со старой карты изменяются `ota_1`, `factory`, `storage`. До её записи на существующее устройство сохраните и перенесите пользовательские данные и запишите новый заводской образ. Обновления только приложения по OTA недостаточно.

Аппаратные исходники — `src/modules/`, параметры — `config/devices/flint_spark/`. Выбор устройства генерирует заголовки в `<build-dir>/generated/board/` до конфигурации компонентов. Профиля C3 нет. [Сборка](../getting-started/building.md), [плата](../hardware/spark.md).

## Проверка отсутствия драйвера Wi-Fi на Spark

Spark использует USB и BLE. В ESP-IDF 6.1 на ESP32-S3 скрытый параметр
`CONFIG_ESP_WIFI_ENABLED=y` отражает поддержку Wi-Fi в SDK. Принудительное значение
`n` нарушает сборку `esp_wifi_remote`. Наличие библиотек в списке линковки
не означает, что их код попал в прошивку.

После линковки, до создания `.bin`, [проверка Spark](../../../tools/check_spark_wifi.py)
вызывает `CMAKE_NM` для ELF приложения и библиотек драйвера. Сборка завершается
ошибкой, если в ELF есть исполняемые символы драйвера, включая запуск, сканирование,
подключение и удалённый интерфейс, или если проверка не может прочитать необходимые
символы. Адреса функций в ROM, таблицы данных и общие с BLE функции питания
радиоблока не свидетельствуют о включении драйвера Wi-Fi. Проверка относится
к коду в образе, физическую активность радио она не измеряет.

## Политика BLE

`ble_enabled` сохраняется отдельно от Companion и по умолчанию включена. На Spark снова включить Bluetooth можно в «Настройках» или через USB. `CONFIG_FLINT_BLE_START_MEMORY_REQUIREMENT` резервирует 64 KiB internal сверх общего резерва для запуска. Жизненный цикл, worker, диагностика и ошибки описаны в [ARCHITECTURE.md](../architecture/ble-lifecycle.md).

[Размещение конфигурации и миграция](repository-layout.md). Версия: `config/version.cmake`; default ID: `config/devices.json`; генерация: `<build-dir>/generated/`.

## Конфигурация устройства

Требуются Python **3.11+** (стандартный `tomllib`) и Pillow. Единственный
редактируемый файл модели — `config/devices/<model>/device.toml`.
Ниже приведена секция дисплея из [конфигурации Spark](../../../config/devices/flint_spark/device.toml).

```toml
[modules.st7789]
rotation = 1
frequency = 40000000
pins = { mosi = 7, sclk = 6, cs = 5, dc = 4, reset = 8 }
```

Неуказанный модуль отключён: его исходники и зависимости ESP-IDF не включаются
в firmware. При отсутствии display/touch остаются минимальные реализации
интерфейсов OS. Recovery без дисплея сообщает причину через logger.

В этом же файле секция `[modules.st7789.panel]` содержит размеры стекла и GRAM,
смещения, MADCTL, inversion, three-wire и последовательность инициализации.
Отдельных файлов панели и ссылок на presets нет. `rotation`, `frequency` и GPIO
задаются в `[modules.st7789]`. Поддерживаются повороты 1 и 3, стекло 240×280,
GRAM 240×320 и canvas 280×240; другие геометрии отклоняются. Одинаковый размер
панелей не означает совпадение их электрических параметров и init-команд.

Секция CST816 в том же файле задаёт распиновку Spark и преобразование координат.

```toml
[modules.cst816]
pins = { sda = 11, scl = 10, reset = 13, interrupt = 14 }
raw_size = [240, 280]
swap_xy = true
mirror_x = false
mirror_y = true
address = 0x15
frequency = 400000
```

После swap размеры raw должны совпасть с canvas. Зеркалирование и реальные GPIO
нужно сверять с полученной платой. Селектор проверяет типы, неизвестные поля,
доступность GPIO в ESP32-S3, повторное назначение GPIO, размеры, ориентацию,
область GRAM и длины команд. Селектор запрещает назначать модулям GPIO19 (D−) и
GPIO20 (D+), которые Companion использует для [USB Serial/JTAG на ESP32-S3](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/api-guides/usb-serial-jtag-console.html#hardware-requirements).
На самой плате нужно проверить схему подключения, питание и выводы, занятые Flash и PSRAM.

Canvas берётся из поддержанной геометрии панели. Без дисплея сохраняется
viewport OS 280×240; произвольные размеры canvas пока не настраиваются.

Новая модель обнаруживается по `config/devices/<model>/device.toml` автоматически.
Имя каталога `flint_spark` задаёт ID модели FlinT Spark. В `config/devices.json`
хранится только ID по умолчанию. Если сохранился прежний `sdkconfig`, используйте
новый каталог сборки и отдельный `sdkconfig`. Смена одного ID не обновит настройки памяти.

```sh
python3 tools/select_device.py --list
python3 tools/select_device.py --device flint_spark --build-dir build/spark --sdkconfig build/spark/sdkconfig --build
```

`src/modules/<id>/module.json` описывает реализацию драйвера: роль, исходники и
зависимости. При добавлении платы его менять не требуется. Новый тип оборудования
требует настоящего драйвера, manifest и валидатора конфигурации в селекторе.
Нельзя включить несуществующий драйвер одной секцией TOML.

`device_config.h`, `device_display.h`, `device_touch.h` и `device.cmake`
генерируются в `<build>/generated/board/`. Модельные `device_config.h`,
`device.cmake`, `display.h` и `modules.json` больше не используются и удалены.
CMake отслеживает TOML и manifests; при переключении селектор удаляет устаревшие
заголовки отключённых устройств. Ошибочный конфиг не заменяет готовые generated
файлы. Новая конфигурация не изменяет протокол, разделы Flash или закреплённый SDK.

## Дополнительная периферия

Поддержаны `qmi8658`, `pcf85063`, `battery_adc`, `pwm_buzzer`, `pwm_backlight`,
`power_button`, а также внешние `bmp280`, `bme280`, `veml7700`. Конкретные секции,
GPIO, native API, единицы и ограничения описаны в [руководстве Spark](../hardware/spark.md)
и непосредственно в заголовках модулей. I2C-датчики используют общую SDA/SCL;
конфликты адресов запрещены. BMP280 и BME280 могут работать вместе на разных адресах.
