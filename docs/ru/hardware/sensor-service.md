# Сервис аппаратных данных

Core единолично владеет публичным `sensors::Broker`, permissions, subscriptions и cache.
OS backend передаёт bounded desired snapshot и последний sample каждого источника (до16).
Задержавшийся Core приводит к coalescing, а не к росту памяти. Worker не исполняет Lua
и не читает Core: он только уведомляет задачу владельца о готовых данных.

Одна задача FreeRTOS обслуживает I2C, включая touch/RTC, и измеряет напряжение,
если подключён аккумулятор и включён его опрос. Без I2C и опроса аккумулятора задача,
очередь и кэш исключены из сборки. Профиль `flint_spark` включает
CST816, QMI8658 и PCF85063. Каталог строится из
конфигурации. I2C handles и chip ID публичных sensors создаются/проверяются только по demand.

При сбросе CST816 выдерживаются интервалы 10 и 200 мс. Изменение состояния контакта
будит обработчик через GPIO14 с подтяжкой. До отпускания пальца чтения разделяет
минимум 16 мс. Повторные прерывания не сбрасывают этот интервал. Касания обрабатываются
между транзакциями I2C с тайм-аутом 5 мс. Core забирает до 16 записей за раз.
При нехватке места очередь объединяет перемещения одного контакта. Переполнение
отменяет жест. Палец, удерживаемый при смене приложения, нужно отпустить.

При ошибке запуска или передачи по I2C либо после трёх подряд некорректных отчётов
задача снимает обработчик прерывания CST816 и освобождает только его дескриптор I2C.
Общая шина, RTC и IMU не сбрасываются. Задача повторяет запуск CST816 через 1, 2 и 4 с
после очередного сбоя. Во время ожидания и сброса она обслуживает другие устройства.
Первый корректный отчёт восстанавливает лимит попыток. Если все три попытки не удались,
сенсор остаётся выключенным до перезагрузки часов.

BMP/BME: forced conversion12ms, затем sleep, minimum1000ms/default5000ms. Bosch init
выполняет одну транзакцию за worker turn. VEML7700: minimum500ms/default1000ms, gain1/8,
integration100ms, deadline210ms, shutdown после чтения. Saturation — ошибка, без autorange
и коррекции нелинейности. IMU: minimum20ms/default40ms; CTRL2/CTRL3 ODR code7 при interval
меньше36ms, code8 иначе. Точная 6DOF rate зависит от ревизии QMI8658C. Ускорение — m/s2,
диапазон +/-2g; угловая скорость — rad/s, +/-512dps. Оси device — identity sensor X/Y/Z,
без display rotation. Направление относительно корпуса/экрана и mounting calibration
аппаратно не подтверждены.

Без demand публичные sensors не опрашиваются, IMU выключается, ALS завершает текущую
конверсию и shutdown. Worker спит до IRQ/изменения snapshot/реального deadline.
При ошибке driver останавливается. Recovery увеличивает source generation и публикует
pending, инвалидируя старый good cache. До успешного sample допускаются3 попытки с
backoff1/2/4s; затем новый explicit refresh разрешает следующий цикл. Повторное чтение
не обновляет физический timestamp.

По умолчанию опрос аккумулятора выключен. Без модуля `battery_adc` или без
`CONFIG_FLINT_BATTERY_CONNECTED=y` прошивка не инициализирует АЦП и запросы
`power` возвращают `not_supported`. При включённом опросе задача читает АЦП каждые
30 с. После ошибки, нулевого показания или при возрасте данных более 90 с
`voltage_mv` возвращает `source_unavailable`. Поле `status` принимает значения
`valid`, `failed` или `stale`. Поля `age_ms` и `measured_at_ms` относятся к последнему
успешному измерению и до него недоступны.

Задача опрашивает PCF85063 каждые 30 с. После ошибки запуска или чтения она
повторяет попытку через 100, 500 и 2000 мс, затем возвращается к интервалу 30 с.
Успешное чтение восстанавливает запас попыток. Первое достоверное показание
после запуска или сбоя будит Core даже при погашенном экране. Обычные обновления
не будят Core. До получения достоверного времени часы ожидают синхронизации.
При остановке генератора, неверном BCD или дате вне допустимого диапазона
показание отклоняется. Метка из хранилища не заменяет показание RTC.

Core вычисляет текущее UTC по кэшу и монотонному времени без доступа к I2C.
Запрос `time_set` выполняется без ожидания следующего опроса. Пока запись
выполняется, второй запрос отклоняется, а запоздалое чтение прежнего времени
игнорируется. Задача проверяет запись обратным чтением перед уведомлением Core.
При ошибке записи Core продолжает отсчёт от принятого UTC. Кэш RTC остаётся
недоступным до успешной повторной синхронизации в этом сеансе.

Для новой записи в истории Core должен получить подтверждение RTC до истечения
5 000 мс с момента принятия запроса. Поля `settings_get` позволяют отличить
источник текущего времени (`time_source`) от последней успешной синхронизации
(`last_sync_utc`, секунды Unix UTC или `0`, если дата неизвестна).
Ошибка сохранения истории попадает в диагностику `last_sync_storage_error`.
После перезапуска доступна последняя сохранённая дата.

PWM остаётся Core-owned. Beep ограничен5s непрерывно, минимум100ms между командами,
паузой не короче предыдущего burst и mute (defaultfalse, хранит Core). Повторы не продлевают
burst сверх5s. PWR/BOOT: IRQ, debounce30ms, hold1000ms, focused input value1/2.
Power hold устанавливается до создания task. `deviceReleasePower` — явная операция после
quiesce storage/transports; кнопка сама питание не отключает.

