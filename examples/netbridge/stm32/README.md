# Пример STM32H743: netbridge + MQTTS + встроенный HTTP-сервер

Узел на STM32H743VIT6: до платформы cogitor-go он добирается по **MQTTS** (TLS 1.2,
закреплённый CA платформы) через ESP32-мост netbridge, и сам отдаёт статусную
страницу по HTTP на порту 80 через тот же netlink. Это самостоятельный
CMake-проект — так же, как продуктовая прошивка, он подключает SDK через
`add_subdirectory()` и сам решает, какие третьи источники использовать.

Русский | [English](README.en.md)

## Структура

- `main.cpp` — конфигурация примера, две задачи FreeRTOS (`app`, `web`), стек
  `TcpStream → TlsStream → mqtt::Client → iot::MqttTransport`, запуск сервисов
  (`NetbridgeStm32` → `IotService` → `MetricsService`), источник статуса для страницы.
- `CMakeLists.txt` — проект целиком: пути к зависимостям, библиотеки FreeRTOS/lwIP/mbedTLS,
  прошивка, `.bin`/`.hex`, цель `flash`.
- `board/board.{h,cpp}` — тактовый генератор 400 МГц (HSE 25 МГц → PLL1), два светодиода,
  консоль USART1, newlib-склейка (`_sbrk`), хуки отказа FreeRTOS, `LWIP_RAND`/`LWIP_ASSERT`
  и `mbedtls_hardware_poll` через H7 RNG. Реализован на регистрах, без ST HAL — так же,
  как порт `ports/stm32`.
- `board/FreeRTOSConfig.h` — вытесняющее планирование, тик 1 кГц, `configUSE_TIMERS 0`
  (в этой копии ядра нет `timers.c`), имена ISR через `#define` (в `port.c` они naked).
- `board/lwipopts.h`, `board/arch/cc.h` — lwIP 2.2 в режиме `NO_SYS=0` с сокетами:
  форма задач tcpip, пулы, `MEMP_NUM_TCP_PCB_LISTEN`, склейка типов и байтный порядок.
- `board/cogitor_mbedtls_config.h`, `board/mbedtls_port.cpp` — минимальный legacy (не PSA) mbedTLS
  3.6: TLS 1.2, ECDHE-ECDSA + AES-GCM, X.509/PEM, ECP P-256, статический пул памяти
  24 КиБ в DTCM, entropy из аппаратного RNG. Пул лежит в tightly-coupled памяти, как у
  stm32-appcore: его трогает только ядро, а EC-математика проходит по нему тысячи раз за
  рукопожатие — на общей шине AXI это дороже. Проверки даты нет — RTC на плате не используется,
  а смещение по времени узел получает от платформы (NTP-оффсет в `IotService`).
- `board/platform_ca.hpp` — PEM корня платформы. По умолчанию пуст, и это правильный
  дефолт для репозитория.
- `board/startup_h743.c`, `board/STM32H743VI.ld` — таблица векторов, `.data`/`.bss`/`.ccmram`,
  вектор инициализации конструкторов. `FLASH` ограничен 1920 КиБ, поэтому обрамляющий
  линкер **не может** положить код поверх сектора `0x081E0000` (DeviceSecrets/FlashConfig).
- `iot/telemetry.{hpp,cpp}` — `hal::MetricsSource` для `app::MetricsService`: ОЗУ и
  flash микросхемы, netlink и Wi-Fi. Источник принимает снимок из обычной структуры через указатель на
  функцию, поэтому ему не нужны ни сервисы, ни плата — кадр проверяется на хосте.
- `iot/identity.{hpp,cpp}` — атрибуты устройства (`mcu`, `netlink`, `coreHz`,
  `httpPort`, `tls`). Переполнение — `NoMem`, а не усечённый документ: он заменил бы
  на платформе весь набор атрибутов мусором.
- `net/tcp_listener.{hpp,cpp}` — `bind`/`accept` для lwIP-сокетов. В SDK нет абстракции

  слушающего сокета (`hal::Stream` — только клиент), и `hal::stm32::TcpStream` не умеет
  принимать уже установленное соединение, поэтому приём лежит здесь.
- `web/status_page.{hpp,cpp}`, `web/web_routes.{hpp,cpp}` — рендер JSON-статуса и маршруты
  HTTP. Слои намеренно не зависят от платы: структура + `hal::Stream`, поэтому весь
  интерфейс проверяется на хосте без устройства (см. «Тесты»).

## Сборка

Требуется arm-none-eabi-gcc (собрано и проверено на GCC 15.2.1), CMake 3.21+, ninja или
MinGW Makefiles, и пять деревьев исходников, которые **не** скачиваются сами собой:

