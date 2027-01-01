[English translation](../../en/hardware/spark.md)

# FlinT Spark на ESP32-S3

Единственный профиль [`flint_spark`](../../../config/devices/flint_spark/device.toml)
рассчитан на Waveshare ESP32-S3-Touch-LCD-1.69 с маркировкой модели. Он включает все
перечисленные ниже модули.

## Сборка

Активируйте окружение ESP-IDF и выполните команды из корня FlinT-OS.
Если остался прежний `sdkconfig`, используйте новый каталог сборки и отдельный
файл настроек. Для `tools/select_device.py` укажите
`--build-dir build/spark --sdkconfig build/spark/sdkconfig`.

```sh
cmake -S . -B build/spark -G Ninja -DIDF_TARGET=esp32s3 -DSDKCONFIG=build/spark/sdkconfig
cmake --build build/spark
```

[Общие настройки](../../../config/sdkconfig.defaults) рассчитаны на 16 МиБ Flash в режиме
QIO и 8 МиБ Octal PSRAM на частоте 80 МГц. Штатная [таблица разделов](../../../config/partitions.csv)
использует первые 4 МиБ Flash. Если разметка устройства отличается, до прошивки сохраните
резервную копию и перенесите данные. [Сборка и прошивка](../getting-started/building.md).

## Распиновка

Состав и основная распиновка взяты из [руководства Waveshare](https://docs.waveshare.com/ESP32-S3-Touch-LCD-1.69)
и [официальных примеров](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.69).

Для проектирования корпуса доступны
[STEP-модель модуля](../../../config/devices/flint_spark/mechanical/ESP32-S3-Touch-LCD-1_69.stp)
и [габаритный чертёж (PDF)](../../../config/devices/flint_spark/mechanical/ESP32-S3-Touch-LCD-1_69_size.pdf).
У производителя доступны исходные [архив с моделью](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-1.69/ESP32-S3-Touch-LCD-1_69.zip)
и [чертёж](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-1.69/esp32-s3-touch-lcd-1_69_size.pdf).

| Узел | Реализация OS | Подключение |
|---|---|---|
| ST7789V2, 240×280 | `flint::modules::St7789` | MOSI7, SCLK6, CS5, DC4, RST8 |
| CST816T | `flint::modules::Cst816` | I2C 0x15, RST13, INT14 |
| QMI8658C | `flint::modules::Qmi8658` | I2C 0x6b, INT38 |
| PCF85063A | `flint::modules::Pcf85063` | I2C 0x51, INT39 |
| Измерение аккумулятора | `flint::modules::BatteryAdc` | ADC1/GPIO1, делитель 200k/100k, ×3 |
| Подсветка | `flint::modules::PwmBacklight` | GPIO15, LEDC timer1/channel1 |
| Зуммер | `flint::modules::PwmBuzzer` | GPIO42, LEDC timer0/channel0 |
| Питание и кнопки | `flint::modules::PowerButton` | SYS_EN41, PWR40, BOOT0 |

Штатная частота процессора составляет 240 МГц. Дисплей работает по четырёхпроводному SPI на 40 МГц в режиме RGB565 с инверсией, `MADCTL=0x70`
и поворотом 1. Начало окна 280×240 в GRAM смещено на 20 столбцов. Координаты касания
преобразуются в `(raw_y, 239 - raw_x)`. Для встроенного USB Serial/JTAG зарезервированы
GPIO19 (D−) и GPIO20 (D+).

По габаритному чертежу активная область дисплея (`A.A`) в альбомной ориентации
составляет 32,63 × 27,97 мм. Скругления четырёх углов (`4×R5`) соответствуют
радиусу около 43 пикселей при 280×240. Указанный на том же чертеже радиус R7
относится к внешнему контуру. [Драйвер дисплея](../architecture/display.md)
работает с прямоугольным кадром. Размещайте текст и значки внутри видимого контура.

Touch/IMU/RTC разделяют SDA11/SCL10 и один bus ESP-IDF. Каждый драйвер владеет
только своим I2C device. Общий bus живёт до перезапуска firmware. Внешние
pull-ups обязательны; на схеме платы они предусмотрены. Нельзя назначать эту
же пару GPIO другим функциям или два устройства на один I2C-адрес.

## Ревизии и автономные цепи

На схемах [V2.1](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-1.69/ESP32-S3-Touch-LCD-1.69_V2.1.pdf)
и [V2.2](https://files.waveshare.net/wiki/ESP32-S3-Touch-LCD-1.69/ESP32-S3-Touch-LCD-1.69_V2.pdf)
зуммер, RTC_INT, SYS_EN и SYS_OUT подключены к GPIO42, 39, 41 и 40 соответственно.
Для старой платы без маркировки модели [Waveshare](https://docs.waveshare.com/ESP32-S3-Touch-LCD-1.69/FAQ)
указывает GPIO33, 41, 35 и 36 в том же порядке. Перед включением этих цепей сверьте
маркировку и схему платы. Автоопределения ревизии нет. На схемах различается
номинал R25 в цепи зарядки аккумулятора — 82 кОм у V2.1 и 820 кОм у V2.2.

ETA6098 управляет зарядкой аккумулятора автономно, ME6217 формирует 3,3 В.
Кнопка RST подключена к CHIP_PU.

При питании только от USB оставьте `CONFIG_FLINT_BATTERY_CONNECTED` выключенным
(по умолчанию). Для платы с физически подключённым аккумулятором включите
в меню **FlinT applications** параметр **Battery connected to the board's voltage divider**
и пересоберите прошивку. Автоопределения аккумулятора нет. Прошивка измеряет
напряжение и использует его для [управления фоновыми службами](sensor-service.md).
Процент заряда и статус зарядки недоступны.

## Использование модулей

Каждый заголовок `src/modules/<id>/<id>.h` содержит назначение, единицы, порядок
вызовов, ограничения и пример. Пространство имён: `flint::modules`; общие I2C/PWM
и Bosch-компенсация — `flint::hardware`. Новый module включается только секцией
в одном device.toml. Исходники и IDF dependencies невыбранных драйверов не собираются.

Интеграции, единицы и ограничения описаны в [сервисе аппаратных данных](sensor-service.md). Старые глобальные deviceMotion/Environment/Light polling APIs заменены Core Broker и bounded hardware worker.

## Внешние BMP280, BME280 и VEML7700

На плате Spark этих датчиков нет. В `device.toml` есть закомментированные
секции; включать их следует только после подключения и проверки питания/pull-ups.
BMP280/BME280 используют 0x76/0x77, VEML7700 — 0x10. При совместном подключении
BMP280 и BME280 им нужны разные адреса.

Общие калибровка и компенсация BMP280/BME280 реализованы по
[даташиту Bosch BMP280](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bmp280-ds001.pdf)
и [даташиту BME280](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme280-ds002.pdf).
Worker выполняет forced-конверсии по demand Broker; интервалы, shutdown и диагностика описаны в [сервисе аппаратных данных](sensor-service.md). Нет постоянного polling, altitude или sea-level correction.

## Проверка на плате

Проверьте ревизию и GPIO, Flash/PSRAM, подсветку, цвета и ориентацию дисплея, касания
во всех четырёх углах, точность RTC и знаки осей IMU. Отдельно проверьте АЦП батареи,
зуммер, кнопки, отключение питания и поведение при отказах I2C/ADC. Измерьте потребление
в простое. Сборка и хост-тесты не подтверждают работу аппаратных узлов.