Diagnostics содержат metadata: wakes/missed deadlines/max wake delay/cycle, stack watermark,
sample gaps/coalescing, counts/errors/time I2C/ADC. Это runtime counters, не измерения мощности.
Raw sensor values не выдаются в обход permissions. I2C counters охватывают I2cDevice;
raw CST816 transactions выполняет отдельный драйвер.

## Сборка и перенос

Нужны ESP-IDF6.1, ESP32-S3 и IgniteSDK ContractRevision0x20261115. CMake проверяет версию контракта в `platform/`.
Пакеты необходимо пересобрать под несовместимую revision. Partition layout не меняется,
storage не форматируется: `/storage/packages/settings.bin` и `grants.bin` сохраняются.
Старые grants не дают новые sensor permissions автоматически: запросы проверяет Core.

## Невыполненная аппаратная проверка

Host mocks и ESP32-S3 compile/build не подтверждают физическое поведение. Проверить:
touch IRQ/latency/overflow под I2C нагрузкой; wiring/pullups/address; RTC oscillator-stop,
снятие battery, readback/reboot; ADC calibration/divider; реальные IMU ODR/оси/готовность;
disconnect/reconnect/recovery; button bounce/hold; питание по USB. Снять counters/stack,
CPU awake time и ток battery/USB для idle/no-demand, ALS, IMU20/40ms и BLE. Проверить
power loss при settings/grants/RTC writes и безопасное выключение. Эти timing, hardware
и energy проверки пока не выполнены.

Остановка PWM по deadline выполняется Core event loop: физическое превышение длительности при задержке задачи требует измерения на устройстве. Это не аппаратный таймер отсечки.

## SDK revision

Обычная сборка использует подмодуль `platform/`. Задавайте внешний `FLINT_PLATFORM_DIR` только при совместной разработке SDK.


## Фоновые service VM: модельная политика

`[background]` — отдельная от hardware policy секция device.toml. Для Spark установлены
предварительные пределы: max_services=2, общий declared memory budget131072B,
foreground reserve49152B. Это целевой предел допуска, не гарантия одновременной работы
двух VM на физической плате. Отсутствующая секция или max_services=0 отключает API;
Core не создаёт service slots. Отдельных FreeRTOS tasks на сервисы нет: Core исполняет
VM кооперативно, с общим source cache/cooldown Sensor Broker и InstanceKey владельца.

Окно100ms:16384 instructions/64 native calls, quantum4096/16, wall budget4000us,
callback2000us/native call1000us. Минимумы: timer100ms, sensor100ms, durable state flush60000ms.
Генератор отклоняет неизвестные поля, неверные типы/диапазоны и budgets, где quantum
превышает окно или callback/native wall exceeds enclosing budget. Реальные wall counters
используют esp_timer, а instruction count не подменяет wall-clock limit.

Admission читает текущий internal heap и largest contiguous block, вычитает
CONFIG_FLINT_INTERNAL_MEMORY_RESERVE, foreground reserve и дополнительный32768B резерв
во время BLE startup. Existing VM allocations уже отражены в free heap; отдельный
общий policy budget ограничивает declared memory всех services. PSRAM не используется
как обещание дополнительной internal service memory. Отказ admission сохраняет возможность
foreground запуска; успешный запуск двух VM необходимо проверить под BLE/UI/Flash нагрузкой.

При включённом опросе аккумулятора Core приостанавливает фоновые службы, когда
свежее показание ниже `background.low_voltage_mv` (3400 мВ для Spark). До первого
достоверного показания ограничение не действует. Ошибка или устаревшее показание
сохраняет предыдущее решение. Чтобы снять ограничение, Core должен получить свежее
показание не ниже порога. Без опроса аккумулятора эта политика отключена.

В заводском приложении «Службы» отображаются по три службы на странице,
их состояние и причина перехода. В карточке службы доступны кнопки «Пуск»,
«Стоп», «Пауза», «Продолж.», «Авто выкл», «Авто вкл» и «Отозвать».
Набор кнопок зависит от состояния службы и разрешения на выполнение.
Действие выполняется при отпускании. Если между нажатием и отпусканием меняется
выбранная служба или действие, команда отменяется. Остановить службу и отозвать
разрешение на выполнение можно прямо на часах.
Управление требует проверенного установленного factory package и system.diagnostics;
обычный UI или service VM не получает эти права из package ID. Компонент требует
CapBackground, поэтому не появляется на неподдерживаемых моделях.

Локальные проверки config bounds и sandbox UI с mock service rows не заменяют проверку
живых VM на ESP32-S3. Измерить2VM admission, peak/fragmentation heap, Core wakeups,
wall/CPU under BLE/UI load и ток при running/paused/no-services. Проверить энергопорог
с реальной battery calibration и power-cycle/autostart/grant revocation. До проверки полной матрицы нагрузок значение max_services=2 остаётся предварительным.

## Измерение размеров и ресурсов

Используйте `idf.py -B build/<ваша-конфигурация> size` и linker map своей сборки.
Статический DIRAM не включает Lua VM, очереди, caches и другие runtime allocations.
Проверяйте free/largest-block/peak heap и task watermarks под нагрузкой; не уменьшайте
стеки и резервы по одному idle-снимку. Локальные логи и результаты храните в `temp/`
и отчёте задачи, вне документации validation.