| Переменная | Что указывает |
| --- | --- |
| `COGITOR_SDK_DIR` | корень `cogitor-iot-sdk` (по умолчанию — `../../..`) |
| `COGITOR_FREERTOS_DIR` | FreeRTOS-Kernel V11 (`tasks.c`, `portable/GCC/ARM_CM4F`) |
| `COGITOR_LWIP_DIR` | lwIP 2.2 (`src/include/lwip`, `contrib/ports/freertos`) |
| `COGITOR_MBEDTLS_DIR` | mbedTLS 3.6 (`include/mbedtls`, `library`) |
| `COGITOR_STM32_CMSIS_INCLUDE_DIRS` | каталоги с `core_cm7.h` и `stm32h743xx.h` |
| `COGITOR_NETBRIDGE_DIR` | репозиторий netbridge (`hosts/stm32/net/net_link.cpp`) |

Ниже — путь «принести всё самому»; в SDK для этого есть замок `deps.lock` и
`tools/ci/deps.sh` (в корне репозитория), и ровно так же делает CI:

```bash
sh tools/ci/deps.sh ensure example               # FreeRTOS, lwIP, mbedTLS, CMSIS, netbridge
eval "$(sh tools/ci/deps.sh env arm-gnu-linux)"  # ARM_GNU_TOOLCHAIN_PATH; Windows — arm-gnu-windows
cmake -S examples/netbridge/stm32 -B build/stm32-netbridge -G Ninja \
  -DARM_GNU_TOOLCHAIN_PATH="$ARM_GNU_TOOLCHAIN_PATH" \
  -DCOGITOR_FREERTOS_DIR="$(sh tools/ci/deps.sh path freertos)" \
  -DCOGITOR_LWIP_DIR="$(sh tools/ci/deps.sh path lwip)" \
  -DCOGITOR_MBEDTLS_DIR="$(sh tools/ci/deps.sh path mbedtls)" \
  -DCOGITOR_STM32_CMSIS_INCLUDE_DIRS="$(sh tools/ci/deps.sh path cmsis_core/CMSIS/Core/Include);$(sh tools/ci/deps.sh path cmsis_device_h7/Include)" \
  -DCOGITOR_NETBRIDGE_DIR="$(sh tools/ci/deps.sh path netbridge)" \
  -DCOGITOR_EXAMPLE_HOST=iot.example.test \
  -DCOGITOR_EXAMPLE_PRODUCT_ID=Main \
  -DCOGITOR_EXAMPLE_DEVICE_ID=stm32h743 \
  -DCOGITOR_EXAMPLE_CA_FILE=<путь-к-ca.pem>
cmake --build build/stm32-netbridge
```

Свои деревья (рабочие копии, патчи, другая версия) передаются теми же переменными напрямую;
для них `DEPS_DIR_<ID>` указывает провижеру использовать их как есть, не перезаписывая.

Получаются `netbridge_stm32.elf`, `.bin`, `.hex`, `netbridge_stm32.map` и размер секций.
Ориентир текущей сборки: 243 КиБ flash, 224 КиБ AXI SRAM, 65 КиБ DTCM (пулы `memp` lwIP и
crypto-пул).

Netlink по умолчанию — USART3 (`NETLINK_TRANSPORT=uart`); для SPI2-моста передайте
`-DNETLINK_TRANSPORT=spi` (частота — `NETLINK_SPI_CLOCK_HZ`, должна совпадать с настройкой
моста).

## Подключение к платформе

**TLS обязателен.** Порт 1883 отвергается на этапе компиляции (`static_assert` в
`main.cpp`): молчаливый downgrade до plaintext — тот сбой, который замечают только
после повторного использования учёных данных. Если CA не задан, узел не подключается,
а пишет в консоль `no platform CA`.

1. Корень CA публичный, учетные данные для него не нужны:

   ```bash
   curl -fsS -k https://<host>/api/v1/mqtt/ca.pem -o ca.pem
   ```

   `-k` оправдан ровно один раз и только в своей сети: скачивание сертификата не может
   проверить самого себя. Дальше этот PEM закрепляется в прошивке и проверяется при
   каждом handshake.

2. Устройство регистрируется в продукте (`product_id`, `device_id`, `access_token`) —
   как и в ESP32-примере.

3. Секреты (`COGITOR_EXAMPLE_ACCESS_TOKEN`, `COGITOR_EXAMPLE_WIFI_PASSWORD`) передаются
   либо через переменные окружения (CI так и делает), либо `-D...` в каталог сборки.
   В репозитории их нет: `build/` не индексируется. Пустой токен — это не отказ брокера:
   транспорт даже не открывает сокет, а `last_error` на статус-странице показывает
   `InvalidArg` (перенастройка без переменной окружения — типичный способ это получить).

