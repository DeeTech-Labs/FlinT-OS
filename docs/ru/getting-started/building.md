# Сборка и прошивка ESP32-S3

[Индекс](../README.md) · [English](../../en/getting-started/building.md) · [Использование/recovery](device-use.md)

## Условия

Нужны Git, ESP-IDF 6.1.0 (upstream release tag `v6.1`), Python 3.11+ и Pillow в
управляемом Python окружении IDF. Установите ESP-IDF его штатным installer/install
script для своей ОС, затем активируйте `export.ps1` (PowerShell) или `export.sh`
(Linux/macOS). `idf.py --version` должен показать ESP-IDF v6.1, target — esp32s3.
Это инструкция для текущего исходного дерева; сборка других IDF/ОС требует проверки.

Команды выполняются из корня OS. Сначала проверьте `git status` и `git submodule status`.
Подмодуль `platform/` закрепляет версию SDK с контрактом `0x20261115`/FLM3.
Если остался прежний `sdkconfig`, используйте новый каталог сборки и отдельный файл настроек. Один `--build-dir` не изолирует конфигурацию памяти.

```sh
git submodule update --init --recursive
python -m pip install Pillow
python tools/select_device.py --list
python tools/select_device.py --device flint_spark --build-dir build/spark --sdkconfig build/spark/sdkconfig --build
```

`--list` ничего не пишет. Build выбирает единственный `device.toml`, генерирует board/SDK
assets в build tree и вызывает IDF. Локальный sdkconfig отделён от других сборок.
Альтернатива в активированном IDF:

```sh
idf.py -B build/spark -DSDKCONFIG=build/spark/sdkconfig -DIDF_TARGET=esp32s3 -DFLINT_DEVICE=flint_spark build size
```

Успех — `Project build complete`, `build/spark/flint_os.bin`, `factory.bin` и
проверка размера app slot. CMake не должен использовать случайный sibling SDK: при старом
cache сбросьте override явно `-DFLINT_PLATFORM_DIR=<OS checkout>/platform`. Не применяйте
`set-target` к рабочему build без необходимости: это смена конфигурации, не шаг каждой сборки.

Если remote ещё не содержит локально согласованный SDK SHA, `submodule update` не сможет
его скачать. Получите owning SDK checkout/bundle той же ревизии от сопровождающего;
не заменяйте pin на latest ради configure. Для предоставленного локального checkout:
`git -c submodule.platform.url=<путь-к-SDK> submodule update --init platform`.
Это не утверждение, что локальные коммиты опубликованы в origin.

## Прошивка — отдельное действие

Сверьте [ревизию и GPIO Spark](../hardware/spark.md) с платой.
Проверьте 16 МиБ Flash QIO и 8 МиБ Octal PSRAM на 80 МГц. Сохраните важные данные.
Если разметка отличается, до записи [выполните миграцию](../development/configuration.md).
Следующая команда **записывает прошивку, таблицу разделов и заводской образ**.

```sh
python tools/select_device.py --device flint_spark --build-dir build/spark --sdkconfig build/spark/sdkconfig --build --flash --port COM7
```

Замените COM7 своим портом (`/dev/ttyACM0` на Linux). Не выполняйте команду без своей платы
и согласованного плана обновления. Flare не имеет firmware updater. Application-only OTA
не обновляет factory/partitions; firmware и factory.bin должны использовать один SDK contract.
Карта занимает первые 4 МиБ Flash. Она включает два слота приложений по 1 МиБ,
192 КиБ для `factory`, 1728 КиБ для `storage` и служебные разделы.

## Эксплуатационные границы

Factory монтируется только для чтения. Пользовательский storage проверяется только при неудачном
монтировании: автоформатирование допускается, если весь раздел читается и полностью стёрт.
Нечитаемый или повреждённый непустой том ведёт в recovery без форматирования.
Native USB занят бинарным Companion, не serial logging;
закройте monitor перед Flare. Recovery/BOOT/reset следуют проверенной электрической схеме.
Внешние BMP280, BME280 и VEML7700 отключены.

Основной stack 32 KiB internal, Lua C-call nesting limit40; PSRAM не заменяет task stack.
Проверка сборки не измеряет heap, stack watermark, ток или touch/USB/BLE latency.
SDK Core исполняет UI/service VM, OS worker только аппаратные операции; исходники и
лимиты общей Lua берутся из pin. [Аппаратная приёмка](../hardware/sensor-service.md).

Host проверки — [testing](../development/testing.md). Явный hardware smoke, если плата
уже подготовлена: `python tools/test_lua_device.py --port COM7 --report temp/spark-lua.json`.
Заранее создайте temp/. Он изменяет test.lua-* пакеты/активное приложение, не прошивает и
не стирает Flash; это всё равно отдельный hardware run, не часть обычного CTest.

После ошибки скрипта тест проверяет возврат к сохранённому циферблату и его компоненту. Для циферблата на Lua проверяется работа виртуальной машины в пределах 32 КиБ. Для декларативного циферблата проверяется освобождение памяти Lua. При завершении тест возвращает исходное приложение и сверяет выбор циферблата.
