[English translation](../../en/architecture/overview.md)

# Архитектура FlinT OS

`main/app_main.cpp` инициализирует NVS и запускает основной цикл. `src/core/application.cpp` владеет Core и связывает аппаратные адаптеры с переносимым SDK. USB, BLE и input передают работу владельцу Core. OS содержит аппаратные реализации, закреплённый `platform/` — общие контракты.

- [Дисплей и recovery](display.md).
- [Жизненный цикл BLE](ble-lifecycle.md).
- [Ввод и системный UI](input-and-system-ui.md).
- [Companion](companion-protocol.md).
- [Структура репозитория](../development/repository-layout.md).
- [Диагностика](../development/testing.md).
- [IgniteSDK](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/c9ff0abcd888ce076ba515441dd678212dbff64d/docs/ru/ARCHITECTURE.md).

Настройки находятся в `config/`, реализации аппаратных модулей — в `src/modules/`. Выбранные заголовки, версия и заводские пакеты создаются в каталоге сборки: `generated/` и `factory/`. Генерация OS не записывает эти артефакты в исходники.

Прошивка монтирует `/factory` только для чтения и включает `Platform::read_only_factory`. SDK запоминает расположение штатных пакетов и число служб после полного обхода каталога. При изменении пользовательских пакетов счётчик устаревает. Запускаемый пакет проверяется заново. Для изменяемого тома этот режим нужно отключить.

[Подключение и обновление SDK](../development/sdk-integration.md).