4. `COGITOR_EXAMPLE_WIFI_SSID`/`_PASSWORD` — это Wi-Fi, к которому подключается
   ESP32-мост; они уходят в мост по netlink после запуска сервисов.

Строки конфигурации попадают в бинарь как макросы компилятора
(`COGITOR_EXAMPLE_*`), поэтому один собранный образ соответствует одной установке
платформы. Это осознанный выбор: фолбэк «возьмём из flash, если не задано» означал бы,
что прошивка может молча уйти на другой стенд.

### Что уходит на платформу

Кадр телеметрии собирает `app::MetricsService` (раз в 30 с): `uptimeSeconds` и всё,
что добавляет `iot/telemetry.cpp`.

| Группа | Ключи |
| --- | --- |
| ОЗУ узла | `totalDram`, `freeDram`, `minFreeDram`, `ccmTotalBytes`, `ccmUsedBytes` |
| Куча | `freeHeap`, `minFreeHeap` |
| Flash | `storageTotalBytes`, `storageUsedBytes` |
| Netlink | `linkReady`, `linkBaud`, `linkRxFrames`, `linkTxFrames`, `linkCrcErrors`, `linkOversize` |
| Wi-Fi (после ассоциации) | `wifiConnected`, `wifiRssi`, `wifiChannel`, `wifiSsid`, `wifiIp` |

Имена — те же, что отдаёт `hal::esp32::HeapMetrics` в ESP32-демо (и `totalDram`/
`storage*` у stm32-appcore), но значения считаются по реальной карте этой платы:

- `totalDram` — ОЗУ микросхемы, а не размер пула: 512 KiB AXI + 288 KiB D2
  (SRAM1/2/3) + 64 KiB D3 (SRAM4) = 864 KiB. DTCM в сумму не входит, у неё своя пара
  `ccm*` — DMA её не видит, и её давление — отдельный факт. ITCM — не память данных.
  В DTCM уходят пулы `memp` lwIP — линкер забирает их по именам `memp_memory_*`/`memp_tab_*` —
  и пул mbedTLS; куча `mem.c` (32 КиБ), пул `heap_4` (64 КиБ), стеки задач и кольцо лога
  остаются в AXI, потому что DMA в DTCM не достает. Поэтому `ccmUsedBytes` считает и
  криптографию, как у stm32-appcore, а не только lwIP.
- `freeDram`/`minFreeDram` измеряются, а не объявляются: незанятая часть AXI от
  `__spare_base` до текущего MSP, остаток newlib-резерва между break и `__heap_end`,
  свободные блоки `heap_4` и банки, которые образ не карту. Банки D2/D3 после сброса
  загейтированы по тактам и в `.ld` не описаны — они «свободно», а не «аллоцируемо», и
  README это различие держит в тексте, а не в названии ключа.
- `freeHeap`/`minFreeHeap` — потолок `pvPortMalloc()`, то есть сколько реально даст
  аллокатор. На плате с мегабайтом ОЗУ это заметно меньшее число, и это правильно:
  размер пула — решение сборки (`configTOTAL_HEAP_SIZE`), а не характеристика кристалла.
- `storageTotalBytes` — весь массив flash (1920 KiB образа + 128 KiB CONFIG под
  DeviceSecrets), `storageUsedBytes` — что занимает собранный образ (текст, rodata,
  инициализаторы `.data`) по линкер-символам. `.bss` во flash не считается.

Резервы берутся из `board/STM32H743VI.ld` (`__ram_size`, `__ccmram_size`,
`__flash_size`, `_config_flash_size`, `__spare_base`), а не из второй копии «128K» в
C++ — иначе метрика могла бы разойтись с картой памяти молча.

Счётчики сессии (`connects`, `reconnects`, `connectFailures`, `disconnects`, `ntp*`,
`uptimeMs`) публикует `app::IotService` отдельным кадром.

Трёх вещей нет, и это не забывчивость: `largestFreeBlock`/`largestFreeDramBlock` —
`heap_4` не умеет отдавать максимальный свободный блок (в отличие от `heap_caps` на
ESP32), `freePsram`/`minFreePsram` — на плате нет PSRAM (внешняя SPI flash у appcore —
это хранилище, не ОЗУ), а `bridgeHeapFree`/`bridgeHeapMin` требуют запроса к мосту,
который блокирует до ответа, тогда как `NetLink` принадлежит задаче netlink.

