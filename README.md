<p align="center">
  <img src="resources/docs/flint-os-board.svg" alt="FlinT OS: янтарная схема Spark со слоями Ignite, Core и ESP32-S3" width="1200">
</p>

<p align="center">
  <a href="https://github.com/DeeTech-Labs/FlinT-OS/actions/workflows/host-tests.yml"><img src="https://github.com/DeeTech-Labs/FlinT-OS/actions/workflows/host-tests.yml/badge.svg?branch=main" alt="Статус CI: Platform and S3" height="30"></a>
  <a href="docs/ru/hardware/spark.md"><img src="resources/docs/badges/spark.svg" alt="Профиль Spark на ESP32-S3" height="30"></a>
  <a href="docs/ru/README.md"><img src="resources/docs/badges/docs.svg" alt="Документация FlinT OS" height="30"></a>
  <a href="LICENSE"><img src="resources/docs/badges/license.svg" alt="Лицензия PolyForm Noncommercial 1.0.0" height="30"></a>
</p>

# FlinT OS

Прошивка для **FlinT Spark** на ESP32-S3: циферблаты, приложения и темы устанавливаются без перепрошивки.

**Статус: alpha.**

[Собрать](#быстрый-старт) · [Прошить](#прошивка) · [Разрабатывать](#структура-и-проверка) · [English](docs/en/README.md)

## Возможности

- **Ignite.** Устанавливайте приложения, циферблаты, темы и языки отдельными пакетами. Код приложений выполняется в ограниченном Lua Runtime.
- **Flare.** Управляйте пакетами и разрешениями с компьютера через USB или аутентифицированный BLE.
- **Восстановление.** Режим восстановления не зависит от запущенного приложения. Заводские пакеты защищены от записи, пользовательские пакеты и настройки хранятся отдельно.

## Быстрый старт

Нужны Git, активированное окружение **ESP-IDF 6.1.0** и Python **3.11+**. Выполните из корня репозитория:

```sh
git submodule update --init --recursive
python -m pip install Pillow
python tools/select_device.py --device flint_spark --build-dir build/spark --sdkconfig build/spark/sdkconfig --build
```

Это **только сборка**: плата не нужна. Сборка создаёт `flint_os.bin` и `factory.bin`. Используется закреплённый [IgniteSDK](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/770e311f7f509b96b32351d6db01a7703cf8bcf2/README.md) из `platform/`. В [инструкции сборки](docs/ru/getting-started/building.md) — настройка ESP-IDF, изолированный каталог сборки и команды `idf.py`.

## Прошивка

Перед записью проверьте [ревизию платы и распиновку](docs/ru/hardware/spark.md). Сохраните важные данные и при смене разметки перенесите их до прошивки. Первая прошивка записывает приложение, карту разделов и заводской образ. Обновление только приложения по OTA не заменяет этот шаг. [Команды прошивки](docs/ru/getting-started/building.md) · [Подключение к Flare и восстановление](docs/ru/getting-started/device-use.md).

## Приложения и управление

В **Ignite Hub** приложения [Flint Flare](https://github.com/DeeTech-Labs/Flint-Flare) можно устанавливать, запускать и удалять пользовательские пакеты, выбирать циферблат, тему и язык, выдавать и отзывать разрешения. [Формат Ignite и сборка пакета](docs/ru/development/ignite-packages.md).

## Аппаратная конфигурация Spark

Профиль `flint_spark` рассчитан на **ESP32-S3** с дисплеем ST7789V2 240×280 и интерфейсом 280×240. Включены сенсорный ввод, подсветка, IMU, RTC, зуммер и управление питанием и кнопками. Измерение напряжения аккумулятора по умолчанию выключено. Память — 16 МиБ Flash QIO и 8 МиБ Octal PSRAM на 80 МГц. Для подключения обновите Flare до сборки с поддержкой `flint_spark`. [Распиновка](docs/ru/hardware/spark.md) · [Карта Flash и миграция](docs/ru/development/configuration.md).

## Структура и проверка

`src/` содержит драйверы, транспорт и восстановление; `config/` — конфигурации плат и разделов; `platform/` — общий Core и Runtime. [Карта репозитория](docs/ru/development/repository-layout.md) · [Интеграция SDK](docs/ru/development/sdk-integration.md).

[CI Platform and S3](https://github.com/DeeTech-Labs/FlinT-OS/actions/workflows/host-tests.yml) запускает хост-тесты и собирает прошивку ESP32-S3. Это не проверка физической платы. [Локальные тесты](docs/ru/development/testing.md) · [Границы проверки датчиков и фоновых служб](docs/ru/hardware/sensor-service.md).

## Документация

- **Первые шаги:** [индекс документации](docs/ru/README.md), [сборка и прошивка](docs/ru/getting-started/building.md), [работа с устройством](docs/ru/getting-started/device-use.md).
- **Разработка:** [архитектура](docs/ru/architecture/overview.md), [Companion USB/BLE](docs/ru/architecture/companion-protocol.md), [добавление модуля](docs/ru/development/extending.md), [инструменты](docs/ru/development/tools.md).
- **Проект:** [план развития](docs/ru/project/roadmap.md), [история изменений](CHANGELOG.md), [вклад в проект](CONTRIBUTING.md), [поддержка](SUPPORT.md), [безопасность](SECURITY.md), [правила сообщества](CODE_OF_CONDUCT.md).

[Сайт FlinT](https://flint.deetech.ru/) · [Индекс экосистемы](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/770e311f7f509b96b32351d6db01a7703cf8bcf2/docs/ru/README.md) · [Исходники сайта](https://github.com/DeeTech-Labs/FlinT-Web) · [Обсуждения](https://github.com/DeeTech-Labs/FlinT-OS/discussions)

## Лицензия

[PolyForm Noncommercial 1.0.0](LICENSE) + [FlinT Community Exception](docs/ru/legal/community-exception.md). [Полные условия лицензирования](docs/ru/legal/licensing.md) · [Уведомления о компонентах](NOTICE).

## Участники

FlinT OS разрабатывает [DeeTech Labs](https://github.com/DeeTech-Labs) вместе с [участниками проекта](https://github.com/DeeTech-Labs/FlinT-OS/graphs/contributors). Спасибо за код, тесты, отчёты об ошибках, документацию и переводы.
