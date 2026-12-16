<p align="center">
  <img src="resources/docs/readme-hero.svg" alt="Янтарный циферблат на обложке FlinT OS" width="960">
</p>

# FlinT OS

Прошивка для **FlinT Spark** на ESP32-S3: циферблаты, приложения и темы устанавливаются без перепрошивки.

**Alpha** · **ESP32-S3** · [PolyForm Noncommercial 1.0.0](LICENSE)

[Быстрый старт](#быстрый-старт) · [Прошивка](#прошивка) · [Документация](#документация) · [English](docs/en/README.md)

## Возможности

- **Ignite.** Устанавливайте приложения, циферблаты, темы и языки отдельными пакетами. Код приложений выполняется в ограниченном Lua Runtime.
- **Flare.** Управляйте пакетами и разрешениями с компьютера через USB или аутентифицированный BLE.
- **Восстановление.** Режим восстановления не зависит от запущенного приложения. Заводские пакеты защищены от записи, пользовательские пакеты и настройки хранятся отдельно.

## Быстрый старт

Нужны Git, активированное окружение **ESP-IDF 6.1.0** и Python **3.11+**. Выполните из корня репозитория:

```sh
git submodule update --init --recursive
python -m pip install Pillow
python tools/select_device.py --device flint_spark --build
```

Это **только сборка**: плата не нужна. Сборка создаёт `flint_os.bin` и `factory.bin`. Используется закреплённый [IgniteSDK](platform/README.md) из `platform/`. В [инструкции сборки](docs/ru/getting-started/building.md) — настройка ESP-IDF, изолированный каталог сборки и команды `idf.py`.

## Прошивка

Перед записью проверьте [ревизию платы и подключение дисплея](docs/ru/hardware/spark-s3-supermini.md), а на уже работающем устройстве сохраните важные данные. Первая прошивка записывает приложение, карту разделов и заводской образ; обновление только приложения по OTA не заменяет этот шаг. [Команды прошивки](docs/ru/getting-started/building.md) · [Подключение к Flare и восстановление](docs/ru/getting-started/device-use.md).

## Приложения и управление

В **Ignite Hub** приложения [FlinT Flare](https://github.com/DeeTech-Labs/Flint-Flare) можно устанавливать, запускать и удалять пользовательские пакеты, выбирать циферблат, тему и язык, выдавать и отзывать разрешения. [Формат Ignite и сборка пакета](docs/ru/development/ignite-packages.md).

## Аппаратная конфигурация Spark

Профиль `flint_spark`: **ESP32-S3 Super Mini** и **ST7789 240×280** (интерфейс 280×240). На проверенной плате — 4 МиБ Flash и 2 МиБ Quad PSRAM. В активном профиле не настроены сенсорный ввод, кнопки и батарея; конфигурация Waveshare пока неактивна. [Распиновка](docs/ru/hardware/spark-s3-supermini.md) · [Карта Flash и миграция](docs/ru/development/configuration.md).

## Структура и проверка

`src/` содержит драйверы, транспорт и восстановление; `config/` — конфигурации плат и разделов; `platform/` — общий Core и Runtime. [Карта репозитория](docs/ru/development/repository-layout.md) · [Интеграция SDK](docs/ru/development/sdk-integration.md).

[CI Platform and S3](https://github.com/DeeTech-Labs/FlinT-OS/actions/workflows/host-tests.yml) запускает хост-тесты и собирает прошивку ESP32-S3. Это не проверка физической платы. [Локальные тесты](docs/ru/development/testing.md) · [Границы проверки датчиков и фоновых служб](docs/ru/hardware/sensor-service.md).

## Документация

- **Первые шаги:** [индекс документации](docs/ru/README.md), [сборка и прошивка](docs/ru/getting-started/building.md), [работа с устройством](docs/ru/getting-started/device-use.md).
- **Разработка:** [архитектура](docs/ru/architecture/overview.md), [Companion USB/BLE](docs/ru/architecture/companion-protocol.md), [добавление модуля](docs/ru/development/extending.md), [инструменты](docs/ru/development/tools.md).
- **Проект:** [план развития](docs/ru/project/roadmap.md), [история изменений](CHANGELOG.md), [вклад в проект](CONTRIBUTING.md), [поддержка](SUPPORT.md), [безопасность](SECURITY.md), [правила сообщества](CODE_OF_CONDUCT.md).

[Сайт FlinT](https://flint.deetech.ru/) · [Индекс экосистемы](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/main/docs/ru/README.md) · [Исходники сайта](https://github.com/DeeTech-Labs/FlinT-Web) · [Обсуждения](https://github.com/DeeTech-Labs/FlinT-OS/discussions)

## Лицензия

[PolyForm Noncommercial 1.0.0](LICENSE) + [FlinT Community Exception](docs/ru/legal/community-exception.md). [Полные условия лицензирования](docs/ru/legal/licensing.md) · [Уведомления о компонентах](NOTICE).

## Участники

FlinT OS разрабатывает [DeeTech Labs](https://github.com/DeeTech-Labs) вместе с [участниками проекта](https://github.com/DeeTech-Labs/FlinT-OS/graphs/contributors). Спасибо за код, тесты, отчёты об ошибках, документацию и переводы.