Атрибуты устройства публикует `iot/identity.cpp` — один раз при каждом входе в
`online` (колбэк ставится до `start()` сервисов, `app::IotService` вызывает его после своих
`ota_version`/NTP): `mcu`, `netlink` (`spi2` или `usart3` — значение приходит из
`NETLINK_TRANSPORT`, второго переключателя в примере нет), `coreHz`, `httpPort`, `tls`.
`firmwareVersion` и `otaModule` добавляет сессия. `apps`, `features` и `transport`
здесь не появятся: их публикует `ExtensionService`, а апплетов у этого узла нет —
набор ключей это контракт, а не украшение карточки.

## Прошивка

```bash
cmake --build build/stm32-netbridge --target flash   # openocd в PATH или -DOPENOCD_PATH=...
```

Цель `flash` выполняет `flash write_image erase` по собранному `.bin`, то есть стирает
только затронутые секторы, и подключается с `adapter speed 240`, `transport select swd`,
`reset_config none separate` — без этого на H743 + ST-Link V2 AP теряется прямо
посреди прошивки. `find_program` ищет `openocd` в PATH; угадывать каталог с версией в
CMakeLists нечем: он ломается при первом же обновлении xPack.
**Полной стирания кристалла в этом проекте нет намеренно**: сектор `0x081E0000`
содержит
DeviceSecrets и FlashConfig, их потеря означает повторную прошивку на стенд и повторную
регистрацию устройства. Если нужно прошить образ вручную:

```bash
openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
  -c "adapter speed 240" -c "transport select swd" -c "reset_config none separate" \
  -c "init; reset halt; flash write_image erase build/stm32-netbridge/netbridge_stm32.bin 0x08000000; reset run; shutdown"
```

Ожидаемое предупреждение линкера — `_close/_write/... is not implemented` (из
`-specs=nosys.specs`; stdio здесь не используется) и «LOAD segment with RWX permissions»
(`.init_array` по спецификации ELF помечен флагом W; в flash на H7 запись всё равно
невозможна).

## Отладка по SWD, когда UART на стенде нет

Единственная консоль здесь — RAM-кольцо `g_log_ring` в `board/log_ring.hpp` (8 КиБ).
Оно читается из сессии отладки, не требуя ни USB-UART, ни работающего стека. Раскладка
фиксирована: `char data[8192]`, затем `len`, `written`, `trimmed` (на ARM32
`size_t` — 4 байта, то есть счётители по смещениям `cap`, `cap+4`, `cap+8`).
`written` — всего байт записано за жизнь образа, `trimmed` — сколько раз пришлось
вытеснить старое; `written - (len - 15)` отвечает на вопрос «что уже не прочитается».
Кольцо отвечает и на «почему нет сессии»: строка `connect failed: <Status> tries=N`
появляется при смене статуса неудачной попытки (см. `last_error` на статус-странице), а
её отсутствие при `online:false` значит, что `IotService` вообще не пытается подключиться.

```bash
NM=arm-none-eabi-nm
$NM -S build/stm32-netbridge/netbridge_stm32.elf | grep g_log_ring   # адрес и размер
openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
  -c "adapter speed 240" -c "transport select swd" -c "reset_config none separate" \
  -c "init; halt; dump_image D:/tmp/ring.bin 0x24016c00 8204; reset run; shutdown"
```

Проверенное для H743VIT6 + ST-Link V2 (V2J37S7):

- `reset_config none separate` обязателен: на дефолтном `srst_only` кристалл уходит в
  состояние, в котором OpenOCD стабильно теряет AP (`Fail reading CTRL/STAT register`,
  `Examination failed`) и все чтения памяти возвращают нули.
- `program <elf>` для этой связки непригоден — только
  `flash write_image erase <bin> 0x08000000`.
- `mdd` отвергается (`Error: Size 8 not supported`), а вывод `mdw`/`reg` в режиме
  `-f script.tcl` не доходит до stdout. Для дампа — `dump_image` + разбор хост-скриптом.
- Пути в Tcl — windows-стиль с прямыми слэшами (`D:/tmp/ring.bin`); `cygpath -w`
  даёт обратные слэши, и Tcl их не принимает.
- ST-Link держится одним процессом: вторая копия OpenOCD сообщает
  «Debug adapter doesn't support any transports?». Либо `taskkill` предыдущей, либо
  работайте через GDB-порт `:3333` уже запущенного сервера.

`arm-none-eabi-gdb` из скрипт-файла (`-x probe.gdb`) разбирает C++-символы и читает
даже function-local statics — видно счётчики netlink без единой строки логов. Два
ограничения, на которых я споткнулся:

