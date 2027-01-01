[English translation](../../en/development/testing.md)

# Проверка изменений

Используйте SDK из `platform/` с контрактом `0x20261115` и профилем `flint_spark`. [Согласование SDK](sdk-integration.md).


Команды выполняются из корня в подходящем окружении C++/Python. Используйте отдельные каталоги сборки для OS host tests и закреплённого SDK.

```sh
python3 -m unittest discover -s tests/tooling -v
python3 tools/check_docs.py
cmake -S tests/host -B build/host -DCMAKE_BUILD_TYPE=Debug
cmake --build build/host --parallel 2 --config Debug
ctest --test-dir build/host --output-on-failure -C Debug
cmake -S platform -B platform/build/docs-sdk -DCMAKE_BUILD_TYPE=Debug
cmake --build platform/build/docs-sdk --parallel 2 --config Debug
ctest --test-dir platform/build/docs-sdk --output-on-failure -C Debug
```

Прошивка: [сборка](../getting-started/building.md). Host-тесты не проверяют USB/BLE, display, sleep, wakeup и Flash на физическом устройстве. Скрипты `tools/test_lua_device.py` и `tools/check_install_responsiveness.py` выполняются отдельно и изменяют тестовые пакеты на подключённой плате.

## Установка и откат через USB

Закройте Flare и мониторы последовательного порта. Начните проверку с рабочего циферблата
и завершите предыдущую передачу. Укажите порт своей платы и новый путь к отчёту.

```sh
python tools/check_install_responsiveness.py --port /dev/ttyACM0 --output temp/install-report.json
```

Проверка остановится, если на часах уже есть `test.flint.installcheck`. Скрипт проверяет
отказ при повреждённой передаче, повтор с нулевого байта, отключение во время проверки
пакета, возобновление и откат со второй версии на первую. Во время установки счётчик
закрыт системным экраном. В конце скрипт возвращает предыдущее приложение и удаляет
тестовый пакет. При отсоединении кабеля проверьте ошибки очистки в отчёте.

Чтобы подтвердить выполнение Lua, нужны как минимум две выборки `logic_count` при
`install_active=1` до ответа на `install_commit`. Счётчик должен вырасти между
первой и последней выборками. Значение до начала операции приводится для справки.
Если выборок недостаточно или счётчик уменьшился, скрипт завершится с ошибкой
`Inconclusive`. Если счётчик не изменился, скрипт сообщит об отсутствии роста.
В обоих случаях в JSON остаются выборки и причина ошибки. Недостаток данных сам
по себе не доказывает зависание приложения.