- Предупреждение `could not convert '...' from the host encoding (CP1252) to UTF-32`
  безвредно, выражения продолжают вычисляться.
- Имена с `()` (`NetbridgeStm32::shared()::instance`) парсер GDB не принимает, а
  невидимый в этой сборке тип отказывается работать и в приведении:
  `ptype 'net::NetLink'` его находит, а `(net::NetLink *)0x...` — синтаксическая ошибка.
  GDB сам печатает `<cogitor::app::NetbridgeStm32::shared()::instance+20>` — берите
  числовой адрес оттуда, смещения берите из `ptype /o` и читайте сырые слова
  (`dump memory` + разбор на хосте).

**`detach` не запускает цель обратно.** После `print`/`dump memory` кристалл остаётся
остановленным: MQTT-сессия умирает по keepalive, платформа показывает `offline`, и это
выглядит ровно как «прошивка не переподключается». Заканчивайте скрипт так:

```gdb
monitor reset run
detach
```

## Статус-страница

Узел слушает `COGITOR_EXAMPLE_HTTP_PORT` (по умолчанию 80) на адресе, полученном мостом:

| Маршрут | Ответ |
| --- | --- |
| `GET /` | автономная HTML-страница, опрашивает `/api/status` раз в 2 с |
| `GET /api/status` | JSON: firmware, host/product/device, online/tls/ntp, netlink, Wi-Fi (SSID, RSSI, канал), IP, счётчики сессии и метрик, `last_error` (имя статуса последней неудачной попытки, пока сессия не поднялась), uptime, free heap, LED |
| `POST /api/led` | переключает светодиод PE1; `409`, если узел не может им управлять |

`http::Server` сам отвечает 404 на неизвестный путь и 405 со списком `Allow` на неверный метод,
поэтому маршруты их не дублируют. Задача `web` принимает по одному соединению и только
читает снимки счётчиков — мьютексов в примере нет, и зависшая вкладка не способна
остановить MQTT-сессию.

## Тесты

Страница и рендер не зависят от платы, поэтому покрываются обычным host-тестом SDK:

```bash
cmake -S . -B build/host -G Ninja && cmake --build build/host --target cogitor_tests
ctest --test-dir build/host --output-on-failure
```

`tests/test_stm32_web.cpp` проверяет полный и пустой снимок, экранирование JSON
(`"`, `\`, переводы строк, управляющие байты), границу вмещения scratch (ровно, на байт
меньше, пусто), `200/404/405/HEAD`, toggle светодиода, `503` без источника статуса и
`500`+счётчик отказов, когда статус не влез.

`tests/test_stm32_telemetry.cpp` и `tests/test_stm32_identity.cpp` проверяют то, что
видит платформа: кадр собирается так же, как его собирает `app::MetricsService`
(открытый объект, `uptimeSeconds`, затем источник). Покрыты — блок памяти и netlink
при выключенном Wi-Fi, счётчики кадра при `linkReady: false` (ровно тот случай, когда
в них весь смысл), отсутствие Wi-Fi-ключей до ассоциации, опущенные пустые `wifiSsid`
и `wifiIp`, экранирование SSID, отказ провайдера, источник без провайдера, точная
граница переполнения кадра и worst-case по длине (32-байтный SSID, максимальные
счётчики) против `MetricsService::kJsonBytes`; для атрибутов — точный документ,
`tls:false`, пустые строки, экранирование и та же граница вмещения.

## CI

`ci.yml` собирает этот пример отдельно (`stm32-netbridge-example`) против чистых
апстримовых деревьев — не урезанных, как в `stm32-appcore`, иначе пример теряет
переносимость. Две проверки на готовом образе:

- TLS действительно собран: `arm-none-eabi-nm` ищет `mbedtls_ssl_handshake` и
  `mbedtls_x509_crt_parse`, а в карте линковки — `mbedtls_tls.cpp.obj`. Для этого CI
  генерирует одноразовый CA (`openssl req -x509`; сертификат публичный и ни к чему не
  привязанный) и передаёт его через `COGITOR_EXAMPLE_CA_FILE`: с пустым CA видно, что
  `app_task` выходит до подключения, и компилятор выбрасывает весь TLS-стек как
  мёртвый код — линкуется так же чисто, как при выключенном `COGITOR_STM32_TLS`.
- образ не дотягивается до сектора `0x081E0000`: `readelf -lW` по LOAD-сегментам
  считает верх образа и сравнивает с ним; там лежат `DeviceSecrets` и
  `FlashConfig`. Ограничение стоит и в `board/STM32H743VI.ld`, проверка страхует его
  от случайной правки.
