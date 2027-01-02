# Архитектура Cogitor IoT SDK

**Языки / Languages:** **Русский** · [English](architecture.en.md)

Документ описывает структуру SDK, модель исполнения, протокольные отображения, опциональные адаптеры, нативный HTTP/1.1 extra, OTA-extra, WebSocket/SSE extra, LED-гирлянду, SPI-дисплей и сервис расширений (applets), конфигурацию Kconfig/CMake, подсистему моторов, файловые системы и блочные носители, платформенные порты и интеграцию netbridge. Все диаграммы выполнены в Mermaid.

## Содержание

1. [Назначение и инженерные инварианты](#1-назначение-и-инженерные-инварианты)
2. [Слои архитектуры](#2-слои-архитектуры)
3. [CMake-цели и параметры сборки](#3-cmake-цели-и-параметры-сборки)
4. [Модель исполнения](#4-модель-исполнения)
5. [Транспортно-независимый IoT-слой](#5-транспортно-независимый-iot-слой)
6. [Адаптеры совместимости](#6-адаптеры-совместимости)
7. [Нативный HTTP/1.1 extra](#7-нативный-http11-extra)
8. [OTA-обновление (опциональный extra)](#8-ota-обновление-опциональный-extra)
9. [WebSocket и SSE (опциональный extra)](#9-websocket-и-sse-опциональный-extra)
10. [LED-гирлянда и SPI-дисплей (опциональные extra)](#10-led-гирлянда-и-spi-дисплей-опциональные-extra)
11. [Подсистема моторов](#11-подсистема-моторов)
12. [Файловые системы и блочные носители](#12-файловые-системы-и-блочные-носители)
13. [Платформенные порты](#13-платформенные-порты)
14. [Интеграция netbridge](#14-интеграция-netbridge)
15. [Бюджет памяти](#15-бюджет-памяти)
16. [Безопасность](#16-безопасность)
17. [Тестирование и матрица сборок](#17-тестирование-и-матрица-сборок)

## 1. Назначение и инженерные инварианты

SDK предназначен для прошивок микроконтроллеров и Linux-устройств, которым нужен предсказуемый сетевой стек без динамического выделения памяти в горячем пути и без зависимости от стандартной библиотеки C++ в виде исключений, RTTI и потокобезопасной инициализации статиков.

| Инвариант | Реализация |
| --- | --- |
| Без исключений, RTTI и thread-safe statics | Флаги `-fno-exceptions -fno-rtti -fno-threadsafe-statics` для ядра, транспортов, моторов, адаптеров и встроенных портов |
| Без динамической памяти в ядре | `Result<T>`, `FixedString`, фиксированные массивы и буферы, ёмкости задаются макросами конфигурации |
| Единый поток исполнения | Владелец состояния — поток, который вызывает `Loop::run()` или `Loop::step()` |
| Потокобезопасная точка входа | `Loop::post()` — единственный способ передать работу из другого потока или ISR |
| Недорогие колбэки без захвата контекста | `cogitor::function_ref` принимает свободные функции и `cogitor::bind<&T::method>(obj)`; лямбды не используются |
| Явные ошибки | `Status` и `Result<T>` вместо исключений; ошибки не скрываются, а возвращаются вызывающему |
| Детерминированная проверка | Host-порт и `FakeStream`/`Fake*` HAL позволяют тестировать протоколы и сервисы без оборудования |

Основной сценарий использования: прикладной код собирает `Loop`, платформенные HAL-объекты, транспорт, `iot::Session`, сервисы `app::IotService` и `app::MotorService`, запускает их через `init()`/`start()` в порядке зависимостей и запускает `Loop`.

## 2. Слои архитектуры

```mermaid
flowchart TB
    subgraph Upper["Прикладной и интеграционный уровень"]
        Examples["examples/<br/>примеры netbridge"]
        Integrations["integrations/netbridge/<br/>STM32 · ESP32"]
        Adapters["adapters/<br/>AliCloud Alink · ThingsBoard<br/>опционально"]
        HTTP["http<br/>Client · Server · BodyReader<br/>опциональный extra"]
        OTA["ota<br/>Manifest · Updater · BlockDeviceTarget<br/>опциональный extra"]
        WS["ws · sse<br/>WebSocket RFC 6455 · text/event-stream<br/>опциональный extra"]
        GL["garland<br/>LedStripService · GarlandService · effects<br/>опциональный extra"]
        LCD["display<br/>Lcd · font8x8 · RGB565/Bayer<br/>опциональный extra"]
    end

    subgraph Service["Сервисный уровень"]
        App["app<br/>Service · IotService · MotorService · OtaService"]
    end

    subgraph Domain["Доменный и транспортный уровень"]
        IoT["iot<br/>Session · Transport · MqttTransport · CoapTransport"]
        Motor["motor<br/>PID · VelocityRamp · DC/Stepper/Servo"]
        FS["fs<br/>FileSystem · LittleFsVolume · SpiffsVolume · SdCardBlockDevice"]
    end

    subgraph Protocol["Протокольный уровень"]
        Proto["proto<br/>MQTT 5 client · CoAP codec/client"]
    end

    subgraph Contract["Контрактный уровень"]
        HAL["hal<br/>Stream · Datagram · Tls/DTLS · Storage · BlockDevice · Gpio · Uart · Spi · I2c · Pwm · Encoder · Sdio · System"]
    end

    subgraph Foundation["Базовый уровень"]
        Core["core<br/>Loop · Result · JSON · SHA-256 · StateMachine · function_ref · fixed containers"]
    end

    subgraph Platform["Платформенный уровень"]
        Ports["ports<br/>host · linux · stm32 · esp32"]
    end

    Examples --> Integrations
    Examples --> App
    Integrations --> App
    Adapters --> IoT
    App --> IoT
    App --> Motor
    HTTP --> HAL
    WS -.->|COGITOR_EXTRA_WS=ON| HTTP
    OTA --> HAL
    OTA -.->|COGITOR_EXTRA_HTTP=ON| HTTP
    GL -.->|COGITOR_EXTRA_GARLAND=ON| IoT
    GL -.->|COGITOR_EXTRA_GARLAND=ON| HAL
    LCD -.->|COGITOR_EXTRA_DISPLAY=ON| HAL
    IoT --> Proto
    IoT --> HAL
    Motor --> HAL
    FS --> HAL
    Proto --> HAL
    HAL --> Core
    Ports -.->|реализует контракты| HAL
    Ports -.->|поставляет loop_hooks| Core
```

| Слой | Ответственность | Ключевые файлы |
| --- | --- | --- |
| `core` | Кооперативный цикл событий, таймеры, подписки, JSON-чтение/запись, SHA-256, `Result`, `StateMachine`, фиксированные строки и очереди | `components/cogitor-core/include/cogitor/core/`, `components/cogitor-core/src/` |
| `hal` | Платформенные контракты для потоков, датаграмм, TLS/DTLS, хранилища, `BlockDevice`, GPIO/UART/SPI/I2C/PWM/Encoder/SDIO и системных функций | `components/cogitor-core/include/cogitor/hal/`, `ports/*/src/` |
| `proto` | Клиент MQTT 5 и клиент/кодек CoAP (Block1/Block2, Observe, ретрансмиссии) | `components/cogitor-mqtt/src/`, `components/cogitor-coap/src/` |
| `iot` | Транспортно-независимые каналы, `Session`, реализации `MqttTransport` и `CoapTransport` | `components/cogitor-core/include/cogitor/iot/`, `components/cogitor-iot/src/` |
| `http` | Опциональный нативный HTTP/1.1: заголовки, разбор сообщений, потоковые тела, keep-alive клиент и сервер | `components/cogitor-core/include/cogitor/http/`, `components/cogitor-http/src/` |
| `ota` | Опциональное OTA-обновление: манифест и URL, потоковый загрузчик, блочный target и синхронный updater с SHA-256 и прогрессом | `components/cogitor-core/include/cogitor/ota/`, `components/cogitor-ota/src/` |
| `ws`, `sse` | Опциональные WebSocket RFC 6455 (handshake, framing, клиент/сервер поверх HTTP upgrade) и SSE (`text/event-stream`: парсер, писатель, блокирующий клиент) | `components/cogitor-core/include/cogitor/ws/`, `components/cogitor-core/include/cogitor/sse/`, `components/cogitor-ws/src/ws/`, `components/cogitor-ws/src/sse/` |
| `extensions` | Опциональный extra: реестр расширений (applets), манифесты, persisted-конфигурация и RPC `extension` | `components/cogitor-core/include/cogitor/extensions/`, `components/cogitor-extensions/src/` |
| `garland` | Опциональная LED-гирлянда: эффекты, JSON-конфигурация, сервис лент с RPC и планировщик с окнами/авторежимом | `components/cogitor-core/include/cogitor/garland/`, `components/cogitor-garland/src/` |
| `display` | Опциональный SPI-дисплей: драйвер `Lcd` для GC9A01/ST7789, шрифт 8×8, RGB565/дизеринг, обёртка платы ESP32 | `components/cogitor-core/include/cogitor/display/`, `components/cogitor-display/src/`, `components/cogitor-esp32/include/cogitor/display/` |
| `motor` | Абстракция `Motor`, PID, ограничитель скорости, драйверы DC/шагового/сервопривода | `components/cogitor-core/include/cogitor/motor/`, `components/cogitor-motor/src/` |
| `fs` | Единый API файловой системы, тома LittleFS и SPIFFS, SD-драйвер поверх `hal::Sdio` | `components/cogitor-core/include/cogitor/fs/`, `components/cogitor-fs/src/` |
| `app` | Жизненный цикл сервисов, переподключение и служебные отчёты, RPC и телеметрия моторов | `components/cogitor-core/include/cogitor/app/`, `components/cogitor-app/src/` |
| `adapters` | Опциональное преобразование каналов сессии в топики AliCloud Alink и ThingsBoard | `components/cogitor-core/include/cogitor/adapters/`, `src/adapters/` |
| `ports` | Реализации HAL для host-тестов, Linux и STM32 (ESP32-порт — компонент `cogitor-esp32`) | `ports/`, `components/cogitor-esp32/` |
| `integrations` | Сетевая интеграция netbridge для STM32 и ESP32 | `integrations/netbridge/` |
| `tools` | `cogitor_flash_secure.py` — подпись и шифрованная прошивка app для платы ESP32 с Secure Boot | `tools/` |

## 3. CMake-цели и параметры сборки

```mermaid
flowchart LR
    Core["cogitor_core"]
    Hal["cogitor_hal<br/>INTERFACE"] --> Core
    Mqtt["cogitor_mqtt"] --> Hal
    Coap["cogitor_coap"] --> Hal
    Iot["cogitor_iot"] --> Hal
    Iot --> Mqtt
    Iot --> Coap
    Motor["cogitor_motor"] --> Hal
    Fs["cogitor_fs"] --> Hal
    Http["cogitor_http"] -.->|COGITOR_EXTRA_HTTP=ON| Hal
    Ota["cogitor_ota"] --> Hal
    Ota -.->|COGITOR_EXTRA_HTTP=ON| Http
    Ws["cogitor_ws"] -.->|COGITOR_EXTRA_WS=ON| Http
    Garland["cogitor_garland"] -.->|COGITOR_EXTRA_GARLAND=ON| Iot
    Display["cogitor_display"] -.->|COGITOR_EXTRA_DISPLAY=ON| Hal
    Lfs["cogitor_littlefs<br/>LFS_NO_MALLOC"] -.->|COGITOR_FS_LITTLEFS=ON| Fs
    Spiffs["cogitor_spiffs"] -.->|COGITOR_FS_SPIFFS=ON| Fs
    App["cogitor_app"] --> Iot
    App --> Motor
    Ali["cogitor_adapter_alicloud"] -.->|COGITOR_ADAPTER_ALICLOUD=ON| Iot
    Tb["cogitor_adapter_thingsboard"] -.->|COGITOR_ADAPTER_THINGSBOARD=ON| Iot
    Host["cogitor_port_host"] -.->|COGITOR_PORT_HOST=ON| Hal
    Linux["cogitor_port_linux"] -.->|CMAKE_SYSTEM_NAME=Linux| Hal
    Stm32["cogitor_port_stm32"] -.->|COGITOR_PORT_STM32=ON| Hal
    Nb["cogitor_netbridge_stm32"] --> App
    Nb --> Stm32
```

| Параметр CMake | По умолчанию | Назначение |
| --- | --- | --- |
| `COGITOR_BUILD_TESTS` | `ON` | Сборка host-тестов и проверок самодостаточности заголовков |
| `COGITOR_PORT_HOST` | `ON` | Детерминированный host-порт для тестов и эмуляции |
| `COGITOR_PORT_STM32` | `OFF` | Кросс-сборка порта STM32 |
| `COGITOR_PREFER_PSRAM` | `OFF` | Предпочитать PSRAM/внешнюю RAM для opt-in аллокаций (`MemPlace::PreferPsram`) при её наличии; на ESP32 дублируется Kconfig-опцией `CONFIG_COGITOR_PREFER_PSRAM` |
| `COGITOR_STM32_PSRAM_BSS` | `OFF` | На STM32 раскрывать `COGITOR_PSRAM_BSS` в атрибут секции `.psram` (карта и обнуление секции — в линкер-скрипте и стартапе приложения) |
| `COGITOR_STM32_MCU` | `H743` | Семейство STM32 для кросс-сборки (`H743` или `F407`) |
| `COGITOR_STM32_CMSIS_INCLUDE_DIRS` | пусто | Каталоги с CMSIS-заголовком устройства (`stm32h743xx.h` / `stm32f4xx.h`); обязателен для `ports/stm32` |
| `COGITOR_STM32_FREERTOS` | `OFF` | Тики и нотификации ядра FreeRTOS для хуков `Loop` |
| `COGITOR_FREERTOS_INCLUDE_DIRS` | пусто | Каталоги FreeRTOS: include ядра плюс `portable/<порт>`; обязателен при `COGITOR_STM32_FREERTOS=ON` |
| `COGITOR_STM32_LWIP_SOCKETS` | `OFF` | Сокетные `TcpStream`/`UdpDatagram` lwIP и `hal::net_up`/`net_ip` на STM32 |
| `COGITOR_STM32_LWIP_INCLUDE_DIRS` | пусто | Каталоги lwIP (include ядра, `arch`, `lwipopts.h`); обязательны при `COGITOR_STM32_LWIP_SOCKETS=ON` |
| `COGITOR_STM32_DTLS` | `OFF` | mbedTLS DTLS-PSK датаграммы на STM32 |
| `COGITOR_STM32_TLS` | `OFF` | mbedTLS TLS 1.2 клиентский поток (`hal::mbedtls::TlsStream`) на STM32 |
| `COGITOR_ENABLE_DTLS` | `OFF` | Включение DTLS-PSK через mbedTLS в host/Linux портах |
| `COGITOR_ADAPTER_ALICLOUD` | `OFF` | Сборка адаптера Alink |
| `COGITOR_ADAPTER_THINGSBOARD` | `OFF` | Сборка адаптера ThingsBoard |
| `COGITOR_EXTRA_HTTP` | `ON` | Сборка опционального нативного HTTP/1.1 клиента и сервера (`cogitor_http`) |
| `COGITOR_EXTRA_WS` | `ON` | Сборка опционального WebSocket/SSE extra (`cogitor_ws`); требует `COGITOR_EXTRA_HTTP=ON`, иначе конфигурация завершается ошибкой |
| `COGITOR_EXTRA_GARLAND` | `OFF` | Сборка LED-гирлянды (`cogitor_garland`): сервис лент, эффекты, JSON-конфигурация и планировщик |
| `COGITOR_EXTRA_EXTENSIONS` | `ON` | Сборка сервиса расширений (`cogitor_extensions`): RPC `extension`, манифесты и конфигурация applets |
| `COGITOR_EXTRA_DISPLAY` | `OFF` | Сборка SPI-дисплея (`cogitor_display`): `Lcd`, шрифт и типы RGB565 |
| `COGITOR_DISPLAY_CONTROLLER_GC9A01` | `ON` | Выбор контроллера GC9A01 (ровно один из двух контроллеров при `COGITOR_EXTRA_DISPLAY=ON`) |
| `COGITOR_DISPLAY_CONTROLLER_ST7789` | `OFF` | Выбор контроллера ST7789; при одновременном включении с GC9A01 конфигурация завершается ошибкой |
| `COGITOR_DISPLAY_PIN_SCK` / `MOSI` / `DC` / `CS` / `RST` / `BLK` | пусто | Пины дисплея (пусто = значение по умолчанию контроллера: GC9A01 12/11/8/10/9/-1, ST7789 14/15/10/13/16/21) |
| `COGITOR_DISPLAY_WIDTH` / `HEIGHT` | `240` / `240` | Размер панели в пикселях |
| `COGITOR_DISPLAY_X_OFFSET` / `Y_OFFSET` | `0` / `0` | Адресные смещения окна панели |
| `COGITOR_DISPLAY_SPI_HOST` | `2` | Идентификатор SPI-хоста ESP-IDF (`0=SPI1`, `1=SPI2`, `2=SPI3`) |
| `COGITOR_DISPLAY_SPI_MHZ` / `SPI_MODE` | пусто | Частота и режим SPI (пусто = 20 МГц/режим 0 для GC9A01, 40 МГц/режим 3 для ST7789) |
| `COGITOR_DISPLAY_INVERT` / `BGR` | пусто | Инверсия цветов и порядок BGR (пусто = включено; BGR по умолчанию для GC9A01) |
| `COGITOR_DISPLAY_CHUNK_PIXELS` | `64` | Размер буфера пакетной передачи пикселей (2 байта на пиксель в статическом буфере `Lcd`) |
| `COGITOR_WS_MAX_MESSAGE` | `1024` | Максимальный размер собираемого WebSocket-сообщения, байт |
| `COGITOR_WS_CLOSE_REASON_MAX` | `123` | Максимальная длина reason в close-кадре (не более 123), байт |
| `COGITOR_SSE_LINE_MAX` | `768` | Максимальная длина входной строки SSE, байт |
| `COGITOR_SSE_EVENT_MAX` | `64` | Максимальная длина имени события SSE, байт |
| `COGITOR_SSE_DATA_MAX` | `512` | Максимальный размер data события SSE с учётом переводов строк, байт |
| `COGITOR_SSE_ID_MAX` | `128` | Максимальная длина last-event-id SSE, байт |
| `COGITOR_OTA_VERSION_MAX` | `32` | Максимальная длина версии в манифесте OTA, байт |
| `COGITOR_OTA_MODULE_MAX` | `16` | Максимальная длина имени модуля OTA, байт |
| `COGITOR_OTA_URL_MAX` | `512` | Максимальная длина URL прошивки в манифесте, байт |
| `COGITOR_OTA_SHA256_MAX` | `64` | Длина SHA-256 в hex; должна быть равна 64 |
| `COGITOR_FS_LITTLEFS` | `OFF` | Сборка бэкенда LittleFS (`LittleFsVolume`) |
| `COGITOR_LITTLEFS_DIR` | пусто | Каталог исходников littlefs с `lfs.c` и `lfs_util.c`; обязателен при `COGITOR_FS_LITTLEFS=ON` |
| `COGITOR_FS_SPIFFS` | `OFF` | Сборка бэкенда SPIFFS (`SpiffsVolume`) |
| `COGITOR_SPIFFS_DIR` | пусто | Каталог исходников SPIFFS с `spiffs_nucleus.c`; обязателен при `COGITOR_FS_SPIFFS=ON` |
| `COGITOR_FS_PATH_MAX` | `128` | Максимальная длина пути файловой системы с терминатором |
| `COGITOR_FS_MAX_OPEN_FILES` | `4` | Максимум одновременно открытых файлов на том |
| `COGITOR_NETBRIDGE_STM32` | `OFF` | Сборка CMake-цели интеграции netbridge для STM32 |
| `COGITOR_NETBRIDGE_DIR` | пусто | Путь к репозиторию netbridge; обязателен при включённой STM32-интеграции |
| `COGITOR_MBEDTLS_INCLUDE_DIRS` | пусто | Каталоги заголовков mbedTLS при `COGITOR_ENABLE_DTLS=ON`, `COGITOR_STM32_DTLS=ON` или `COGITOR_STM32_TLS=ON` |
| `COGITOR_MBEDTLS_LIBRARIES` | пусто | Библиотеки или цели mbedTLS для линковки; STM32-порт линкует их как `PUBLIC`, поэтому их compile definitions доходят и до источников порта |

Каталоги из последних строк таблицы (`COGITOR_LITTLEFS_DIR`, `COGITOR_SPIFFS_DIR`, `COGITOR_NETBRIDGE_DIR`, а в примерах ещё `COGITOR_FREERTOS_DIR`, `COGITOR_LWIP_DIR`, `COGITOR_MBEDTLS_DIR`, `COGITOR_STM32_CMSIS_INCLUDE_DIRS`) CMake не скачивает никогда: их приносит `tools/ci/deps.sh path <id>` из `deps.lock` — см. раздел 17.1.

Цели ядра статически связываются в предсказуемую цепочку: `cogitor_app` зависит от `cogitor_iot` (а тот от `cogitor_mqtt`, `cogitor_coap`, `cogitor_hal`), `cogitor_motor` и `cogitor_ota`; последний собирается всегда и отдельного переключателя не имеет. Адаптеры подключаются только при явном включении опций и линкуются с `cogitor_iot`; они не попадают в ядро приложения автоматически.

Цель `cogitor_http` (алиас `cogitor::http`) — независимый опциональный extra: она собирается при `COGITOR_EXTRA_HTTP=ON`, линкуется только с `cogitor::hal` и не входит в `cogitor_app`, `cogitor_iot` или адаптеры. HTTP-код не требует дополнительных зависимостей от платформы, поэтому цель одинаково собирается для host, Linux, STM32 и включается в ESP-IDF компонент опцией `COGITOR_EXTRA_HTTP`.

Цель `cogitor_ota` (алиас `cogitor::ota`) собирается всегда, линкуется с `cogitor::hal` и входит в `cogitor_app`. Её движок (`manifest`, `target`, `updater`) не зависит от HTTP; только при `COGITOR_EXTRA_HTTP=ON` в цель добавляется `components/cogitor-ota/src/http_downloader.cpp`, она линкуется с `cogitor::http` и публикует макрос `COGITOR_OTA_HAVE_HTTP=1`. Заголовок `cogitor/ota/ota.hpp` условно включает `http_downloader.hpp` по этому макросу. При той же опции в цель входят исходники `cogitor-http`, а `components/cogitor-app/src/ota_service.cpp` компилируется в составе `cogitor_app` независимо от неё: без HTTP остаётся канал `o/upd` с чужим `Downloader`, так что мост к сессии доступен приложениям без отдельного компонента.

Цель `cogitor_ws` (алиас `cogitor::ws`) собирается при `COGITOR_EXTRA_WS=ON`, линкуется с `cogitor::http` и не входит в ядро приложения. Она объединяет реализации `ws` (RFC 6455 handshake, framing, клиент и сервер поверх HTTP upgrade) и `sse` (`text/event-stream`: парсер, писатель, блокирующий клиент). При `COGITOR_EXTRA_WS=ON` и `COGITOR_EXTRA_HTTP=OFF` конфигурация CMake завершается фатальной ошибкой, поскольку upgrade-клиент и сервер используют `http::Client`/`http::Server`.

Цель `cogitor_garland` (алиас `cogitor::garland`) собирается при `COGITOR_EXTRA_GARLAND=ON`, линкуется с `cogitor::iot` (через него с `cogitor::hal` и `cogitor::app::Service`) и не входит в ядро приложения. В неё входят эффекты, JSON-конфигурация, `LedStripService` и `GarlandService`; платформенная реализация `hal::LedStrip` остаётся в порту. Цель `cogitor_display` (алиас `cogitor::display`) собирается при `COGITOR_EXTRA_DISPLAY=ON`, линкуется только с `cogitor::hal` и содержит драйвер `Lcd`, шрифт 8×8 и константные хелперы RGB565/дизеринга; обёртка `display::esp32::Esp32Lcd` живёт в ESP32-порту.

Для выбора компонентов и параметров не нужен внешний генератор конфигурации. В ESP-IDF используется штатный Kconfig из `components/cogitor-core/Kconfig.projbuild` (меню `Cogitor IoT SDK`) и `idf.py menuconfig`; на host/Linux/STM32 — обычные CMake-опции `COGITOR_*`, которые редактируются интерактивно через `ccmake`/`cmake-gui` и поставляются в виде пресетов `CMakePresets.json` (`host`, `host-garland`, `stm32-h743`, `stm32-f407`). Внешние пути (`COGITOR_SPIFFS_DIR`, `COGITOR_LITTLEFS_DIR`, `COGITOR_STM32_CMSIS_INCLUDE_DIRS`, `COGITOR_MBEDTLS_*`) остаются CMake-переменными и не входят в Kconfig.

Цель `cogitor_fs` собирается всегда (в неё входит платформенно-независимый `SdCardBlockDevice`) и зависит от `cogitor_hal`. Бэкенды `LittleFsVolume` и `SpiffsVolume` подключаются опциями `COGITOR_FS_LITTLEFS` и `COGITOR_FS_SPIFFS`: в этом случае к сборке добавляется язык C для исходников файловых систем, а макросы `COGITOR_FS_HAVE_LITTLEFS`/`COGITOR_FS_HAVE_SPIFFS` публикуются для потребителей. Внешние исходники не копируются в репозиторий, а пути к ним передаются через CMake-кэш.

Для ESP32 SDK оформлен как набор самодостаточных ESP-IDF-компонентов `components/cogitor-*` (`cogitor-core`, `cogitor-mqtt`, `cogitor-coap`, `cogitor-iot`, `cogitor-motor`, `cogitor-app`, `cogitor-fs`, `cogitor-http`, `cogitor-ota`, `cogitor-ws`, `cogitor-garland`, `cogitor-display`, `cogitor-extensions`, `cogitor-esp32`): у каждого компонента свои `src/`, `include/`, `CMakeLists.txt` и `idf_component.yml` без путей наружу. Новый ESP-IDF-проект подключает их через компонентный менеджер: записи `git:` + `path: components/cogitor-<имя>` в `main/idf_component.yml` (транзитивные зависимости разрешаются автоматически) либо, при локальной работе с checkout'ом SDK, через `EXTRA_COMPONENT_DIRS` с каталогом `components`; нужные компоненты перечисляются в `REQUIRES` или зависимостях манифеста. Порт `cogitor-esp32` задаёт `MBEDTLS_PSK_MAX_LEN=64` на реальных целях mbedTLS, а `components/cogitor-esp32/src/mbedtls_dtls.cpp` компилируется только при `CONFIG_MBEDTLS_KEY_EXCHANGE_PSK` и `CONFIG_MBEDTLS_SSL_PROTO_DTLS`; в ESP-IDF `CONFIG_MBEDTLS_PSK_MODES` только открывает меню настроек PSK и не определяет ни одного макроса mbedTLS, поэтому сам по себе DTLS-PSK включить не может. Параметры приходят из `CONFIG_COGITOR_*` (редактируются в `idf.py menuconfig`): `CONFIG_COGITOR_EXTRA_EXTENSIONS` (`ON`), `CONFIG_COGITOR_EXTRA_HTTP` (`ON`), `CONFIG_COGITOR_EXTRA_WS` (`ON`, требует HTTP), `CONFIG_COGITOR_EXTRA_GARLAND` (`OFF`, добавляет RMT-реализацию `led_strip.cpp`), `CONFIG_COGITOR_EXTRA_DISPLAY` (`OFF`, добавляет `esp32_lcd.cpp`), `CONFIG_COGITOR_FS_SPIFFS` (`ON`, путь `$ENV{IDF_PATH}/components/spiffs/spiffs/src` по умолчанию), `CONFIG_COGITOR_FS_LITTLEFS` (`OFF`), `CONFIG_COGITOR_PREFER_PSRAM` (`OFF`, зависит от `SPIRAM`) и `CONFIG_COGITOR_PSRAM_BSS` (`OFF`, зависит от `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`). `http_downloader.cpp` и `COGITOR_OTA_HAVE_HTTP=1` появляются при включённом HTTP, а OTA-движок, `ota_service.cpp` в `cogitor-app` и `esp_ota_target.cpp` в `cogitor-esp32` входят в компоненты всегда — своего Kconfig-переключателя у OTA нет. Готовый проект-пример — `examples/cogitor-iot-garland` (MQTTS к платформе, расширения `iot`/`led`/`garland`, ленты GPIO16/GPIO17, конфигурация из платформы).

## 4. Модель исполнения

### 4.1 Единственный поток и кооперативный цикл

`core::Loop` хранит таймеры, список подписчиков системных событий и очередь отложенных вызовов (`post`). Платформенный порт поставляет `Loop::Hooks`: монотонные часы, ожидание следующего события, пробуждение цикла и примитивы блокировки. На встроенных портах ожидание может блокироваться до ближайшего таймера или входящего события, а `post()` безопасно пробуждает цикл из другого потока или ISR.

```mermaid
sequenceDiagram
    autonumber
    participant Entry as Точка входа
    participant NB as Netbridge
    participant L as Loop
    participant IOS as IotService
    participant S as Session
    participant T as Transport
    participant P as MQTT / CoAP платформа

    Entry->>L: создание Loop(hal::loop_hooks())
    Entry->>NB: init() и start()
    Entry->>IOS: init() и start()
    IOS->>L: add_timer(poll 10 мс), subscribe(NetUp/NetDown)
    IOS->>S: start() при доступной сети
    S->>T: start()
    T->>P: MQTT CONNECT + SUBSCRIBE / CoAP open + Observe
    P-->>T: CONNACK + SUBACK / ответы
    T-->>S: on_connected()
    S-->>IOS: on_online()
    IOS->>S: log("online"), request_ntp()
    loop Каждый шаг Loop::run()
        L->>IOS: on_tick()
        IOS->>S: poll(0)
        S->>T: poll(0)
        T->>P: keepalive / приём входящих
        P-->>T: PINGRESP / PUBLISH / CoAP notify
        T-->>S: on_message(channel, payload)
        S-->>Entry: прикладные колбэки и RPC-обработчики
    end
```

Сервисы — обычные объекты композиции приложения, без реестра и service locator: прикладной код собирает их в порядке зависимостей, вызывает `init()` и `start()` в этом же порядке и `stop()` в обратном. Общий контракт задаёт базовый `app::Service` (`name()`, `init()`, `start()`, `stop()`, `healthy()`), а `init()`/`start()` идемпотентны у всех сервисов SDK. Зависимости выражаются типом в конструкторе (netbridge получает `iot::Session`), поэтому граф ацикличен по построению: в netbridge-примерах порядок `Netbridge*` → `IotService` → `MetricsService`, в garland — `LedStripService` → `GarlandService` → `IotService` → `MetricsService` → `OtaService`.

### 4.2 Жизненный цикл подключения IotService

`app::IotService` связывает сетевые события, таймер цикла и `Session`:

- подписывается на `SystemEvent::NetUp` и `SystemEvent::NetDown`, а также периодически сверяет `net_up()` на случай пропущенного события;
- при старте и после восстановления сети инициирует `session.start()`;
- при неудачном старте применяет экспоненциальный backoff `retry_min_ms` → `retry_max_ms` (по умолчанию 1 с → 60 с);
- последний статус неудачной попытки остаётся в `last_connect_status()` (`Ok`, когда сессия поднялась) — счётчик `connect_failures` говорит «сколько раз», этот accessor — «почему»;
- после `on_online` отправляет лог `online` и запрашивает NTP (если задан `epoch_clock`);
- периодически отправляет метрики (по умолчанию раз в 60 с) и повторяет NTP-синхронизацию (по умолчанию раз в 10 минут);
- сохраняет и вызывает ранее установленные колбэки `Session` (`on_online`, `on_offline`, `on_ntp_response`, `on_attribute_update`, `on_attribute_response`).

```mermaid
stateDiagram-v2
    [*] --> Stopped
    Stopped --> WaitingNet: start, сеть недоступна
    Stopped --> Connecting: start, сеть доступна
    WaitingNet --> Connecting: NetUp
    Connecting --> TransportActive: session.start = Ok
    Connecting --> RetryWait: session.start != Ok
    RetryWait --> Connecting: истёк интервал backoff
    TransportActive --> WaitingNet: NetDown и session.stop
    TransportActive --> Stopped: stop
    WaitingNet --> Stopped: stop
    RetryWait --> Stopped: stop
    Connecting --> Stopped: stop
```

Состояние `TransportActive` означает, что `Session` запущена, а транспорт отвечает за соединение. Внутри него сессия может быть онлайн или временно офлайн, пока транспорт выполняет собственное переподключение с backoff.

```mermaid
stateDiagram-v2
    [*] --> Disconnected
    Disconnected --> Online: CONNACK + SUBACK / CoAP open + Observe
    Online --> ReconnectWait: потеря связи, on_offline
    ReconnectWait --> Online: переподключение, on_connected
    Online --> [*]: stop
    ReconnectWait --> [*]: stop
```

### 4.3 Метрики устройства

`app::IotService` публикует метрики сессии (счётчики подключений, NTP, `uptimeMs`). Метрики самого устройства собирает отдельный сервис `app::MetricsService`: раз в период (по умолчанию 30 с) он формирует один телеметрийный кадр — `uptimeSeconds` плюс поля всех зарегистрированных источников `hal::MetricsSource`.

```cpp
class MetricsSource {
public:
    virtual ~MetricsSource() = default;
    /// Дописывает пары `"key":value` в уже открытый JSON-объект.
    /// false — в этом цикле источник ничего не добавил.
    virtual bool write(JsonWriter& out) noexcept = 0;
};
```

- Источники не владеются сервисом и должны переживать его; `add_source()` принимает не более `kMaxSources` (8), дальше возвращает `Status::Full`.
- Кадр собирается в статическом буфере `MetricsService::kJsonBytes` (640 байт) без аллокаций. Переполнение отменяет кадр целиком (`Status::NoMem`, `frames_dropped`) — частичный JSON в сеть не уходит.
- `interval_ms == 0` отключает таймер: кадры публикуются только через `report()`. Публикация идёт с QoS `AtMostOnce`.
- `MetricsServiceOptions::uptime` подменяет `hal::uptime_s()` (детерминированные тесты).
- Офлайн-сессия даёт `Status::Closed` и не увеличивает счётчики; ошибка отправки увеличивает `frames_dropped`.

Источники:

| Источник | Ключи |
| --- | --- |
| `hal::esp32::HeapMetrics` | `freeHeap`, `minFreeHeap`, `largestFreeBlock` (куча `MALLOC_CAP_8BIT`); `freeDram`, `minFreeDram`, `largestFreeDramBlock`, `totalDram` (`MALLOC_CAP_INTERNAL\|MALLOC_CAP_8BIT`); `freePsram`, `minFreePsram` (`MALLOC_CAP_SPIRAM`) |
| `hal::esp32::WifiSta` | `wifiConnected`; при ассоциации — `wifiRssi`, `wifiChannel`, `wifiSsid`; `wifiIp` при наличии адреса |
| `app::NetbridgeMetrics` | `linkReady`, `linkBaud`; при ассоциации моста — `wifiRssiDbm`, `wifiChannel`, `wifiSsid`; из ответа `Stats` — `bridgeHeapFree`, `bridgeHeapMin`, `linkCrcErrors`, `linkOversize`, `linkRxFrames` |

`NetbridgeMetrics` не публикует `linkTxFrames`: хост-интерфейс netlink не отдаёт счётчик отправленных кадров.

## 5. Транспортно-независимый IoT-слой

### 5.1 Session и Transport

`iot::Session` — единственная точка, через которую прикладные сервисы общаются с платформой. Она не знает, используется MQTT или CoAP: протокольные различия инкапсулированы в `iot::Transport`.

```mermaid
classDiagram
    class Transport {
        <<interface>>
        +start() Status
        +stop() void
        +connected() bool
        +send() Status
        +poll() void
        +on_connected
        +on_disconnected
        +on_message
    }

    class Session {
        +start() Status
        +stop() void
        +poll() void
        +online() bool
        +telemetry() Status
        +attribute_report() Status
        +event() Status
        +log() Status
        +respond_rpc() Status
        +request_attributes() Status
        +request_ntp() Status
        +register_rpc() Status
    }

    class MqttTransport
    class CoapTransport
    class AlinkTransport
    class ThingsBoardTransport
    class MqttClient
    class CoapClient

    Session --> Transport : использует
    Transport <|-- MqttTransport
    Transport <|-- CoapTransport
    Transport <|-- AlinkTransport
    Transport <|-- ThingsBoardTransport
    MqttTransport --> MqttClient
    AlinkTransport --> MqttClient
    ThingsBoardTransport --> MqttClient
    CoapTransport --> CoapClient
```

`Session` принимает `DeviceConfig` (хост, порт, product, device, access token) и `hal::Storage`. Она хранит фиксированную таблицу RPC-методов, буферы JSON и ответов, ведёт последовательность идентификаторов запросов и преобразует входящие сообщения в колбэки и вызовы RPC-обработчиков.

### 5.2 Каналы и пути Cogitor IoT v1

Единая таблица `channelPath()` определяет суффикс пути для каждого канала. Из неё строятся короткие MQTT-топики и CoAP-ресурсы.

**Uplink-каналы (устройство → платформа):**

| Канал | Назначение | `channelPath()` | MQTT Short | MQTT Full (`iot/v1/<product>/<device>/up/…`) | CoAP |
| --- | --- | --- | --- | --- | --- |
| `Status` | Статус/сердцебиение | `s` | `v1/me/s` | `status` | `POST /v1/s` |
| `Telemetry` | Телеметрия | `t` | `v1/me/t` | `telemetry/data` | `POST /v1/t` |
| `Events` | События | `e` | `v1/me/e` | `events/post` | `POST /v1/e` |
| `AttrReport` | Отчёт об атрибутах | `a` | `v1/me/a` | `attributes/report` | `POST /v1/a` |
| `AttrRequest` | Запрос атрибутов | `a/req` | `v1/me/a/req` | `attributes/request` | `GET /v1/a` |
| `RpcResponse` | Ответ на RPC | `r/res` | `v1/me/r/res` | `rpc/response` | `POST /v1/r/res` |
| `RpcClientRequest` | RPC-запрос устройству | `r/creq` | `v1/me/r/creq` | `rpc/request` | `POST /v1/r/creq` |
| `NtpRequest` | Запрос времени | `n/req` | `v1/me/n/req` | `ntp/request` | `POST /v1/ntp` |
| `OtaVersion` | Версия прошивки | `o/ver` | `v1/me/o/ver` | `ota/version` | `POST /v1/o/ver` |
| `OtaQuery` | Запрос OTA | `o/q` | `v1/me/o/q` | `ota/query` | `POST /v1/o/q` |
| `OtaProgress` | Прогресс OTA | `o/p` | `v1/me/o/p` | `ota/progress` | `POST /v1/o/prog` |
| `Logs` | Логи | `l` | `v1/me/l` | `logs/report` | `POST /v1/l` |

Для CoAP большинство uplink-каналов отправляется методом `POST` на `v1/<channelPath>`; исключения — `NtpRequest` (`v1/ntp`), `OtaProgress` (`v1/o/prog`) и `AttrRequest` (`GET v1/a`).

**Downlink-каналы (платформа → устройство):**

| Канал | Назначение | MQTT Short / legacy | MQTT Full tail | CoAP |
| --- | --- | --- | --- | --- |
| `AttrResponse` | Ответ с атрибутами | `a/res` | `attributes/response` | Ответ на `GET /v1/a` (tag `AttrResponse`), ресурс `v1/a/res` |
| `AttrUpdate` | Обновление атрибутов | `a/upd` | `attributes/update` | Observe `v1/a/upd` |
| `RpcRequest` | Входящий RPC | `r/req` | `rpc/request` | Observe `v1/r/cmd` |
| `RpcClientResponse` | Ответ на RPC устройства | `r/cres` | `rpc/response` | Не оформлен как Observe |
| `NtpResponse` | Ответ времени | `n/res` | `ntp/response` | Ответ на `POST /v1/ntp` (tag `NtpResponse`), ресурс `v1/n/res` |
| `OtaUpdate` | Задание OTA | `o/upd` | `ota/update` | Observe `v1/o/upd` |
| `OtaCancel` | Отмена OTA | `o/can` | `ota/cancel` | Не оформлен как Observe |

Особенности MQTT-транспорта:

- Short-режим публикует `v1/me/<suffix>` и подписывается на `v1/me/a/res`, `v1/me/a/upd`, `v1/me/r/req`, `v1/me/r/cres`, `v1/me/n/res`, `v1/me/o/upd`, `v1/me/o/can`; классификатор также принимает legacy-префикс `v1/<suffix>`.
- Full-режим публикует `iot/v1/<product>/<device>/up/<tail>` и подписывается на `iot/v1/<product>/<device>/down/#`; входящие сообщения фильтруются по совпадению product и device из топика.
- В MQTT CONNECT используются `client_id` и `username` вида `<product>.<device>`, пароль — access token, а retained LWT публикуется в status-топик с полезной нагрузкой `{"online":false,"ts":0,"reason":"lwt"}` (QoS 1).
- Для QoS 2 SDK возвращает ошибку/не поддерживает его: транспорт работает с QoS 0 и 1; `QoS::AtMostOnce` отображается в QoS 0, остальные значения — в QoS 1.

Особенности CoAP-транспорта:

- Observe оформляется на три ресурса: `v1/r/cmd` (`RpcRequest`), `v1/a/upd` (`AttrUpdate`) и `v1/o/upd` (`OtaUpdate`).
- Uplink-запросы сопоставляются с ответами по CoAP tag; `AttrResponse` и `NtpResponse` выделены отдельными тегами.
- Поддерживаются Block1/Block2 и ретрансмиссии; параметры задаются в `CoapTransportOptions` (`response_timeout_ms`, `separate_response_timeout_ms`, `retransmit_ms`, `max_retransmit`, `initial_block_szx`).
- Транспорт ограничивает число одновременно ожидающих запросов (`kOutboundQueueLimit = 24`), а ответы RPC отправляет как срочные (`urgent`).
- Каждые `keepalive_s` (по умолчанию 15 с) отправляется пустой CON (CoAP ping, RFC 8323): NAT-binding и DTLS-ассоциация протухают быстрее MQTT-подобного heartbeat, а на мёртвой ассоциации Observe-уведомления теряются молча.

### 5.3 Последовательность отправки uplink

```mermaid
sequenceDiagram
    autonumber
    participant App as Прикладной код или сервис
    participant S as Session
    participant T as Transport
    participant P as Платформа

    App->>S: telemetry(json, QoS::AtLeastOnce)
    S->>S: проверка и буферизация JSON
    S->>T: send(Channel::Telemetry, json, qos, retain=false)
    T->>T: построение топика или пути по channelPath()
    T->>P: MQTT PUBLISH / CoAP POST
    P-->>T: PUBACK / CoAP ACK
    T-->>S: Status::Ok
    S-->>App: Status::Ok
```

### 5.4 Последовательность обработки RPC и атрибутов

```mermaid
sequenceDiagram
    autonumber
    participant P as Платформа
    participant T as Transport
    participant S as Session
    participant H as RPC-обработчик
    participant App as Прикладной код

    P->>T: downlink r/req или Observe v1/r/cmd
    T->>T: классификация топика/ресурса в Channel::RpcRequest
    T-->>S: on_message(Channel::RpcRequest, json)
    S->>S: разбор id, method, params
    S->>H: handler(params_json, JsonWriter)
    H-->>S: код результата и данные ответа
    S->>T: send(Channel::RpcResponse, response_json)
    T->>P: uplink r/res или POST v1/r/res

    P->>T: downlink a/upd или Observe v1/a/upd
    T-->>S: on_message(Channel::AttrUpdate, json)
    S-->>App: on_attribute_update(json)
    App->>S: attribute_report({"<расширение>": <применённая конфигурация>})

    P->>T: downlink a/res или ответ на GET /v1/a
    T-->>S: on_message(Channel::AttrResponse, json)
    S->>S: извлечение id и полезной нагрузки
    S-->>App: on_attribute_response(id, json)
```

Для неизвестного RPC-метода `Session` формирует ответ с кодом `404`; ошибки и коды результата передаются платформе в стандартном JSON-ответе. Имена `rpc-list` и `rpc_list` зарезервированы: если приложение не зарегистрировало свой обработчик, `Session` отвечает `code 0` и массивом `{"method": "<имя>"}` в `data` в порядке регистрации — именно этот каталог читает консоль RPC платформы. Обработчик, зарегистрированный под именем `rpc-list`, перекрывает встроенный ответ и может добавить `description` и схему `params`; каталог, не поместившийся в `COGITOR_IOT_RESP_BUF`, возвращает `500`.

Два имени методов забирают сервисы, а не приложение, и оба не попадают в каталог, пока соответствующий сервис не настроен. `extensions::ExtensionService::start` регистрирует `extension` и отвечает на `list`, `status`, `transport.set`, `info`, `config-get`, `config-set`, `start`, `stop`, `restart`. Динамические действия платформы — `create`, `remove`, `install-*`, `source-*` — требуют хранилища пакетов, приёмника чанков и загрузчика ABI, чего в builtin-образе нет, поэтому они получают `501`, а не `404`: консоль сообщает о неподдерживаемом устройстве, а не о опечатке в имени расширения. `app::IotService::start` регистрирует `reboot` только когда задан `IotServiceOptions::reboot` (обычно это `hal::reboot`) и закрепляет имя один раз на объект, поэтому перезапуск сервиса не регистрирует его повторно; при пустой опции имя остаётся приложению. Вызов `reboot` пишет `{"delayMs":N}` и возвращает `code 0`, а сброс происходит на следующем шаге таймера: `N` — это `delayMs` из вызова либо `IotServiceOptions::reboot_delay_ms`, если поля нет; отрицательное значение означает «немедленно», а результат ограничен `3600000` мс. Именно эта пауза и успевает отправить ответ — чип, который уже выключается, не досылает сокет, на котором ответил. Обещанный сброс обслуживается до проверок линии на том же шаге, поэтому упавшая за это время сеть его не отменяет, а вот `stop()` отменяет; вызов, пришедший остановки сервису, отвечает `500`.

Каждая карточка в `list` и `info` несёт `canStart` и `canStop` — есть ли у прошивки действительно `ops.start` / `ops.stop`, — рядом с `role`, и `reported.apps` повторяет те же поля для офлайн-вида. Консоль показывает глагол жизненного цикла только когда флаг говорит, что устройство на него отвечает: карточка дисплея или голосового детектора остаётся без Stop вместо `500` по нажатию; отсутствие флага значит false, а не true, поэтому старая прошивка просто теряет кнопки. `restart` требует обоих глаголов, а остальные ограничения Stop — активный транспорт, роль `core`, зависимые расширения — остаются отключёнными, но видимыми контролами с причиной: такие состояния меняются без перепрошивки.

Desired-атрибуты приходят плоским JSON-объектом. `extensions::ExtensionService::on_attribute_update` берёт те ключи, которые совпадают с именем зарегистрированного расширения с `set_config`, и прогоняет значение по тому же пути, что и RPC `config-set` (частичное обновление конфигурации), после чего отдаёт фактическую конфигурацию в reported — в том числе когда запись отклонена, чтобы расхождение desired/reported осталось видно. Остальные ключи расширения не читают — они остаются приложению.

Управление сессией — одна встроенная карточка `iot`, и описывает её сам `app::IotService`: `iot_extension()` отдаёт `extensions::ExtensionDef` с манифестом и указателями на методы сервиса, а приложение передаёт его `extensions::ExtensionService::add()`, добавив только зависимости. `ExtensionDef` и `ExtensionOps` объявлены в заголовке cogitor-core, поэтому модулю iot не нужна новая зависимость сборки. Имя `iot` для платформы значимо: `iot_extension()` объявляет `role: "core"` и не даёт карточке `ops.stop`, поэтому консоль видит в ней карточку ядра, у которой Stop и Restart не существуют — разорвав сессию, она потеряла бы и дорогу обратно. Значит элементы управления — свойства, а не кнопки жизненного цикла: `logs` открывает и закрывает публикацию, `level` двигает порог (`trace`, `debug`, `info`, `warn`, `crit`; `error` и `fatal` принимаются как платформенный `crit`, регистр значения не важен), `sync` — мгновенный триггер: запись `true` отправляет один NTP-запрос, а читается обратно как `false`, чтобы следующее сохранение снова его взвело, а не застало уже включённым. `running` карточки — это сама линия (`online()`), а `start` остаётся способом восстановления: поднять сервис, если его останавливали, либо забыть о бэк-оффе неудачных попыток и соединиться сейчас. Запись проверяется целиком до применения: без единого знакомого ключа или с испорченным значением она получает `InvalidArg`, RPC отвечает `400`, а вентиль и порог остаются прежними — в том числе при `{"logs":false,"level":"nope"}`, где одно верное поле не должно протаскивать неверное. Синхронизацию, которую линия не может вывезти (нет сессии, нет `epoch_clock`, запрос уже в полёте), сервис отвергает через `Unsupported`: у ответа RPC нет места для объяснения, и отказ — единственный способ сказать оператору, что времени он не получил. Лог, не прошедший затвор, отвечает `Status::Ok` и ничего не публикует: вызывающему не нужно различать «не нужно» и «не удалось отправить».

Цикл карточки заодно снимает вопрос о сохранении desired-состояния: `start` перечитывает и вентиль, и порог из `opts_`, поэтому перезагрузка возвращает устройство к собранным значениям по умолчанию. Вычитка desired при подключении больше не нужна — вместе с ней исчезли лишний кадр `a/req`, гонка логов `online` с не приехавшей вычиткой и случай «сохранённое „выключено“ не пушится вовсе». Для платформы узел описывает себя через `reported.apps`, куда карточка попадает как `{"iot":{"kind":"builtin","role":"core","state":"running","version":"1.0.0","ram":0,"canStart":true,"canStop":false}}`: вкладка Extensions перечисляет расширения живым `extension/list`, а этот отчёт остаётся запасным вариантом для офлайн-узла. Конфигурация расширений не хранится между перезагрузками — в builtin-образе нет ни хранилища пакетов, ни desired-пуша для них; состояние затвора определяется собранными значениями по умолчанию и тем, что платформа сделала с карточкой после подключения. Механизм desired-атрибутов из предыдущего абзаца при этом остаётся: им пользуются приложения, чьи расширения действительно хранят конфигурацию.

Карточки привода и движка описывают сами сервисы: `garland::LedStripService::extension_def()` отдаёт карточку `led`, `garland::GarlandService::extension_def()` — карточку `garland` с `dependsOn: "led"`; приложению остаётся вызвать `add()`. Манифест `led` — панель одной ленты (abi 2): `gpio` (0..48), `attached` (единственное поле-состояние: device сообщает, жива ли лента на этом пине, а сохранение чекбокса ничего не просит), `count` (1..256), `brightness` (0..255), `color` в форме `RRGGBB` и мгновенный `action` из `none`/`attach`/`detach`/`fill`/`clear`. Прежнее поле `exports` со списком RPC ушло — оно ничего не управляло. Вычитка говорит про настоящую ленту: длина и яркость берутся из записи, которую держит сервис, поэтому то, что сделали `led_attach` и `set_led`, тоже видно в форме, а `attached` говорит, есть ли на этом пине лента; `color` — последняя выданная краска, а `action` всегда читается как `none`. Запись проверяется целиком до применения: испорченное число, цвет не из шести цифр, неизвестный глагол или ни одного знакомого ключа дают `InvalidArg`, и не двигаются ни курсор панели, ни лента. Дальше глагол выполняется тем же API, чем и RPC: `attach` пересобирает ленту с запрошенной яркостью и сразу красит её в `color`, `fill`, `clear` и `detach` работают только по прикреплённой ленте и иначе отвечают `Unsupported` — это ошибка ввода, а не отказ устройства; пин, который отвергает порт, — `InvalidArg`. `color` без глагола перекрашивает прикреплённую ленту: поле, которое ничего не делает, было бы декорацией. `start`/`stop` — жизненный цикл сервиса, а не перерисовка: остановка снимает все ленты, и `running` становится ложным. Карточка `garland` отдаёт конфигурацию движка как есть — `garland::write_config` на вычитке и `garland::set_config` с сохранением в `hal::Storage` на записи, — поэтому массив лент, режим, эффект, интервалы, яркость, часовой пояс и оба окна правятся формой; неизвестный эффект — не ошибка, а `off` (белый список), так что карточка не способна оставить ленту в неизвестном состоянии.

## 6. Адаптеры совместимости

Адаптеры — отдельные статические библиотеки, не входящие в ядро. Они реализуют тот же `iot::Transport`, поэтому `Session`, `IotService` и прикладные сервисы не меняются при переходе на AliCloud Alink или ThingsBoard.

```mermaid
flowchart LR
    App["app::IotService и прикладной код"] --> S["iot::Session"]
    S --> T["iot::Transport"]
    T --> MQ["iot::MqttTransport"]
    T --> CO["iot::CoapTransport"]
    T --> AL["adapter::alicloud::AlinkTransport"]
    T --> TB["adapter::thingsboard::ThingsBoardTransport"]
    MQ --> MC["proto::mqtt::Client"]
    AL --> MC
    TB --> MC
    CO --> CC["proto::coap::Client"]
```

| Возможность | Cogitor MQTT | Cogitor CoAP | AliCloud Alink | ThingsBoard |
| --- | --- | --- | --- | --- |
| Telemetry | `t` | `POST /v1/t` | `/sys/<pk>/<dn>/thing/event/property/post` | `v1/devices/me/telemetry` или `v2/t` |
| AttrReport | `a` | `POST /v1/a` | тот же property post | `v1/devices/me/attributes` или `v2/a` |
| AttrRequest | `a/req` | `GET /v1/a` | `/sys/<pk>/<dn>/thing/property/desired/get` и `delete` | `v1/devices/me/attributes/request/<id>` или `v2/a/req/<id>` |
| AttrUpdate | `a/upd` | Observe `v1/a/upd` | `/sys/<pk>/<dn>/thing/service/property/set` | `v1/devices/me/attributes` или `v2/a` |
| AttrResponse | `a/res` | ответ по tag | `/sys/<pk>/<dn>/thing/property/desired/get_reply` и `delete_reply` | `v1/devices/me/attributes/response/<id>` или `v2/a/res/<id>` |
| RPC request/response | `r/req` / `r/res` | Observe `v1/r/cmd` / `POST v1/r/res` | `/sys/<pk>/<dn>/thing/service/<method>` / `.../_reply` и `property/set_reply` | `v1/devices/me/rpc/request/<id>` / `response/<id>` или `v2/r/...` |
| Events | `e` | `POST /v1/e` | `/sys/<pk>/<dn>/thing/event/<type>/post` | Не поддерживается |
| Logs | `l` | `POST /v1/l` | `/sys/<pk>/<dn>/thing/log/post` | Не поддерживается |
| NTP | `n/req` / `n/res` | `POST /v1/ntp` | `/ext/ntp/<pk>/<dn>/request` и `response` | Не поддерживается |
| OTA | `o/*` | `/v1/o/*`, Observe `v1/o/upd` | `/ota/device/inform/...`, `/ota/device/progress/...`, `/ota/device/upgrade/...`, `/sys/.../thing/ota/firmware/get` | Не поддерживается |

Детали адаптера AliCloud:

- `AlinkTransport` использует `proto::mqtt::Client` и преобразует внутренний JSON в формат Alink: property post с `id`, `params`, `version`; события — с `type`, `data`, `ts`; логи — с `utcTime`, `logLevel`, `module`, `logContent`; RPC-ответы — с привязкой к методу через таблицу последних входящих запросов.
- Входящий `/sys/.../thing/service/property/set` классифицируется как `AttrUpdate` и преобразуется в JSON атрибутов; остальные `thing/service/<method>` — как `RpcRequest`, ответ уходит в `thing/service/<method>/_reply`.
- Входящие desired-get/delete reply и NTP/OTA-сообщения декодируются в `AttrResponse`, `NtpResponse`, `OtaUpdate` или `OtaCancel` (по коду `1000` / `-1`).
- `AlinkTransport` подписывается на сервисные топики, desired-reply и property-set-reply.

Детали адаптера ThingsBoard:

- Поддерживаются два стиля топиков: `TopicStyle::Standard` (`v1/devices/me/...`) и `TopicStyle::Short` (`v2/t`, `v2/a`, `v2/a/req/<id>`, `v2/a/res/<id>`, `v2/r/req/<id>`, `v2/r/res/<id>`).
- Входящие attributes (`v1/devices/me/attributes` / `v2/a`) трактуются как `AttrUpdate`; RPC-запросы преобразуются в `RpcRequest` с `id`, `method`, `params`, а ответы публикуются в `rpc/response/<id>` / `v2/r/res/<id>`.
- Входящий ответ атрибутов принимает как `client`/`reported`, так и `shared`/`desired` и нормализует к `{"id":...,"reported":...,"desired":...}`.
- `ThingsBoardTransport` работает только через MQTT-клиент; события, логи, NTP и OTA в нём не поддерживаются.

## 7. Нативный HTTP/1.1 extra

`http` — независимый опциональный слой поверх `hal::Stream`: он не зависит от `iot`, `proto`, `fs` или `app` и не владеет сетевыми сокетами. Клиент принимает уже создаваемый поток (`hal::Stream&`, включая `hal::TlsStream`), а сервер обслуживает принятое соединение через `Server::handle_connection(hal::Stream&)`; приём соединений остаётся задачей платформы.

```mermaid
flowchart LR
    subgraph ClientSide["Клиент"]
        AppC["Приложение"] --> Client["http::Client<br/>keep-alive · Host · Content-Length"]
        Client --> ConnC["http::Connection<br/>буфер приёма"]
        Client --> MsgC["Request / Response<br/>Headers · BodyReader"]
    end

    Stream["hal::Stream / hal::TlsStream"]
    ConnC <--> Stream

    subgraph ServerSide["Сервер"]
        Server["http::Server<br/>маршруты · лимиты"] --> Ctx["RequestContext<br/>read_body · send/begin_chunked · write"]
        Ctx --> ConnS["http::Connection"]
        Handlers["Обработчики"] --> Ctx
    end
    Stream <--> ConnS
```

| Компонент | Назначение |
| --- | --- |
| `Headers` | Таблица заголовков фиксированной ёмкости: имена и значения копируются во встроенный буфер, сравнение имён без учёта регистра, `set()` заменяет все одноимённые заголовки |
| `Connection` | Буферизованное чтение из `hal::Stream`: строка заголовка/статуса, точное чтение тела, запись с различением `Closed` и `IoError` |
| `Request`, `Response` | Разбор и сериализация стартовой строки и заголовков; `Request` хранит метод (включая `Other` с текстом), target, версию и query |
| `BodyReader` | Инкрементальный декодер тела: `Content-Length`, chunked (расширения и trailers), close-delimited ответы; лимит `max_body_bytes`; состояние ошибки и `drain()` |
| `Client` | HTTP/1.1-клиент с keep-alive, автоматическим фреймингом запроса и потоковой передачей ответа в `BodySink` |
| `Server`, `RequestContext` | Протокольный движок сервера с таблицей маршрутов, потоковым чтением тела и фиксированными/chunked ответами |

### 7.1 Клиент

- `ClientOptions` задаёт таймауты подключения и ввода-вывода, лимит размера тела ответа и разрешение keep-alive. `Client::request()` открывает или переиспользует поток, отправляет запрос, разбирает финальный заголовок ответа и передаёт тело в `BodySink` (или вычитывает и отбрасывает его, если sink не задан).
- Для HTTP/1.1 вызывающий обязан передать ровно один непустой `Host`; пустой/дублирующийся `Host` и некорректные method/target/version отклоняются до отправки. При смене хоста или порта соединение переоткрывается.
- Клиент сам управляет фреймингом: заголовки `Content-Length` и `Transfer-Encoding` от вызывающего запрещены (возвращается `InvalidArg`). `Content-Length` добавляется автоматически для непустого тела и для `POST`/`PUT`/`PATCH`, `Connection` формируется по версии и настройкам keep-alive.
- Промежуточные ответы `1xx` пропускаются (до четырёх подряд); в обычном `request()` ответ `101 Switching Protocols` возвращает `Unsupported`. Для протоколов обновления предусмотрен отдельный `Client::upgrade()`: он отправляет запрос с `Upgrade`/`Connection: upgrade` и пустым телом, принимает `101` без тела, сохраняет уже буферизованные после заголовка байты и оставляет поток открытым (`upgraded() == true`); последующие `request()` до `close()` возвращают `Busy`. Для `HEAD`, `1xx`, `204` и `304` тело не читается; для ответа без `Content-Length`/`Transfer-Encoding` тело читается до закрытия потока.
- Соединение остаётся пригодным для следующего запроса (`reusable() == true`) только если запрос и ответ допускают keep-alive, тело полностью прочитано и не было close-delimited. Любая ошибка валидации, таймаут, ошибка sink или обрыв потока закрывает соединение.

### 7.2 Сервер

`Server` хранит до `COGITOR_HTTP_MAX_ROUTES` маршрутов и сопоставляет путь точно, игнорируя query. Метод `Other` не имеет маршрутов и даёт `501 Not Implemented`; `HEAD` использует явный маршрут `HEAD`, а при его отсутствии — маршрут `GET` с подавлением тела ответа. Повторная регистрация пары метод+путь возвращает `AlreadyExists`, переполнение таблицы — `Full`.

```mermaid
sequenceDiagram
    autonumber
    participant C as http::Client
    participant S as http::Server
    participant H as Обработчик
    C->>S: POST /api/cmd HTTP/1.1 + Host + Content-Length
    S->>S: разбор заголовков, проверка Host и фрейминга
    S->>H: dispatch(RequestContext)
    loop Тело запроса
        H->>S: read_body()
        S-->>H: потоковые байты
    end
    H->>S: begin_chunked(200) · write() · finish()
    S-->>C: HTTP/1.1 200 OK + Transfer-Encoding: chunked
    C->>C: BodySink / drain, проверка завершения тела
    C->>S: следующий запрос на том же потоке
    S-->>C: ответ обработчика или 404 / 405 / 501
```

Автоматические ответы сервера:

| Ситуация | Ответ |
| --- | --- |
| Некорректная стартовая строка, заголовок, CRLF, версия, target или `Host` | `400 Bad Request` |
| Превышен лимит строки, target, числа заголовков или их суммарного размера | `431 Request Header Fields Too Large` |
| Некорректный или неподдерживаемый `Expect` (включая дубликат и HTTP/1.0) | `417 Expectation Failed` |
| Неизвестный метод (`Method::Other`) или неизвестный transfer coding | `501 Not Implemented` |
| Превышен `max_body_bytes` | `413 Payload Too Large` |
| Нет маршрута для пути | `404 Not Found` |
| Путь есть, но метод не зарегистрирован | `405 Method Not Allowed` с заголовком `Allow` |
| Обработчик не начал ответ при ошибке чтения тела или иной ошибке | `408 Request Timeout`, `413`, `400`, `501` или `500` по коду ошибки |

Особенности обработки:

- `Expect: 100-continue` (без учёта регистра, только HTTP/1.1) подтверждается промежуточным `HTTP/1.1 100 Continue\r\n\r\n` перед вызовом обработчика.
- Обработчик читает тело потоково через `RequestContext::read_body()` и может отбросить его `discard_body()`. Если к моменту начала ответа тело не дочитано или не отброшено, сервер принудительно закрывает соединение (`Connection: close`), чтобы не нарушить фрейминг следующего запроса.
- Ответ отправляется как фиксированный (`send()`, `begin_fixed()` + `write()` + `finish()`) или chunked (`begin_chunked()`). На HTTP/1.0 chunked-ответ преобразуется в close-delimited и требует закрытия соединения. Для `HEAD` и статусов `204`/`304` тело подавляется, при этом `Content-Length` для `HEAD` сохраняет описанный размер.
- Заголовки `Content-Length`, `Transfer-Encoding` и `Connection` зарезервированы за сервером: попытка передать их в `Headers` даёт `InvalidArg`. Код ответа должен быть в диапазоне `200..599`, reason и `Content-Type` проверяются на допустимые символы и длину. Исключение для Connection/Upgrade — `RequestContext::send_upgrade()`: он отправляет `101 Switching Protocols` с переданными заголовками (без `Content-Length`/`Transfer-Encoding`), помечает соединение переключённым и заставляет `Server` закрыть поток после возврата обработчика. Запись сверх `content_length` даёт `Full`, недозапись перед `finish()` — `InvalidArg`.
- По умолчанию HTTP/1.1-соединение переиспользуется; HTTP/1.0 — только при явном `Connection: keep-alive` и без close-delimited тела. Лимит запросов на соединение задаёт `max_requests_per_connection`; простой потока завершает обслуживание штатно, таймаут на частично полученных заголовках или теле даёт `408`.

### 7.3 Фрейминг и встраиваемые ограничения

- Разбор строгий: одна стартовая строка с одиночными пробелами, только CRLF, без obs-fold, допустимые токены методов и target, ограниченные размеры строк и заголовков. Дублирующиеся или конфликтующие `Content-Length`/`Transfer-Encoding` считаются ошибкой разбора, неизвестный transfer coding — `Unsupported`; размеры chunk и переполнения проверяются до чтения данных.
- Протокольные ошибки до маршрутизации отправляются с `Connection: close`; автоматические `404`/`405`/`501` сохраняют согласованный keep-alive, если запрос был корректен.
- HTTP-код использует только фиксированные буферы и массивы: без `std::string`, динамических контейнеров, исключений, RTTI и изменяемых статиков. Ёмкости задаются макросами `COGITOR_HTTP_*` (см. [Бюджет памяти](#15-бюджет-памяти)); цель `cogitor_http` собирается с теми же встроенными флагами, что и ядро.

## 8. OTA-обновление (опциональный extra)

`ota` — слой, всегда входящий в сборку: он реализует контракт Cogitor IoT OTA поверх `hal::BlockDevice` и абстрактного `Downloader`. Движок (`manifest`, `target`, `updater`) не зависит от HTTP и входит в цель `cogitor_ota`; HTTP-загрузчик `HttpDownloader` добавляется в неё только при `COGITOR_EXTRA_HTTP=ON` с публичным макросом `COGITOR_OTA_HAVE_HTTP=1`. Заголовок `cogitor/ota/ota.hpp` подключает все компоненты, включая `http_downloader.hpp` при наличии макроса. `esp32::EspOtaTarget` относится уже к порту ESP-IDF: она собирается в компоненте `cogitor-esp32` без дополнительных условий.

Связь с протоколом обеспечивает `iot::Session`: uplink-методы `ota_version()`, `ota_query()`, `ota_progress()` публикуют `o/ver`, `o/q`, `o/p`, а колбэки `on_ota_update` и `on_ota_cancel` принимают `o/upd` и `o/can`. Мост между ними — `app::OtaService`: он владеет этими колбэками, разбирает манифест в транспортном колбэке, устанавливает его позже в потоке цикла через `ota::Updater`, передаёт прогресс в `ota_progress()` и сообщает установленную версию через `ota_version()`.

```mermaid
flowchart TB
    subgraph Input["Вход OTA"]
        Update["Session::on_ota_update<br/>o/upd JSON"]
        Cancel["Session::on_ota_cancel<br/>o/can"]
        Progress["Session::ota_progress<br/>o/p"]
        Version["Session::ota_version<br/>o/ver"]
    end
    subgraph Bridge["cogitor_app"]
        Svc["app::OtaService<br/>очередь Loop · пропуск · отмена · отчёты"]
    end
    subgraph Engine["cogitor_ota"]
        Manifest["parse_manifest · parse_url<br/>Manifest · Url"]
        Updater["Updater<br/>прогресс · отмена · SHA-256"]
        Downloader["Downloader<br/>интерфейс"]
        HttpDl["HttpDownloader<br/>если COGITOR_EXTRA_HTTP"]
        Target["FirmwareTarget<br/>интерфейс"]
        BlockTarget["BlockDeviceTarget<br/>erase → program → sync"]
        EspTarget["esp32::EspOtaTarget<br/>esp_ota_write → set_boot_partition"]
    end
    Update --> Svc --> Manifest --> Updater
    Updater --> Downloader
    Downloader -.-> HttpDl
    HttpDl --> Http["http::Client"]
    Http --> Stream["hal::Stream / TlsStream"]
    Updater --> Target
    Target -.-> BlockTarget
    BlockTarget --> Dev["hal::BlockDevice"]
    Cancel -.-> Svc
    Svc --> Progress
    Svc --> Version
    Updater -.->|прогресс · опрос отмены| Svc
```

| Компонент | Назначение |
| --- | --- |
| `Manifest`, `Url`, `parse_manifest`, `parse_url` | Строгий разбор `o/upd` и URL прошивки в фиксированные структуры без динамической памяти |
| `is_valid_sha256_hex`, `sha256_matches` | Проверка 64-символьного hex и сравнение с `core::Sha256Digest` без учёта регистра |
| `Downloader`, `ChunkSink` | Абстракция потоковой загрузки: байты передаются в sink, при успехе возвращается заявленный `content_length` или `0` |
| `HttpDownloader` | `Downloader` поверх `http::Client`: GET, `Host` с IPv6-скобками и портом, только `200 OK`, без редиректов |
| `FirmwareTarget` | Контракт назначения образа: `begin(expected_size)`, `write(bytes)`, `finish()`, `abort()` |
| `BlockDeviceTarget` | Последовательная запись в выровненный регион `hal::BlockDevice`: стирание каждого затронутого блока перед первой записью, проверка размера и `sync()` |
| `esp32::EspOtaTarget` | `FirmwareTarget` поверх `esp_ota_*` в порту `cogitor-esp32`: слот выбирает IDF, коммит меняет загрузочный раздел |
| `Updater`, `UpdaterOptions` | Синхронный конвейер `parse → begin → download → checksum → finish` с прогрессом, отменой, лимитом образа и защитой от повторного входа |
| `app::OtaService` | Мост к сессии: владеет `on_ota_update`/`on_ota_cancel`, ставит установку в очередь `Loop`, передаёт прогресс, пропускает уже установленную версию, опрашивает `Session::poll(0)` ради отмены и сообщает установленную версию |

### 8.1 Манифест и URL

`parse_manifest()` принимает только JSON-объект и проверяет поля:

| Поле | Обязательность | Правила |
| --- | --- | --- |
| `version` | да | Непустая строка не длиннее `COGITOR_OTA_VERSION_MAX`; переполнение — `Full` |
| `module` | нет | По умолчанию `main`; пустая строка также означает `main`; переполнение — `Full` |
| `size` | нет | Неотрицательное целое; отсутствие или `0` означают неизвестный размер; отрицательное, дробное, строка или `null` — `ParseError` |
| `url` | да | Непустая строка, проверяемая `parse_url()`; ошибки URL и схема не `http`/`https` пробрасываются (`Unsupported` для схемы) |
| `sha256` | да | Ровно 64 hex-символа (регистр не важен); любое другое значение или длина — `ParseError` |
| `stream` | нет | Отсутствие или пустая строка — загрузка по URL; любое непустое значение (включая `mqtt`) — `Unsupported` |
| `force` | нет | Строгий JSON `true`/`false`, по умолчанию `false`; число, строка или `null` — `ParseError` |

Неизвестные поля игнорируются. Строковые значения декодируются экранированием JSON; неподдерживаемые escape-последовательности и управляющие символы (`< 0x20`, `0x7f`) в декодированном значении отклоняются как `ParseError`. `Manifest` и `Url` тривиально копируемы и хранятся целиком в фиксированных полях.

`parse_url()` поддерживает только `http://` и `https://` (схема без учёта регистра), порт по умолчанию `80`/`443`, явный порт `1..65535`, IPv4/домен и IPv6-литерал в скобках. Хост IPv6 хранится без скобок в `Url::host`, а `ipv6=true` сообщает загрузчику о необходимости добавить скобки в заголовок `Host`. Путь нормализуется: пустой путь становится `/`, target, начинающийся с `?`, получает ведущий `/`. Отклоняются пустой хост, userinfo (`@`), фрагмент (`#`), обратный слэш, пробелы, управляющие и не-ASCII символы, недопустимые символы хоста, несколько двоеточий вне IPv6-скобок, незакрытые/некорректные IPv6-скобки и некорректный порт. Переполнение ёмкостей хоста, target или общего URL даёт `Full`.

### 8.2 Target и загрузчик

`BlockDeviceTarget` принимает устройство, смещение и необязательный максимальный размер региона. В `begin(expected_size)` проверяется геометрия (`erase_size != 0`, ёмкость кратна размеру стирания, смещение и `max_size` выровнены и не выходят за устройство); известный ожидаемый размер больше региона отклоняется с `Full`. `write()` проверяет переполнение региона до любых операций стирания, затем стирает каждый блок, которого достигает запись, ровно один раз и программирует байты по текущей позиции. `finish()` при известном ожидаемом размере требует точного совпадения записанного объёма и вызывает `sync()`; при ошибке `sync()` цель остаётся активной, чтобы вызывающий мог выполнить `abort()`. `abort()` сбрасывает состояние ручки, но не стирает уже записанные блоки. Повторный `begin()` после `finish()`/`abort()` начинает образ заново, а `begin()` при активной цели возвращает `Busy`.

`HttpDownloader` создаёт GET-запрос через `http::Client`, формирует `Host` (для IPv6 в скобках; порт добавляется только если он отличается от порта по умолчанию) и передаёт тело ответа в `ChunkSink`. Принимается только `200 OK`: иные статусы, включая редиректы, дают `IoError`, а тело не-`200` ответа не передаётся в sink; сам код запоминается в `last_error().http_status`, потому что отказ виден именно на этом пути. После успешного завершения `content_length` берётся из заголовка `Content-Length` (или `0`, если длина не задана, например для chunked/close-delimited); при любой ошибке `content_length` сбрасывается в `0`. Ошибка sink прерывает запрос и закрывает соединение. Для HTTPS вызывающий передаёт настроенный `hal::TlsStream`; загрузчик не выполняет TLS самостоятельно.

```mermaid
sequenceDiagram
    autonumber
    participant App as Приложение / Updater
    participant U as ota::Updater
    participant D as Downloader
    participant T as FirmwareTarget
    App->>U: install(manifest_json, progress, cancel)
    U->>U: parse_manifest + проверка политики
    U-->>App: progress(module, 0, "Starting OTA download")
    U->>U: опрос отмены и лимита образа
    U->>T: begin(size)
    U->>D: fetch(url, ChunkSink, content_length)
    loop Каждый чанк
        D->>U: on_chunk(bytes)
        U->>U: отмена · размер · SHA-256
        U->>T: write(bytes)
        U-->>App: progress(module, 1..99, "Downloading firmware")
    end
    D-->>U: Status + content_length
    U->>U: проверка размеров и SHA-256
    U->>T: finish()
    U-->>App: progress(module, 101, "OTA complete")
```

### 8.3 Контракт Updater

`Updater::install()` синхронен и выполняется в вызывающем потоке. Порядок шагов:

1. Проверка занятости (`busy`): повторный вход во время установки возвращает `Outcome::Busy` и сообщает `ota busy` (шаг `-1`).
2. Разбор JSON (`install(json)`) или ручная проверка `Manifest`: непустая версия, валидный URL и корректный SHA-256. Ошибки дают `Outcome::InvalidManifest`; для сырого JSON модуль отчёта — `main`.
3. Отчёт `0` с описанием `Starting OTA download`; проверка отмены; при известном размере — проверка `UpdaterOptions::max_image_bytes`; `target.begin(size)`.
4. Загрузка через `Downloader`; каждый непустой чанк проверяет отмену, переполнение `max_image_bytes` и заявленного размера, пишет в target и обновляет SHA-256. Пустой чанк не пишется, но также опрашивает отмену.
5. После загрузки проверяются ошибки sink/загрузчика, отмена, несовпадение `size`, `content_length` и факт пустого образа (`empty image`), затем SHA-256 образа сравнивается с `sha256` манифеста.
6. Только после успешной проверки SHA-256 вызывается `target.finish()`, после чего отправляется шаг `101` (`OTA complete`). При любом сбое после `begin()` вызывается `target.abort()`.

Прогресс следует контракту `o/p`: `0` — старт, `1..99` — загрузка, `101` — завершение, отрицательные значения — ошибки. Промежуточные проценты вычисляются как `floor(100 * получено / size)` с ограничением сверху `99` и отправляются, когда значение не меньше предыдущего отчёта плюс `progress_step`; значение `progress_step` вне диапазона `1..99` нормализуется к `10`. При неизвестном размере (`size == 0`) отправляются только `0` и финальный шаг, а для контроля фактического объёма используются `content_length` и `max_image_bytes`.

| Ситуация | `Outcome` | Шаг | `desc` |
| --- | --- | --- | --- |
| Успешная проверка и `finish()` | `Completed` | `101` | `OTA complete` |
| Некорректный/неподдерживаемый манифест, невалидный URL или SHA | `InvalidManifest` | `-1` | `invalid OTA manifest` |
| Повторный вход при активной установке | `Busy` | `-1` | `ota busy` |
| Ошибка загрузчика, несовпадение размеров, пустой образ, превышение `max_image_bytes` | `DownloadFailed` | `-1` | `download failed: <причина>` / `size mismatch` / `empty image` / `image too large` |
| Несовпадение SHA-256 | `ChecksumFailed` | `-2` | `sha256 mismatch` |
| Ошибка `begin`, `write` или `finish` target | `FlashFailed` | `-3` | `flash begin failed` / `flash write failed` / `flash finish failed` |
| Отмена до старта, после `begin`, во время чанка или перед коммитом | `Cancelled` | `-4` | `cancelled` |

Отмена опрашивается callback-функцией `function_ref<bool()>` в точках: перед стартом, после `begin`, перед каждым чанком и после завершения загрузки перед проверкой/коммитом. Callback прогресса и отмены очищаются после завершения или ошибки, поэтому экземпляр `Updater` можно использовать повторно; при этом `busy` защищает от реентерабельного вызова из callback прогресса.

**Причина сбоя загрузки.** `download failed` никогда не отправляется голым: `Updater::describe_download()` дописывает к нему класс отказа, который собирает `Downloader::last_error()` (`ota::DownloadError` — `hal::OpenFailure` и HTTP-статус; дефолтная реализация возвращает пустую структуру, поэтому собственные загрузчики не ломаются). Приоритет такой: HTTP-статус (`HTTP 404`, `HTTP 503` — сервер ответил, значит различим устаревший URL и недоступный артефакт), затем класс соединения (`host not found`, `socket unavailable`, `connection refused`, `network unreachable`, `connect timeout`, `TLS certificate not trusted`, `TLS handshake failed`), затем `status_name(Status)` для всех кодов кроме `IoError`, который порты используют как запасной и повторять его нечего. Класс соединения определяет порт: `hal::Stream::open_failure()` по умолчанию возвращает `Unknown`; ESP32 различает DNS, сокет, connect и TLS по кодам esp-tls, `errno`/`SO_ERROR` и флагам проверки сертификата; host-порт — по кодам winsock (свой `connect_failure` для Windows) и POSIX `errno`, Linux-порт — по `errno` (`cogitor/hal/detail/link_errno.hpp`); STM32 остаётся на `Unknown`, как и потоки, которые не классифицируют отказ сами. Буфер описания — `FixedString<COGITOR_OTA_REASON_MAX>` (48 байт), без аллокаций; при переполнении уходит короткое `download failed`.

**Интеграция с платформой.** `Updater` не содержит загрузчика образа в исполняемую прошивку и не управляет переключением банков: `BlockDeviceTarget` пишет сырой регион `hal::BlockDevice` и сам по себе загрузочный слот не меняет. Не следует направлять его на раздел, из которого выполняется текущая прошивка, без поддержки переключения загрузчиком. Для собственного dual-bank bootloader платформа реализует `FirmwareTarget` поверх него; для ESP-IDF такая реализация уже есть в SDK — `ota::esp32::EspOtaTarget` (заголовок `cogitor/ota/esp_ota_target.hpp`, исходник в компоненте `cogitor-esp32` без дополнительных условий). `begin()` берёт следующий app-слот через `esp_ota_get_next_update_partition()` и отказывает `NotFound` на однослотовой таблице, `write()` — это `esp_ota_write()` с контролем переполнения слота, `finish()` — `esp_ota_end()` с проверкой точного объёма и `esp_ota_set_boot_partition()`, `abort()` — `esp_ota_abort()`. Слот выбирает IDF, а не вызывающий код, поэтому цель нельзя направить на текущий раздел; переключение применяется после перезагрузки, и без `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` образ считается удачным сразу. Поле `force` разбирается и сохраняется, но решение о применении принимает приложение — `app::OtaService` трактует его как «установить, даже если эта версия уже запущена».

**Ограничения исполнения.** `Updater` и `HttpDownloader` не используют кучу, исключения, RTTI и потоки; все буферы фиксированы (`COGITOR_OTA_*`, `COGITOR_HTTP_*`). `install()` блокирует вызывающий поток на время сетевых операций, поэтому его запускают из задачи `core::Loop` или отдельного рабочего контекста платформы, не допуская одновременного использования одного `Updater`/`FirmwareTarget` из двух мест. Отмена не прерывает блокирующее чтение сокета мгновенно: она проверяется по мере поступления чанков; таймауты чтения задаются `http::ClientOptions`.

### 8.4 Мост к сессии (`app::OtaService`)

`app::OtaService` — единственный потребитель OTA-канала в SDK: без него `o/upd` и `o/can` приходят в `Session` и игнорируются. Он собирается в `cogitor_app` всегда (компонент ESP-IDF `cogitor-app` держит исходник и требование `cogitor-ota` в базовом списке), принимает `Downloader`, `FirmwareTarget` и `OtaServiceOptions`, и запускается после `IotService`, чтобы останавливаться раньше закрытия сессии.

```mermaid
sequenceDiagram
    autonumber
    participant P as Platform
    participant S as iot::Session
    participant O as app::OtaService
    participant L as core::Loop
    participant U as ota::Updater

    P-->>S: o/upd (JSON манифеста)
    S->>O: on_ota_update(json)
    O->>O: parse_manifest (ошибка → шаг -1 "invalid OTA manifest")
    O->>L: post(run_job)  (очередь полна → шаг -1)
    L->>O: run_job
    O->>O: current_version == version и не force?
    O-->>S: ota_progress(101 "version already installed") + ota_version
    O->>U: install(manifest, report, cancelled)
    U-->>S: ota_progress 0 / 1..99 / 101
    U->>O: cancelled()
    O->>S: poll(0)
    P-->>S: o/can ({"module":"main","reason":"..."})
    S->>O: on_ota_cancel(json)
    O-->>U: true → прерывание, target.abort(), шаг -4
    U-->>O: Outcome::Completed
    O-->>S: ota_version(version, module)
    O->>O: on_installed(ctx) — обычно перезагрузка, которая не возвращает управление
```

Подробности поведения:

- **Отложенность.** Транспортный колбэк только разбирает и сохраняет манифест, а установку ставит в очередь `Loop`, поэтому загрузка не блокирует разбор пакетов. `pending()` показывает задачу в очереди, `installing()` — идущую установку.
- **Реентерабельность.** `ota::Updater` занимает имя модуля из передаваемого `Manifest`, поэтому идущая задача сохраняет свой слот. Манифест на другую версию, пришедший во время установки, отвергается шагом `-1` (`ota busy`); повторная push-рассылка той же задачи игнорируется — это важно, потому что платформа при каждом переподключении сбрасывает незакрытые задания. Отклонение нельзя направить в одну задачу: платформа обрабатывает `o/p` только по устройству (`UPDATE ota_jobs … WHERE device_pk=? AND status IN ('pending','running')`), поэтому `-1` помечает как failed и идущую установку — ложный сбой, который позже исправляет отчёт о версии; это предпочтительнее задания, навсегда оставшегося в состоянии pending.
- **Отмена.** `Session::poll(0)` вызывается из колбэка отмены — единственное место, где сессия обслуживается, пока цикл занят, — поэтому отмена, отправленная во время загрузки, всё равно доходит. Отмена без поля `module`, с пустым модулем или с модулем текущей задачи взводит флаг отмены; задача, отменённая до начала установки, закрывается шагом `-4` с `cancelled before install`, образ не загружается.
- **Политика версий.** `OtaServiceOptions::current_version` должен совпадать со строкой из `IotServiceOptions::fw_version`; совпадение версии пропускается, только если манифест не выставил `force`, и пропуск всё равно закрывает задание на платформе шагом `101` и отчётом `o/ver`, а не оставляет его в статусе выполняется.
- **Завершение.** После `Outcome::Completed` сервис сначала сообщает `ota_version(job.version, job.module)` и только затем вызывает `on_installed`, поэтому платформа узнаёт версию даже если хук сразу перегружает устройство.
- **Владение колбэками.** `start()` сохраняет и подменяет `Session::on_ota_update`/`on_ota_cancel`; `stop()` их восстанавливает. Цикл должен продолжать опрашивать сессию — это делает таймер опроса `IotService`.

`OtaService` не выполняет перезагрузку и не управляет слотами загрузки: это относится к реализации `FirmwareTarget` и к хуку `on_installed`.

## 9. WebSocket и SSE (опциональный extra)

`ws` и `sse` входят в цель `cogitor_ws` (алиас `cogitor::ws`), которая собирается при `COGITOR_EXTRA_WS=ON` и линкуется с `cogitor::http`. Оба компонента работают поверх `http::Connection` и `hal::Stream`/`hal::TlsStream` и не входят в `cogitor_app`, `cogitor_iot` или адаптеры. Для WebSocket базовый `http::Client` получил метод `upgrade()`, а `http::RequestContext` — `send_upgrade()`: они отправляют и принимают `101 Switching Protocols`, сохраняют байты, уже прочитанные после заголовка ответа, и оставляют поток открытым для последующего обмена кадрами.

```mermaid
sequenceDiagram
    autonumber
    participant C as ws::WebSocketClient
    participant H as http::Client / http::Server
    participant S as ws::WebSocketServer
    participant RH as Обработчик
    C->>H: GET + Upgrade: websocket + Connection: Upgrade<br/>Sec-WebSocket-Key + Sec-WebSocket-Version: 13
    H->>S: RequestContext
    S->>S: проверка метода, версии, Host, Upgrade, версии 13 и ключа
    S->>H: send_upgrade(101, Upgrade, Connection, Sec-WebSocket-Accept)
    H-->>C: HTTP/1.1 101 Switching Protocols
    S->>RH: handler(Connection, request)
    loop Кадры RFC 6455
        C->>S: masked Text/Binary/Ping/Close
        S-->>C: frame text/binary/pong/close
    end
    RH-->>S: возврат
    S->>C: Normal close (если соединение ещё открыто)
```

| Компонент | Назначение |
| --- | --- |
| `handshake.hpp` | Проверка `Sec-WebSocket-Key` (канонический base64 ровно 16 байт), генерация ключа, вычисление `Sec-WebSocket-Accept` |
| `Connection` | RFC 6455 framing-движок поверх уже upgraded `http::Connection`: роль, маскирование, длины, fragmentation, control-кадры, close handshake, UTF-8 и лимит сообщения |
| `WebSocketClient` | Блокирующий клиент поверх `hal::Stream`: HTTP/1.1 upgrade, проверка ответа 101, отправка и приём сообщений |
| `WebSocketServer` | Обработчик GET-маршрута `http::Server`: валидация upgrade-запроса, ответ 101 и вызов пользовательского `WebSocketHandler` |
| `sse::Parser` | Инкрементальный парсер `text/event-stream` с фиксированными буферами |
| `sse::Writer` | Сериализация SSE-полей и событий в `http::Connection` или пользовательский sink |
| `sse::Client` | Блокирующий SSE-клиент поверх `hal::Stream`: GET, разбор `200 text/event-stream` и потоковая выдача событий |

### 9.1 Handshake и HTTP upgrade

- `WebSocketClient::connect()` формирует `Host` (с IPv6-скобками и портом), `Upgrade: websocket`, `Connection: Upgrade`, случайный `Sec-WebSocket-Key` и `Sec-WebSocket-Version: 13`; необязательный `subprotocol` передаётся как один токен в `Sec-WebSocket-Protocol`. Пользовательские `extra_headers` копируются до обязательных заголовков; зарезервированные имена (`Host`, `Upgrade`, `Connection`, `Sec-WebSocket-*`, `Content-Length`, `Transfer-Encoding`) отклоняются с `InvalidArg`.
- Ответ должен быть `101` по HTTP/1.1, без тела, с единственным `Upgrade: websocket`, токеном `upgrade` в `Connection`, единственным `Sec-WebSocket-Accept`, равным `Base64(SHA1(key + GUID))`, и без `Sec-WebSocket-Extensions`. Если запрошен subprotocol, сервер обязан вернуть ровно одно совпадающее значение; несовпадение или дубликат — `ParseError`. Не-101 ответы возвращают `Unsupported`, ошибки транспорта/разбора — соответствующий `Status`.
- `WebSocketServer::on_request()` рассчитан на регистрацию GET-маршрута в `http::Server`. Не-GET даёт `405` с `Allow: GET`; HTTP/1.0, дублирующийся `Host`, неполное тело, отсутствие/дублирование `Upgrade` или `Connection: upgrade` — `400`. Отсутствующая или отличная от `13` версия протокола даёт `426 Upgrade Required` с `Sec-WebSocket-Version: 13`, а дубликат `Sec-WebSocket-Version` — `400`; отсутствующий, дублирующийся или неканонический ключ — `400`.
- После `101` сервер создаёт `ws::Connection` с ролью `Server`, передаёт его обработчику вместе с исходным `http::Request` и закрывает базовый поток после возврата обработчика. Если обработчик оставил соединение открытым и не отправил close, сервер отправляет close с кодом `1000`.

### 9.2 Кадры, фрагментация и close handshake

- `ws::Connection` — платформенно-независимый framing-движок. Клиент маскирует исходящие кадры и отвергает маскированные входящие, сервер делает наоборот; нарушение даёт протокольный close `1002`.
- Проверяются RSV-биты (расширения не поддерживаются), известные opcode, каноническая длина 7/16/64 бит, ограничения control-кадров (FIN, payload не более 125 байт) и допустимость кодов close. Текст и reason close-кадра проверяются на корректный UTF-8; ошибки дают close `1007`, переполнение `COGITOR_WS_MAX_MESSAGE` — `1009`.
- `receive()` собирает фрагментированные сообщения в фиксированный буфер, допускает control-кадры между фрагментами, автоматически отвечает `pong` на `ping` и возвращает `MessageView`, действительный до следующего вызова `receive()`. При получении close соединение отправляет эхо-close с тем же кодом (reason обрезается до `COGITOR_WS_CLOSE_REASON_MAX`) и возвращает `Closed`; причина и код доступны через `close_code()`/`close_reason()`.
- `send_text()`, `send_binary()`, `send_ping()`, `send_pong()`, `send_close()` и `send_close_empty()` после отправленного/полученного close или фатальной ошибки возвращают `Closed`. Таймаут на простое соединение не фатален; таймаут посреди кадра или заголовка завершает соединение ошибкой.

### 9.3 Блокирующий WebSocket-клиент

`WebSocketClient` владеет `http::Client`, настроенным без keep-alive, и `ws::Connection` с ролью клиента. После успешного `connect()` методы отправки делегируют кадры движку, а `receive()` при любой ошибке, кроме `Timeout`, помечает соединение закрытым. `close()` немедленно закрывает транспорт без генерации close-кадра. Как и остальные блокирующие компоненты, клиент не использует кучу, исключения, RTTI и потоки; все буферы фиксированы (`COGITOR_WS_*`, `COGITOR_HTTP_*`).

### 9.4 SSE: парсер и писатель

`sse::Parser::feed()` принимает произвольные фрагменты байтов, поэтому строка или событие могут пересекать границы вызовов:

- Начальный UTF-8 BOM (`EF BB BF`) отбрасывается, даже если его байты пришли разными чанками; переводы строк распознаются как CR, LF и CRLF, включая разрыв CRLF между чанками.
- Строки-комментарии (`:`) игнорируются; поля `event`, `data`, `id`, `retry` разбираются с удалением одного ведущего пробела после двоеточия. Неизвестные поля игнорируются.
- Несколько строк `data` одного события соединяются через `\n`; пустая строка диспатчит событие, только если было хотя бы одно поле `data`. Без поля `event` тип события равен `"message"`. Пустое поле или отсутствие `id` не сбрасывает сохранённый `last_event_id`; `id`, содержащий NUL, игнорируется.
- `retry` принимает только десятичные цифры и насыщается до `UINT32_MAX`; некорректное значение не меняет прежний `retry_ms`. Переполнение строки, имени события, данных или id переводит парсер в липкий `Full`, и последующие `feed()` возвращают ту же ошибку до `reset()`.
- `EventHandler` — `function_ref<void(const EventView&)>`; `EventView` указывает в буферы парсера и действителен до следующего `feed()`. `last_event_id()`, `has_last_event_id()`, `retry_received()` и `retry_ms()` доступны после диспатча.

`sse::Writer` пишет поля через `http::Connection` или `Sink` (`function_ref<Status(std::span<const uint8_t>)>`, например `cogitor::bind` на `http::RequestContext::write`). `write_comment()`, `write_retry()`, `write_id()` и `write_event()` проверяют CR/LF/NUL до первой записи; многострочные `data` разбиваются на несколько строк `data:`, а `write_event()` завершает событие пустой строкой.

### 9.5 Блокирующий SSE-клиент

`sse::Client::open()` отправляет `GET` с `Host`, `Accept: text/event-stream`, `Cache-Control: no-cache` и необязательным `Last-Event-ID`, проверяет `200 OK` и медиатип `text/event-stream` (параметры после `;` допускаются). Тело декодируется инкрементально для `Content-Length`, `chunked` (с расширениями и trailers) и close-delimited ответов. `receive()` возвращает по одному событию; `EventView` копируется во внутренние `FixedString` клиента и остаётся валидным до следующего вызова. Таймаут простоя не закрывает соединение и сохраняет состояние фрейминга и парсера; после завершения потока или close-delimited конца `receive()` возвращает `Closed`. Парсерные `last_event_id()`/`retry_ms()` остаются доступны для переподключения с `Last-Event-ID`. Дублирование или некорректные `Transfer-Encoding`/`Content-Length`, ошибки chunk-фрейминга и trailers переводят клиент в липкую ошибку.

## 10. LED-гирлянда и SPI-дисплей (опциональные extra)

Оба extra находятся вне ядра и собираются с теми же встроенными флагами (`-fno-exceptions`, `-fno-rtti`, `-fno-threadsafe-statics`), без динамической памяти, исключений и лямбд. Они включаются независимо опциями `COGITOR_EXTRA_GARLAND` и `COGITOR_EXTRA_DISPLAY` или одноимёнными символами Kconfig.

### 10.1 LED-гирлянда extra

```mermaid
flowchart LR
    Session["iot::Session"] -->|RPC: led_attach · led_detach · led_list · set_led · garland.get · garland.set| LSS["garland::LedStripService"]
    LSS --> HAL["hal::LedStrip<br/>ESP32 RMT WS2812 · host FakeLedStrip"]
    GS["garland::GarlandService<br/>Loop-таймер · окна · auto · JSON"] --> LSS
    Storage["hal::Storage<br/>ключ garland_cfg"] <-->|load/save| GS
    Eff["effects<br/>paint_frame · normalize_effect"] --> GS
    GS -->|garland.get / garland.set| Session
```

`hal::LedStrip` — платформенный контракт адресных лент: `attach(gpio, count)`, `detach`, `detach_all` и `show(gpio, pixels)`; кадр передаётся в порядке проводного протокола (GRB для WS2812). На ESP32 реализация использует RMT TX (разрешение 40 МГц, тайминги WS2812 `0` = 12/36 и `1` = 36/12 отсчётов, старт с MSB, `eot_level=0`, ожидание завершения и такт планировщика), на host — детерминированный `FakeLedStrip` с инъекцией ошибок. `garland::LedStripService` хранит до `COGITOR_LED_MAX_STRIPS` лент (по умолчанию 4) по `gpio` и до `COGITOR_LED_MAX_PIXELS` пикселей на ленту (256); при `attach` существующая лента на том же `gpio` заменяется, `brightness=0` выбирает `COGITOR_LED_DEFAULT_BRIGHTNESS`, яркость применяется при формировании кадра без изменения сохранённых цветов. ESP32-порт не отдаёт пины, припаянные к шине SPI flash/PSRAM: `esp32::gpio_is_flash_bound()` сравнивает номер с таблицей чипа (`FlashGpios` — ESP32 6..11 и 28..31, ESP32-S3 26..32, с включённым PSRAM 26..37, ESP32-C3 11..17), а целевая таблица выбирается на сборке через `kTargetFlashGpios`; RMT принимает такой пин без ошибки и обрывает чтение прошивки из flash, поэтому `attach` возвращает `Status::InvalidArg` и пишет предупреждение в лог.

Эффекты вынесены в `garland/effects.hpp`: `normalize_effect` (пустое или неизвестное имя → `off`), `effect_needs_tick` (анимированные против статических) и `paint_frame(strips, count, effect, frame, out, cap)`. Поддерживаются 19 эффектов: статические `off`, `white`, `warm`, `red`, `green`, `blue`; анимированные `blink`, `strobe`, `breathe`, `chase`, `comet`, `scanner`, `fill`, `theater`, `sparkle`, `fire`, `rainbow`, `police`, `christmas`. Авторежим выбирает из 13 анимированных эффектов; число команд кадра ограничено `COGITOR_GARLAND_MAX_CMD` (64), ленты без пикселей пропускаются, несколько лент обрабатываются за один кадр.

Конфигурация `garland::Config` хранится в `hal::Storage` под ключом `garland_cfg` (JSON, буфер `COGITOR_GARLAND_CONFIG_MAX`, по умолчанию 1024 байта). Поля и значения по умолчанию:

| Поле JSON | По умолчанию | Смысл |
| --- | --- | --- |
| `strips` | `[{"gpio":16,"length":8},{"gpio":17,"length":8}]` (при ёмкости ≥ 2, иначе одна лента) | Список лент `gpio`/`length`; при обновлении список заменяется целиком, длина ограничена 1..256, число лент — ёмкостью |
| `mode` | `"effect"` | `"auto"` включает циклическую смену эффектов, остальные значения трактуются как `"effect"` |
| `effect` | `"off"` | Текущий эффект в режиме `"effect"` |
| `interval_ms` | `200` | Период кадра/тика, ограничен 80..5000 мс |
| `auto_ms` | `8000` | Полный цикл авторежима; значения меньше 1000 заменяются на 8000 |
| `brightness` | `32` | Яркость 1..255 (0 заменяется на 32, >255 — на 255) |
| `tz` | пусто | Строка часового пояса (до 39 символов), сохраняется для верхнего уровня |
| `quiet` | `enabled=false`, `23:00`–`07:00`, `effect="off"` | Окно тишины: `{enabled, from, to, effect}` |
| `active` | `enabled=false`, `23:00`–`07:00`, `effect=""` | Окно активности: вне его гирлянда выключена |

`parse_config` применяет частичное обновление к существующей конфигурации: пустой, некорректный или не-объектный JSON возвращает ошибку без изменения `cfg_`; отсутствующие поля сохраняются; дубликаты ключей — побеждает первый; некорректное время `HH:MM` отключает окно; отсутствующий `effect` у окна не перезаписывает уже заданный непустой эффект. Окно трактуется как полуинтервал `[from, to)`: при `from > to` оно переходит через полночь, при `from == to` считается всегда активным. Приоритет отрисовки: если включено окно `active` и текущее время вне его — эффект `off` (окна `quiet` и авторежим не применяются); иначе включённое окно `quiet` внутри интервала даёт его эффект (пустой — `off`); иначе `mode="auto"` циклит автосписок с шагом `auto_ms / max(interval_ms, 200)`; в остальных случаях используется `effect`. Для статического эффекта без включённых окон и не в авторежиме таймер перепланируется на 15 с, для анимированных — на `interval_ms`; таймер живёт на `Loop` и отменяется в `stop()`, который также гасит ленты.

RPC-методы (`LedStripService` и `GarlandService` регистрируют обработчики при первом успешном `start()`):

| Метод | Параметры | Ответ и коды |
| --- | --- | --- |
| `led_attach` | `gpio`, `count` (1..256), опционально `brightness` | `{"gpio","count","brightness"}`; `400` — нет параметров/некорректные значения/пин шины flash, `500` — ошибка HAL/нет слота |
| `led_detach` | `gpio` | `{"gpio"}`; `404` — лента не подключена |
| `led_list` | нет | `{"strips":[{"gpio","count","brightness"}, ...]}` (до 8 записей) |
| `set_led` | `gpio`, `offset`, `length`, опционально `on` (по умолчанию `true`), `r`/`g`/`b` (по умолчанию 255) | Пустой успешный ответ; `404` — лента не подключена, `400` — выход за границы или `length < 1`; `on=false` задаёт чёрный цвет |
| `garland.get` | нет | Текущая JSON-конфигурация; `500` — переполнение буфера |
| `garland.set` | Частичный JSON-объект конфигурации | Обновлённая JSON-конфигурация; `400` — некорректные параметры, `500` — ошибка сохранения/буфера |

До первого запуска сервисов RPC-обработчики ещё не зарегистрированы, поэтому `Session` отвечает `404` неизвестного метода; после `stop()` обработчики остаются и возвращают `503`. Лимиты сессии по умолчанию — `COGITOR_IOT_RPC_PARAMS_MAX=4096` байт на параметры и `COGITOR_IOT_RESP_BUF=4096` байт на ответ, поэтому полный JSON конфигурации помещается в `garland.set`; частичные обновления по-прежнему поддерживаются. `GarlandService` также предоставляет прямые методы `config_json()`, `set_config()` и `paint()` для приложений и тестов.

### 10.2 SPI-дисплей extra

```mermaid
flowchart LR
    App["Приложение / сервис"] --> Lcd["display::Lcd<br/>begin · fill · draw_bitmap · draw_text · controls"]
    Lcd --> Spi["hal::Spi"]
    Lcd --> Gpio["hal::Gpio<br/>DC (обязателен) · CS · RST · BLK (опциональны)"]
    Lcd --> Types["display/types.hpp<br/>rgb565 · swap565 · bayer4x4 · rgb565_dithered"]
    Lcd --> Font["display/font8x8<br/>ASCII 32..127, 8×8"]
    Board["display::esp32::Esp32Lcd"] --> Lcd
    Board --> EspHal["hal::esp32::Spi · GpioPin"]
    Cfg["Kconfig / menuconfig<br/>controller · pins · size · offset · SPI · invert/BGR · chunk"] -.-> Board
```

`display::Lcd` управляет панелью GC9A01 или ST7789 (выбор в `display::Config::controller`) поверх `hal::Spi` и `hal::Gpio`. `begin()` проверяет конфигурацию, поднимает SPI с `spi_hz`/`spi_mode`, выполняет аппаратный сброс (`RST`, 10+10 мс) или программный `SWRESET` (20 мс), `SLPOUT` (100 мс), `MADCTL` с флагами `swap_xy`/`mirror_x`/`mirror_y`/`bgr`, `COLMOD=0x55`, таблицу инициализации GC9A01 (42 команды) или `RAMCTRL` ST7789 (`0xB0 {0x00, 0xF0}`), включает/выключает инверсию, очищает экран чёрным, включает дисплей (`DISPON`) и подсветку. При ошибке любого шага `begin()` откатывает состояние: `begun_=false`, `CS` в высокий уровень, `BLK` выключен, а повторный вызов начинает инициализацию заново. Задержки идут через `Lcd::Options::delay` (для детерминированных тестов) или `hal::delay_ms`.

Окно задаётся командами `CASET`/`RASET` с учётом `x_offset`/`y_offset` и включительными конечными адресами; `RAMWR` (0x2C) открывает поток пикселей. Работают `fill`, `fill_rect`, `draw_pixel`, `draw_bitmap` и `draw_text`; все операции отсекаются по границам панели, для `draw_bitmap` дополнительно учитывается отрицательное начало (сдвиг источника), а при недостаточном размере `pixels` возвращается `InvalidArg`. `draw_text` рисует символы 8×8 шрифтом ASCII 32..127 цветом `color` на чёрном фоне, переводит строку по `\n`, неизвестные/непечатные символы заменяет пробелом. Пиксели передаются на провод в big-endian порядке через фиксированный буфер `chunk_[COGITOR_DISPLAY_CHUNK_PIXELS * 2]` (по умолчанию 64 пикселя): большие прямоугольники и строки битмапа режутся на пакеты не больше ёмкости, каждая строка битмапа передаётся построчно. `display/types.hpp` даёт `rgb565`, `swap565`, `bayer4x4` и `rgb565_dithered` для подготовки кадров без плавающей точки.

`display::esp32::Esp32Lcd` — обёртка платы: владеет шиной `hal::esp32::Spi` и управляющими `GpioPin` (пины с `-1` не создаются), собирает `Lcd` из `default_pins()`/`default_config()` или пользовательских `Pins`/`Config`/`Lcd::Options` и проксирует `begin()`/`lcd()`. Значения по умолчанию берутся из Kconfig/menuconfig (`COGITOR_DISPLAY_*`):

| Контроллер | Пины по умолчанию (SCK/MOSI/DC/CS/RST/BLK) | SPI | INV | BGR | Размер по умолчанию |
| --- | --- | --- | --- | --- | --- |
| GC9A01 (`COGITOR_DISPLAY_CONTROLLER_GC9A01`) | 12/11/8/10/9/-1 | хост 2, 20 МГц, режим 0 | вкл. | вкл. | 240×240 |
| ST7789 (`COGITOR_DISPLAY_CONTROLLER_ST7789`) | 14/15/10/13/16/21 | хост 2, 40 МГц, режим 3 | вкл. | выкл. | 240×240 |

Для host-тестов используются фейковые `Gpio`/`Spi` с записью команд, данных, уровней `DC`/`CS`/`RST`/`BLK` и инъекцией ошибок; они проверяют точные последовательности инициализации, MADCTL, отсечение, шрифт, chunking и откат при сбоях.

### 10.3 Kconfig и нативная конфигурация сборки

```mermaid
flowchart LR
    KC["components/cogitor-core/Kconfig.projbuild<br/>меню Cogitor IoT SDK"] --> IDF["idf.py menuconfig<br/>sdkconfig.h / CONFIG_*"]
    IDF --> ESP["ESP-IDF проект<br/>components/cogitor-*"]
    CMake["CMakeLists.txt<br/>опции COGITOR_*"] --> Cache["CMake-кэш"]
    Cache --> UI["ccmake · cmake-gui"]
    Presets["CMakePresets.json<br/>host · host-garland · stm32-*"] --> Cache
    Cache --> Gen["cogitor/core/config_generated.hpp"]
    Gen --> Host["host / Linux / STM32 сборка"]
```

Для ESP-IDF единственным описанием символов служит `components/cogitor-core/Kconfig.projbuild` с меню `Cogitor IoT SDK` (`Extras and filesystems`, `Memory and buffers`, `LED strip and garland`, `SPI LCD display`). `idf.py menuconfig` пишет значения в `sdkconfig`, а `config.hpp` превращает `CONFIG_COGITOR_*` в макросы `COGITOR_*`; этот же механизм используется примером `examples/cogitor-iot-garland`, где собственный `main/Kconfig.projbuild` добавляет параметры Wi-Fi, брокера и учётных данных устройства.

Для host/Linux/STM32 то же множество параметров задаётся обычными CMake-опциями из корневого `CMakeLists.txt`; их можно менять интерактивно через `ccmake -S . -B build/host` или `cmake-gui -S . -B build/host`, либо выбирать готовые конфигурации пресетами (в `CMakePresets.json` они настроены на Windows/MinGW Makefiles):

```bash
cmake --list-presets
cmake --preset host                 # host-тесты
cmake --build --preset host
ctest --preset host

cmake --preset host-garland         # COGITOR_EXTRA_GARLAND=ON, COGITOR_EXTRA_DISPLAY=ON
cmake --preset stm32-h743           # COGITOR_PORT_STM32=ON, MCU=H743, toolchain arm-none-eabi.cmake

# Linux/WSL: порт ports/linux подключается автоматически при CMAKE_SYSTEM_NAME=Linux
cmake -S . -B build/host -G Ninja && cmake --build build/host && ctest --test-dir build/host
```

Пресет `stm32-h743`/`stm32-f407` ожидает переменную окружения `COGITOR_STM32_CMSIS_INCLUDE_DIRS` с каталогами CMSIS; при необходимости добавляются `COGITOR_STM32_FREERTOS`, `COGITOR_STM32_LWIP_SOCKETS` и `COGITOR_MBEDTLS_*`. Значения `COGITOR_*` после конфигурации попадают в `generated/cogitor/core/config_generated.hpp`. Внешние пути (`COGITOR_SPIFFS_DIR`, `COGITOR_LITTLEFS_DIR`, `COGITOR_MBEDTLS_*`) намеренно не вынесены в Kconfig и остаются CMake-переменными.

## 11. Подсистема моторов

`motor::Motor` задаёт общий контракт (состояние, режим, неисправности, позиция, скорость, скважность, возможности). `app::MotorService` регистрирует моторы по строковому id (не более `COGITOR_MOTOR_MAX_MOTORS`), опрашивает их по таймеру `Loop` и публикует снимок состояния в телеметрию.

```mermaid
flowchart TB
    Session["iot::Session"] <-->|RPC motor.set, motor.stop, motor.status и телеметрия motors| MS["app::MotorService"]
    Loop["Loop<br/>таймер poll 10 мс"] --> MS
    MS --> MI["motor::Motor<br/>абстрактный интерфейс"]
    MI --> DC["DcMotor<br/>PWM + GPIO, опционально энкодер<br/>PID скорости/позиции, VelocityRamp"]
    MI --> ST["StepperMotor<br/>STEP PWM + DIR GPIO<br/>VelocityRamp, подсчёт импульсов"]
    MI --> SV["ServoMotor<br/>PWM в микросекундах"]
    DC --> HAL["hal::Pwm · hal::Gpio · hal::Encoder"]
    ST --> HAL
    SV --> HAL
```

| RPC-метод | Параметры | Назначение |
| --- | --- | --- |
| `motor.set` | `id`, `velocity` или `position` | Включить мотор и задать скорость/позицию (проверяются возможности драйвера) |
| `motor.stop` | `id`, опционально `mode`: `coast`, `brake`, `hold` | Остановить мотор |
| `motor.status` | `id` | Вернуть снимок состояния мотора |
| `motor.home` | `id` | Запустить процедуру поиска нуля, если драйвер её поддерживает |
| `motor.clear_faults` | `id` | Сбросить неисправности |

Ключевые особенности:

- Периодическая телеметрия публикует объект `{"motors":[...]}` с состоянием каждого мотора; интервал задаётся `MotorServiceOptions::telemetry_interval_ms` (по умолчанию 1000 мс, `0` отключает).
- Если задан `command_timeout_ms` (по умолчанию `0` — отключено), активная команда работает как аренда: при отсутствии обновления дольше таймаута `MotorService` останавливает мотор в режиме `coast` и выставляет неисправность `CommandTimeout`.
- Любой `motor.set` обновляет время аренды; `motor.stop` и остановка сервиса снимают активную команду и останавливают моторы.
- Коды ошибок RPC: `400` — некорректные параметры, `404` — мотор не найден, `409` — активна неисправность, `501` — неподдерживаемая возможность, `503` — сервис не запущен.
- `DcMotor` поддерживает замкнутые контуры скорости/позиции через PID и `VelocityRamp`; `StepperMotor` ограничивает скорость/ускорение и отслеживает позицию по выданным импульсам; `ServoMotor` управляет шириной импульса.

## 12. Файловые системы и блочные носители

Хранилище разделено на два контракта: `hal::BlockDevice` описывает байтово-адресуемый блочный носитель (flash-раздел или SD-карту), а `fs::FileSystem` — транспортно-независимую файловую систему поверх такого носителя. Прикладной код работает только с `fs::FileSystem` и не зависит от конкретного бэкенда.

```mermaid
flowchart TB
    App["Приложение / сервисы"] --> FSApi["fs::FileSystem<br/>mount · open/read/write · stat/list_dir · rename/remove"]
    FSApi --> LFS["LittleFsVolume<br/>каталоги · статические буферы · FS_HAVE_LITTLEFS"]
    FSApi --> SPIFFS["SpiffsVolume<br/>плоское пространство · виртуальные каталоги · FS_HAVE_SPIFFS"]
    LFS --> BD["hal::BlockDevice<br/>info · read · program · erase · sync"]
    SPIFFS --> BD
    SDIO["hal::Sdio<br/>CMD/R1/R3/R6/R7 + данные"] --> SD["fs::SdCardBlockDevice<br/>SDHC и SDSC · сектор 512 Б"]
    SD --> BD
    BD --> MEM["MemoryBlockDevice<br/>host-тесты"]
    BD --> FLASH["FlashBlockDevice<br/>ESP32 data-раздел"]
    BD --> CARD["SD / SDHC / SDSC"]
```

| Компонент | Назначение | Ключевые особенности |
| --- | --- | --- |
| `hal::BlockDevice` | Контракт носителя | `BlockDeviceInfo{capacity, read_size, program_size, erase_size}`; `read()`/`program()` принимают произвольный диапазон, `erase()` выровнен по `erase_size` и заполняет блок байтами `0xFF`, `sync()` сбрасывает кэши |
| `fs::FileSystem` | Контракт тома | Пути абсолютные (`/a/b`), сегменты не пустые и не `.`/`..`, длина пути меньше `COGITOR_FS_PATH_MAX`; ошибки возвращаются через `Status`/`Result`, вызовы в несмонтированном томе дают `Closed` |
| `LittleFsVolume` | LittleFS 2.x | Полноценные каталоги, `mkdir`, `rename`, `list_dir`, `info`; все буферы (`read_cache`, `prog_cache`, `lookahead`, кэш на файл) статические, LittleFS собирается с `LFS_NO_MALLOC` |
| `SpiffsVolume` | SPIFFS | Плоское пространство имён; каталоги виртуальные и выводятся из префиксов путей (`mkdir` возвращает `Unsupported`), вложенные пути создаются напрямую при записи |
| `fs::SdCardBlockDevice` | SD-протокол поверх `hal::Sdio` | Инициализация на 400 кГц в 1-битном режиме, идентификация CMD8/ACMD41, чтение CSD (SDHC v2 и SDSC v1), CMD7, ACMD6 для 4-битного режима, CMD16 для SDSC; обмен одиночными блоками CMD17/CMD24 |
| `hal::host::MemoryBlockDevice` | Детерминированный носитель для тестов | Память с геометрией, счётчиками вызовов и инъекцией ошибок `read/program/erase/sync` |
| `hal::esp32::FlashBlockDevice` | SPI flash ESP32 | Обёртка над разделом `esp_partition` (тип `data`, метка по умолчанию `storage`), `read_size=program_size=1`, стирание блоками раздела |

Ключевые контракты и поведение:

- **Монтирование и форматирование.** `mount(false)` монтирует только существующую ФС. `mount(true)` форматирует носитель только если первый блок стирания полностью состоит из `0xFF`; чужие данные (непустой блок) никогда не стираются автоматически, а возвращается ошибка монтирования. Явное `format()` пересоздаёт ФС и закрывает прежние дескрипторы.
- **Дескрипторы и статическая память.** `FileId` — индекс слота (`uint8_t`, `kInvalidFile = 0xFF`), число слотов задаётся `COGITOR_FS_MAX_OPEN_FILES`. Открытие сверх лимита возвращает `NoMem`; после `unmount()`/`format()` старые дескрипторы недействительны.
- **Файловые операции.** `OpenOptions{access, create, truncate}`, режимы `Read`, `Write`, `Append`; `read`/`write` принимают `std::span`, `seek` — `SeekOrigin::Start/Current/End`, `flush` сбрасывает данные на носитель, `stat` различает файл и каталог. `list_dir` отдаёт непосредственных детей в виде имён без пути и останавливается, когда visitor возвращает `false`.
- **Ёмкость и ошибки.** `info()` возвращает `total_bytes`/`used_bytes`. У LittleFS это размер тома и занятые блоки (включая метаданные); у SPIFFS — доступная под данные ёмкость и занятые страницы данных по данным `SPIFFS_info`. Переполнение тома даёт `Status::Full`, отсутствие файла — `NotFound`, конфликт имён — `AlreadyExists`, непустой каталог при удалении — `NotEmpty`.
- **Геометрия и валидация.** `LittleFsVolume` проверяет размеры кэша (до 512 Б, кратные `read_size`/`program_size`, `erase_size % cache_size == 0`), `lookahead` (до 64 Б), `block_cycles`, размер стирания от 128 Б и минимум два блока. `SpiffsVolume` требует `page_size` степень двойки в диапазоне 256..512 Б, `erase_size % page_size == 0`, не менее 4 страниц в блоке, от 3 до 65535 блоков и не более 65535 страниц; размеры рабочей области, дескрипторов и кэша вычисляются статически.
- **SPIFFS-конфигурация.** В `components/cogitor-fs/src/spiffs_config/spiffs_config.h` включены `SPIFFS_HAL_CALLBACK_EXTRA`, `SPIFFS_CACHE`, `SPIFFS_PAGE_CHECK`, `SPIFFS_USE_MAGIC`/`SPIFFS_USE_MAGIC_LENGTH`, имена объектов до 128 байт; блокировка не требуется, так как том используется в потоке `core::Loop`. HAL-колбэки возвращают `SPIFFS_OK` (0) при успехе и отрицательный код при ошибке.
- **SD-драйвер.** Адресация учитывает тип карты: SDHC/SDXC используют номер сектора (LBA), SDSC — байтовый адрес `sector * 512`. Произвольные байтовые диапазоны обслуживаются через 512-байтовый буфер на стеке с чтением-модификацией-записью; полные сектора пишутся и читаются без лишнего чтения. `erase()` выровнен по 4 КиБ и записывает `0xFF` в сектора; ёмкость округляется вниз до 4 КиБ. Завершение операций записи проверяется опросом CMD13 (бит `READY_FOR_DATA` и состояние передачи) с таймаутом `timeout_ms`; занятость при инициализации ограничена `init_timeout_ms`. Некорректные параметры (`init_clock_hz`, `max_clock_hz`, `bus_width` не 1/4, нулевые таймауты) отклоняются до обращения к шине.

Пример подключения файловой системы к носителю:

```cpp
// ESP32: LittleFS поверх data-раздела SPI flash
cogitor::hal::esp32::FlashBlockDevice flash("storage");
if (flash.init() == cogitor::Status::Ok) {
    cogitor::fs::LittleFsVolume fs(flash);
    (void)fs.mount(true); // форматирует только пустой (0xFF) раздел
}

// SD-карта на любом порте с реализацией hal::Sdio
cogitor::fs::SdCardConfig sd_cfg{}; // 4 линии, 400 кГц init, до 25 МГц обмен
cogitor::fs::SdCardBlockDevice card(sdio, sd_cfg);
if (card.init() == cogitor::Status::Ok) {
    cogitor::fs::LittleFsVolume fs(card); // или SpiffsVolume
    (void)fs.mount(true);
}
```

## 13. Платформенные порты

```mermaid
flowchart LR
    HAL["hal::Stream / Datagram / Tls / Storage / BlockDevice / NetLink / Gpio / Uart / Spi / I2c / Pwm / Encoder / Sdio"]
    HOST["ports/host<br/>MemoryStorage · MemoryBlockDevice · FakeNetLink · FakeGpio/Uart/Spi/I2c<br/>TCP/UDP sockets · loop_hooks"]
    LINUX["ports/linux<br/>OS sockets · Storage · GPIO/UART/SPI/I2C/PWM/Encoder<br/>mbedTLS DTLS опционально"]
    STM32["ports/stm32<br/>CMSIS · GPIO/UART/SPI/I2C/PWM/Encoder/SDIO<br/>SD-карта через SdCardBlockDevice · MemArena внешней RAM<br/>FreeRTOS / lwIP опционально"]
    ESP["components/cogitor-esp32<br/>NVS · FlashBlockDevice · lwIP · esp-tls · WifiSta · GPIO/UART/SPI/I2C/PWM/Encoder/SDIO<br/>RMT WS2812 · Esp32Lcd · PSRAM через heap_caps"]
    HOST -.-> HAL
    LINUX -.-> HAL
    STM32 -.-> HAL
    ESP -.-> HAL
```

Подъём сетевого интерфейса тоже входит в HAL: `hal::NetLink` описывает ссылку порта (`start()` неблокирующий, `stop()`, `link_up()`), а `hal::wait_link(link, timeout_ms, poll_ms)` опрашивает ссылку до получения IP. На ESP32 контракт реализует `hal::esp32::WifiSta` (`esp_netif`, event loop, авто-переподключение при обрыве), на host — детерминированный `FakeNetLink`; приложению не нужно работать с `esp_wifi` напрямую.

| Порт | Подключение | Особенности |
| --- | --- | --- |
| `host` | `COGITOR_PORT_HOST=ON` (по умолчанию) | Детерминированные фейки GPIO/UART/SPI/I2C, `FakeNetLink`, `MemoryStorage` и `MemoryBlockDevice` (с инъекцией ошибок), POSIX-сокеты для TCP/UDP, `loop_hooks`, `fake_psram_enable`/`disable`/`prefer`/`prefer_reset` (симуляция региона PSRAM и opt-in для тестов); основа host-тестов |
| `linux` | Автоматически при `CMAKE_SYSTEM_NAME=Linux` | Реальные сокеты и системные драйверы для Debian/Ubuntu/Raspberry Pi OS; DTLS через `components/cogitor-esp32/src/mbedtls_dtls.cpp` при `COGITOR_ENABLE_DTLS=ON`; SD-карта и файловые системы доступны через общий `cogitor_fs`; PSRAM отсутствует (аллокации `PreferPsram`/`Internal` идут в `std::malloc`, `Psram` возвращает `nullptr`) |
| `stm32` | `COGITOR_PORT_STM32=ON` | ARM GNU Toolchain, CMSIS, STM32H743 (Cortex-M7, `fpv5-d16`) и STM32F407 (Cortex-M4, `fpv4-sp-d16`); опционально FreeRTOS (`COGITOR_STM32_FREERTOS`), lwIP-сокеты (`COGITOR_STM32_LWIP_SOCKETS`), mbedTLS DTLS-PSK (`COGITOR_STM32_DTLS`) и TLS 1.2 клиентский поток `hal::mbedtls::TlsStream` (`COGITOR_STM32_TLS`); UART/SPI/PWM/Encoder/SDIO и др.; SD-карта подключается как `SdCardBlockDevice` поверх `hal::Sdio`; внешняя RAM (SDRAM/Octal PSRAM) регистрируется приложением в `MemArena` через `hal::stm32::psram_register_region`, опции `COGITOR_PREFER_PSRAM` и `COGITOR_STM32_PSRAM_BSS` |
| `esp32` | ESP-IDF компоненты `components/cogitor-*` (порт — `cogitor-esp32`) | `NvsStorage` с отображением ключей в 15-символьные NVS-ключи, `FlashBlockDevice` поверх `esp_partition`, `EspOtaTarget` поверх `esp_ota_*`, lwIP TCP/UDP, `esp-tls` (CA или PSK; имя сервера mbedtls сверяет всегда — берётся `sni`, а без него хост соединения, поэтому сертификат обязан носить это имя в SAN), Wi-Fi STA (`WifiSta` поверх `esp_netif`/`esp_wifi`, авто-переподключение, ожидание IP через `hal::wait_link`), GPIO/UART/SPI/I2C/PWM/Encoder/SDIO; размещение в PSRAM через `heap_caps_*` и `EXT_RAM_BSS_ATTR`; `idf.py menuconfig` выбирает `CONFIG_COGITOR_EXTRA_EXTENSIONS` (`ON`), `CONFIG_COGITOR_EXTRA_HTTP` (`ON`), `CONFIG_COGITOR_EXTRA_WS` (`ON`), `CONFIG_COGITOR_EXTRA_GARLAND` (`OFF`, RMT WS2812), `CONFIG_COGITOR_EXTRA_DISPLAY` (`OFF`, GC9A01/ST7789 через `Esp32Lcd`), `CONFIG_COGITOR_FS_SPIFFS` (`ON` по умолчанию), `CONFIG_COGITOR_FS_LITTLEFS` (`OFF`), `CONFIG_COGITOR_PREFER_PSRAM` (`OFF`, зависит от `SPIRAM`) и `CONFIG_COGITOR_PSRAM_BSS` (`OFF`, зависит от `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`) |

Требования к STM32-порту и netbridge задаются через CMake-переменные и toolchain-файл; пути к внешним SDK не зашиты в исходники и передаются извне (например, `COGITOR_NETBRIDGE_DIR`, `COGITOR_MBEDTLS_*`, каталоги CMSIS/FreeRTOS/lwIP через кэш CMake). `COGITOR_MBEDTLS_LIBRARIES` порт линкует как `PUBLIC`, поэтому конфигурационный макрос (`MBEDTLS_CONFIG_FILE`), объявленный собственной целью mbedTLS потребителя, доходит до источников порта (`ports/common/mbedtls_tls.cpp`) и до всех, кто его линкует — отдельной опции для него в SDK нет.

## 14. Интеграция netbridge

Netbridge предоставляет устройству сетевой интерфейс, поверх которого работают штатные сокеты и MQTT/CoAP. На ESP32 интеграция оформлена как сервис `app::NetbridgeEsp32`, на STM32 — как библиотека `cogitor_netbridge_stm32` с сервисом `app::NetbridgeStm32`.

```mermaid
flowchart LR
    subgraph Device["Устройство (STM32 или ESP32)"]
        App["NetbridgeExampleApp<br/>Loop · IoT-транспорт · Session · IotService"]
        NB["Netbridge-сервис"]
        Net["lwIP / сокеты"]
        App --> Net
        NB -.->|"виртуальный сетевой интерфейс"| Net
    end

    subgraph Link["Физический канал"]
        STM["STM32: UART (USART3) или SPI (SPI2 slave)"]
        ESPW["ESP32: Wi-Fi / esp_netif"]
    end

    Bridge["Удалённый netbridge-хост<br/>маршрутизация · DHCP · выход в сеть"]
    Broker["MQTT-брокер / CoAP-платформа Cogitor"]

    NB <--> STM
    NB <--> ESPW
    STM <--> Bridge
    ESPW <--> Bridge
    Bridge <--> Broker
    Net --> Broker
```

- **STM32.** `NetbridgeStm32` регистрирует socket-capable lwIP netif, работает в отдельной задаче FreeRTOS и требует `NO_SYS=0` и включённых сокетов lwIP. Требуется `COGITOR_PORT_STM32=ON`, `COGITOR_STM32_FREERTOS=ON`, `COGITOR_STM32_LWIP_SOCKETS=ON` и `COGITOR_NETBRIDGE_DIR`. Транспорт физического канала выбирается `NETLINK_TRANSPORT=uart|spi`; MAC-адрес выводится из уникального идентификатора STM32. Сервис поддерживает Wi-Fi-учётные данные, DHCP и отчёт о статусе ассоциации; счётчики кадров канала (`link_stats()`) снимает его собственная задача — `NetLink` ей и принадлежит, поэтому блокирующий запрос статистики моста в сервисе не появляется.
- **ESP32.** `NetbridgeEsp32` запускает `net::NetLinkTask`, поднимает `esp_netif` и назначает его интерфейсом по умолчанию, чтобы `hal::net_up()`, `hal::net_ip()` и сокетные адаптеры работали через bridged-канал. Сервис умеет настраивать и подключать Wi-Fi.
- **Порядок запуска.** В обоих примерах сервисы стартуют явно в порядке `Netbridge*` → `IotService` → `MetricsService`: netbridge поднимает канал, `IotService` подключается через него. `IotService` получает `NetUp`/`NetDown` и не начинает подключение, пока сеть недоступна.
- **Канал на железе (H743 ↔ ESP32-C3).** Оба транспорта проверены на DevEBox STM32H743VIT6 с мостом ESP32-C3 (образ моста dual-listen, SPI предпочтительнее UART). SPI (`-DNETLINK_TRANSPORT=spi`) поднимается за десятки миллисекунд (`SPI Hello → lock SPI`, `link ready (SPI2, 5000000 bit/s)` в логе моста), за ~4 минуты наблюдения — ни одного ретрансмита и ни одной CRC-ошибки при ~2600 принятых и ~2800 отправленных кадрах, `err=0`; через мост получены DHCP и поднят CoAPS-сеанс. Единственная аномалия за это время — одиночный эпизод `peer silent for 3000 ms` → `wl0 link down`, который сам закрылся мгновенным `peer ready`. UART (`-DNETLINK_TRANSPORT=uart`) тоже переносит трафик (тот же адрес, `linkCrcErrors=0`), но залегает на 115200 бит/с и непрерывно ретрансмитит по два data-кадра с backoff до ~10 с — теряются целиком кадры/ACK, а не портятся, раз CRC остаётся нулевым. Интеграция SDK компилирует те же `hosts/stm32/net/net_link_{uart,spi}.cpp`, поэтому ограничение канала переходит в неё как есть: для H743 надо выбирать SPI. Учтите, что хост на H7 — ведомый (`SPI2 slave`) и `NETLINK_SPI_CLOCK_HZ` задаёт только его оценки таймингов, а такту выдаёт мост: расхождение 4 МГц (кэш хоста) против 5 МГц (мост) работает, но расходится с требованием «must match» в `hosts/stm32/CMakeLists.txt`. Эпизоды `peer silent for 3000 ms` → `bridge association lost` с периодом ~10 с при нулевых `linkCrcErrors` и `linkOversize` — это радиоканал моста (RSSI −68 дБм), а не SPI: в такие окна узел теряет маршрут, и попытка MQTTS даёт `IoError`.
- **Пример приложения.** `examples/netbridge/netbridge_example_app.hpp` собирает `Session`, `IotService` и `MetricsService` поверх передаваемого `iot::Transport` и регистрирует RPC `ping`. Дополнительно он владеет `extensions::ExtensionService`, поэтому оба netbridge-примера откликаются на вкладку Extensions платформы карточками, которые регистрирует их `main` (`netlink` — только статус: Wi-Fi-учётные данные не должны становиться полем, правымым с платформы, а карточку `iot` целиком отдаёт сам `IotService` — вместе с затвором логов, порогом и мгновенным `sync`), а `IotServiceOptions::reboot` равен `hal::reboot`, так что у узла появляется настоящий метод `reboot`. Запускать сервис нужно через `start_extensions()` и только до `IotService::start()`: IotService наследует те колбэки online/desired, которые установлены в момент его старта, поэтому обратный порядок потерял бы отчёт атрибутов. Сам транспорт (`mqtt::Client` + `MqttTransport` на `hal::Stream` либо `CoapTransport` на `hal::Datagram`/`hal::DtlsDatagram`) создаёт `main`. В ESP32-примере выбор транспорта задаёт `CONFIG_COGITOR_EXAMPLE_TRANSPORT_MQTT`/`_COAP` (`idf.py menuconfig` → Cogitor netbridge example), для CoAP дополнительно `CONFIG_COGITOR_EXAMPLE_COAP_PLAIN_UDP` (обычный CoAP с `?token=` вместо DTLS-PSK) и `CONFIG_COGITOR_EXAMPLE_HOST`/`_PORT` (1883, 5684 или 5683); в STM32-примере выбора транспорта нет — только MQTTS, см. следующий пункт. В ESP32-примере в `MetricsService` добавляется источник `app::NetbridgeMetrics`, поэтому кадр содержит состояние netlink, Wi-Fi и счётчики моста.
- **Пример STM32 (MQTTS + встроенный HTTP-сервер).** `examples/netbridge/stm32` — самостоятельный CMake-проект: зависимости задаются кэш-переменными `COGITOR_FREERTOS_DIR`, `COGITOR_LWIP_DIR`, `COGITOR_MBEDTLS_DIR`, `COGITOR_STM32_CMSIS_INCLUDE_DIRS`, `COGITOR_NETBRIDGE_DIR` и сами не скачиваются. Стек узла — `hal::stm32::TcpStream → hal::mbedtls::TlsStream → proto::mqtt::Client → iot::MqttTransport`, дальше `netbridge_example_app.hpp`. TLS обязателен: порт 1883 отвергается `static_assert` в `main.cpp`, корень платформы закрепляется через `COGITOR_EXAMPLE_CA_FILE` (в каталог сборки пишется `platform_ca_pem.h`), без CA узел не подключается, а пишет `no platform CA`. Флаги SDK для этой сборки — `COGITOR_PORT_STM32`, `COGITOR_STM32_FREERTOS`, `COGITOR_STM32_LWIP_SOCKETS`, `COGITOR_STM32_TLS`, `COGITOR_NETBRIDGE_STM32`, `COGITOR_EXTRA_HTTP`; конфигурация узла приходит макросами `COGITOR_EXAMPLE_*`, поэтому один образ соответствует одной установке платформы. Приём соединений лежит в примере (`net/tcp_listener.{hpp,cpp}`): `hal::Stream` — абстракция только клиента, и `hal::stm32::TcpStream` не умеет принимать уже установленное соединение. Статус-страница (`web/status_page.{hpp,cpp}`, `web/web_routes.{hpp,cpp}`) зависит лишь от структуры снимка и `hal::Stream`, поэтому весь её интерфейс проверяется host-тестом `tests/test_stm32_web.cpp` без платы. Поверхность, которую видит платформа, тоже проверяется без железа: `iot/telemetry.{hpp,cpp}` добавляет в `MetricsService` источник `TelemetrySource` (ОЗУ микросхемы по карте из линкерного скрипта, куча `pvPortMalloc`, DTCM, flash, netlink, Wi-Fi — имена ключей общие с ESP32-демо и stm32-appcore, поэтому один дашборд читает оба узла; `totalHeap` в кадре нет намеренно: размер пула — выбор сборки, а не свойство кристалла), `iot/identity.{hpp,cpp}` публикует атрибуты узла при каждом входе в online (`mcu`, `netlink`, `coreHz`, `httpPort`, `tls`; `apps`/`features`/`transport` не подделываются — их даёт `ExtensionService`), а тесты кадра и атрибутов лежат в `tests/test_stm32_telemetry.cpp` и `tests/test_stm32_identity.cpp`. Линкерный скрипт ограничивает `FLASH` 1920 КиБ, так что образ не может лечь поверх сектора `0x081E0000` (DeviceSecrets/FlashConfig); цели полной стирания кристалла в проекте нет намеренно.

## 15. Бюджет памяти

Значения по умолчанию задаются в корневом `CMakeLists.txt` и попадают в сгенерированный `cogitor/core/config_generated.hpp`; `components/cogitor-core/include/cogitor/core/config.hpp` использует их, а при отсутствии заголовка — безопасные значения по умолчанию.

| Макрос | По умолчанию | Назначение |
| --- | --- | --- |
| `COGITOR_LOOP_MAX_TIMERS` | 8 | Активные таймеры `Loop` |
| `COGITOR_LOOP_MAX_POSTS` | 16 | Ёмкость очереди `Loop::post` |
| `COGITOR_LOOP_MAX_LISTENERS` | 8 | Подписчики системных событий |
| `COGITOR_JSON_MAX_DEPTH` | 8 | Глубина вложенности JSON |
| `COGITOR_MQTT_RX_BUF` | 1024 | Приёмный буфер MQTT, байт |
| `COGITOR_MQTT_TX_BUF` | 1536 | Буфер управляющих пакетов MQTT, байт |
| `COGITOR_MQTT_TOPIC_MAX` | 128 | Максимальная длина MQTT-топика, байт |
| `COGITOR_MQTT_MAX_SUBS` | 8 | Максимум подписок MQTT |
| `COGITOR_IOT_MAX_RPC` | 16 | Зарегистрированные RPC-методы |
| `COGITOR_IOT_RPC_METHOD_MAX` | 32 | Длина имени RPC-метода |
| `COGITOR_IOT_RPC_PARAMS_MAX` | 256 | Размер JSON-параметров RPC |
| `COGITOR_IOT_RESP_BUF` | 512 | Буфер ответа RPC |
| `COGITOR_IOT_JSON_BUF` | 1024 | Буфер uplink JSON сессии |
| `COGITOR_IOT_ID_MAX` | 64 | Длина идентификатора запроса/ответа |
| `COGITOR_COAP_PACKET_MAX` | 640 | Буфер CoAP-датаграммы |
| `COGITOR_COAP_PAYLOAD_MAX` | 512 | Payload исходящего CoAP-запроса |
| `COGITOR_COAP_MAX_PENDING` | 24 | Одновременные CoAP-запросы |
| `COGITOR_COAP_MAX_OBSERVES` | 8 | Активные Observe-подписки |
| `COGITOR_COAP_PATH_MAX` | 64 | Длина Uri-Path |
| `COGITOR_COAP_QUERY_MAX` | 256 | Длина Uri-Query |
| `COGITOR_COAP_BLOCKWISE_MAX` | 1024 | Сборка Block2-ответа |
| `COGITOR_MOTOR_MAX_MOTORS` | 4 | Моторы в `MotorService` |
| `COGITOR_MOTOR_ID_MAX` | 16 | Длина id мотора с терминатором |
| `COGITOR_FS_PATH_MAX` | 128 | Максимальная длина пути файловой системы с терминатором |
| `COGITOR_FS_MAX_OPEN_FILES` | 4 | Максимум одновременно открытых файлов на том |
| `COGITOR_HTTP_HOST_MAX` | 128 | Максимальная длина хоста в `http::Client`, байт |
| `COGITOR_HTTP_METHOD_MAX` | 16 | Максимальная длина нестандартного HTTP-метода, байт |
| `COGITOR_HTTP_MAX_TARGET` | 256 | Максимальная длина request target и пути маршрута, байт |
| `COGITOR_HTTP_MAX_REASON` | 64 | Максимальная длина reason-фразы статуса, байт |
| `COGITOR_HTTP_MAX_LINE` | 512 | Максимальная длина стартовой строки и строки заголовка, байт |
| `COGITOR_HTTP_MAX_HEADERS` | 16 | Максимум заголовков в одном сообщении |
| `COGITOR_HTTP_MAX_HEADER_BYTES` | 1024 | Суммарный размер блока заголовков, байт |
| `COGITOR_HTTP_MAX_CHUNK_LINE` | 64 | Максимальная длина строки размера chunk, байт |
| `COGITOR_HTTP_RX_BUF` | 256 | Приёмный буфер `http::Connection`, байт |
| `COGITOR_HTTP_MAX_ROUTES` | 8 | Максимум маршрутов `http::Server` |
| `COGITOR_OTA_VERSION_MAX` | 32 | Максимальная длина версии в манифесте OTA, байт |
| `COGITOR_OTA_MODULE_MAX` | 16 | Максимальная длина имени модуля OTA, байт |
| `COGITOR_OTA_URL_MAX` | 512 | Максимальная длина URL прошивки в манифесте, байт |
| `COGITOR_OTA_SHA256_MAX` | 64 | Длина SHA-256 в hex; статически проверяется равенство 64 |
| `COGITOR_WS_MAX_MESSAGE` | 1024 | Максимальный размер собираемого WebSocket-сообщения, байт |
| `COGITOR_WS_CLOSE_REASON_MAX` | 123 | Максимальная длина reason в close-кадре; статически проверяется `<= 123` |
| `COGITOR_SSE_LINE_MAX` | 768 | Максимальная длина входной строки SSE, байт |
| `COGITOR_SSE_EVENT_MAX` | 64 | Максимальная длина имени события SSE, байт |
| `COGITOR_SSE_DATA_MAX` | 512 | Максимальный размер data события SSE с учётом переводов строк, байт |
| `COGITOR_SSE_ID_MAX` | 128 | Максимальная длина last-event-id SSE, байт |
| `COGITOR_LED_MAX_STRIPS` | 4 | Максимум одновременно подключённых LED-лент и записей `strips` в конфигурации |
| `COGITOR_LED_MAX_PIXELS` | 256 | Максимум пикселей на одну ленту в `LedStripService` |
| `COGITOR_LED_DEFAULT_BRIGHTNESS` | 32 | Яркость по умолчанию, если `attach`/`led_attach` не задали её |
| `COGITOR_GARLAND_CONFIG_MAX` | 1024 | Размер JSON-буфера конфигурации гирлянды, байт |
| `COGITOR_GARLAND_MAX_CMD` | 64 | Максимум команд `paint_frame` за один кадр |
| `COGITOR_DISPLAY_CHUNK_PIXELS` | 64 | Пикселей в буфере пакетной передачи `Lcd` (2 байта на пиксель); в `Lcd` выделяется статический массив |

### 15.1 Размещение в PSRAM и внешней RAM

`components/cogitor-core/include/cogitor/hal/mem.hpp` задаёт переносимый контракт размещения, повторяющий семантику PSRAM-хелперов embed-framework:

- **Запросы.** `has_psram()`, `prefer_psram()`, `psram_total_bytes()`, `psram_free_bytes()`; `prefer_psram()` истинно только при одновременном наличии PSRAM и opt-in (`COGITOR_PREFER_PSRAM=ON` в CMake или `CONFIG_COGITOR_PREFER_PSRAM=y` в ESP-IDF; на host opt-in переопределяется фейком).
- **Аллокации.** `MemPlace::PreferPsram` — PSRAM, если `prefer_psram()`, иначе внутренняя RAM; `MemPlace::Internal` — всегда внутренняя RAM; `MemPlace::Psram` — только PSRAM (при отсутствии или исчерпании региона возвращает `nullptr` без fallback). `malloc_place(bytes, place)`, `calloc_place(count, size, place)` (с проверкой переполнения и обнулением), `free_place(ptr)` (освобождение выбирается по принадлежности региона, а не по текущему opt-in). `MemBuf` — move-only RAII-буфер, `construct_place<T>(place, args...)`/`destroy_place(ptr)` — размещение и разрушение объекта, `cap_without_psram(bytes, no_psram_cap)` ограничивает размер payload сверху, когда внешней RAM нет.
- **Статические объекты.** Макрос `COGITOR_PSRAM_BSS` перед объявлением переменной/статического экземпляра переносит объект целиком во внешнюю RAM: на ESP32 — в `EXT_RAM_BSS_ATTR` при `CONFIG_COGITOR_PSRAM_BSS` и `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`, на STM32 — в секцию `.psram` при `COGITOR_STM32_PSRAM_BSS=ON`, на остальных платформах раскрывается в пусто. Макрос применим только к переменным и статическим экземплярам классов, а не к отдельным полям класса (GCC не допускает `section` у членов).
- **ESP32.** `cogitor-esp32` реализует API через `heap_caps_*`: `MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT` для PSRAM и `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT` для внутренней RAM с fallback из `PreferPsram`. `SPIRAM_USE_CAPS_ALLOC` оставляет обычный `malloc` во внутренней RAM, поэтому перенос затрагивает только явные opt-in вызовы и помеченные статические объекты. `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` дополнительно автоматически переносит `.bss` lwIP, net80211, peer/pp и Bluedroid в PSRAM, несовместима с `SPIRAM_IGNORE_NOTFOUND` (прошивка не загрузится без корректно инициализированной PSRAM), а секция `.ext_ram.bss` обнуляется при старте. На время записи flash (NVS, OTA) кэш PSRAM отключается, поэтому в PSRAM не должны находиться DMA-буферы, буферы передачи RMT/LCD и данные, доступные из ISR; их не помечают.
- **STM32.** SDRAM и memory-mapped QSPI доступны только после инициализации контроллера приложением, поэтому регион передаётся в рантайме: `hal::stm32::psram_register_region(base, bytes)` регистрирует один непрерывный регион в `MemArena` (`components/cogitor-core/include/cogitor/hal/mem_arena.hpp`), `psram_unregister_region()` сбрасывает его. `MemArena` — заголовочный first-fit аллокатор с inline-заголовками блоков: выравнивание `alignof(std::max_align_t)`, разбиение с учётом размера заголовка, слияние соседних свободных блоков, `used_bytes()`/`free_bytes()`/`largest_free_bytes()`/`owns()`; не потокобезопасен — доступ сериализует вызывающий код. Без зарегистрированного региона `PreferPsram`/`Internal` используют `std::malloc`, а `Psram` возвращает `nullptr`. Для статических объектов приложение само добавляет регион и секцию `.psram` (`*(.psram) *(.psram*)`) в линкер-скрипт и обнуляет её в стартапе до C++ конструкторов:

```ld
MEMORY {
  PSRAM (rwx) : ORIGIN = <начало внешней RAM>, LENGTH = <размер>
}
SECTIONS {
  .psram (NOLOAD) : { *(.psram) *(.psram*) } > PSRAM
}
```

- **Пример и профили.** В `examples/cogitor-iot-garland` профиль `sdkconfig.defaults.psram` включает SPIRAM и `CONFIG_COGITOR_PREFER_PSRAM` (heap-размещение и новые ключи `HeapMetrics`); статические объекты примера при этом остаются во внутренней RAM — `COGITOR_PSRAM_BSS` остаётся механизмом SDK и порта STM32 (`COGITOR_STM32_PSRAM_BSS`), но перенос всей статики в PSRAM не цель. Поток загрузки прошивки выбирает хранилище доверия через `CONFIG_COGITOR_GARLAND_OTA_CA_BUNDLE`: выключено (по умолчанию) — прикреплённый CA PEM проекта, включено — `hal::TlsConfig::Trust::Bundle` (`esp_crt_bundle`), что нужно для URL прошивки под публичным CA без добавления его корня в проект. Подробности и ограничения — в `examples/cogitor-iot-garland/README.md`.
- **Тесты.** Host-порт подменяет PSRAM детерминированным `MemArena` (`fake_psram_enable`/`fake_psram_disable`, `fake_psram_prefer`/`fake_psram_prefer_reset`), поэтому вся маршрутизация, исчерпание, fallback и opt-in проверяются без оборудования.

## 16. Безопасность

- **CoAP по умолчанию использует DTLS-PSK.** Конструктор `CoapTransport(hal::DtlsDatagram&, ...)` требует `CoapSecurity::DtlsPsk`; обычный UDP возможен только через отдельный конструктор с `Datagram&` и явным `CoapSecurity::PlainUdp`.
- **Производные PSK.** Если `CoapTransportOptions::psk` не задан, ключом служат 64 ASCII-символа hex от `SHA-256(access_token)`; identity по умолчанию — `<product>.<device>`.
- **Plain CoAP — осознанный выбор.** В этом режиме токен передаётся в `Uri-Query` (`?token=...`); режим предназначен только для отладки или доверенных сетей и не включается автоматически.
- **TLS для MQTT.** `proto::mqtt::Client` работает поверх любого `hal::Stream`; в качестве потока можно передать `hal::TlsStream` с проверкой CA/SNI или PSK, не меняя транспорт и сессию.
- **Два хранилища доверия.** `hal::TlsConfig::trust` выбирает, против чего проверяется цепочка пира: `Pinned` (переданный приложением `ca_pem` — единственная опция, работающая на всех портах) или `Bundle` (системное хранилище — на ESP32 это `esp_crt_bundle` из esp-idf, поэтому для публичного CA-эндпоинта в проекте не нужен никакой сертификат). Для `Bundle` требуется пустой `ca_pem`: esp-tls молча игнорирует `cacert_*`, как только выставлен `crt_bundle_attach`, а при выключенном `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE` порт возвращает `Unsupported`. Приватный корень и публичные корни могут соседствовать на одном соединении только внутри бандла: `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE` и `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH` дописывают файл проекта в генерируемый бандл. При `MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_NONE` бандл пуст, и любое соединение с `Bundle` не проходит handshake.
- **TLS для HTTP.** `http::Client` и `http::Server` не реализуют TLS самостоятельно и работают поверх переданного `hal::Stream`; для HTTPS используется `hal::TlsStream` (CA/SNI или PSK). Сервер обрабатывает уже установленное соединение, поэтому приём сокетов, аутентификация и завершение TLS остаются за приложением и платформенным портом.
- **Целостность OTA и границы доверия.** `ota::Updater` проверяет SHA-256 всего образа до вызова `finish()`, а `parse_manifest()`/`parse_url()` строго валидируют поля и отклоняют не-URL режимы (включая `mqtt`), userinfo, фрагменты и недопустимые символы. Загрузчик принимает только `200 OK`, не следует редиректам и не передаёт тела неуспешных ответов в target. Для HTTPS используется `hal::TlsStream`; сам загрузчик TLS не реализует. SDK проверяет целостность, но не подпись и не защиту от отката версии: источник манифеста должен быть аутентифицирован сессией, а `max_image_bytes`, регион `BlockDeviceTarget` и проверка `size` ограничивают объём записи. `BlockDeviceTarget` не стирает данные при `abort()`; решение о применении и переключении банков остаётся за платформой/bootloader. `EspOtaTarget` делегирует всё это ESP-IDF: `abort()` до `finish()` оставляет загрузочный раздел неизменным (в целевом остаётся мусор образа), а подпись и защита от отката проверяются загрузчиком (Secure Boot v2, anti-rollback), а не `Updater` — при отключённом `CONFIG_APP_ROLLBACK_ENABLE` первый же старт нового образа считается успешным.
- **Строгий HTTP-фрейминг.** Дублирующиеся или конфликтующие `Content-Length`/`Transfer-Encoding`, неизвестные transfer coding, obs-fold и нестрогие переводы строк отклоняются; заголовки `Content-Length`, `Transfer-Encoding` и `Connection` принадлежат только клиенту/серверу. Лимиты `max_body_bytes`, размеров заголовков и маршрутов ограничивают расход памяти на недоверенный ввод. Это снижает поверхность атак класса request smuggling, но не заменяет аутентификацию и TLS на границе.
- **WebSocket handshake и кадры.** Клиент проверяет `Sec-WebSocket-Accept` как `Base64(SHA1(key + GUID))`, единственность `Upgrade`/`Sec-WebSocket-Accept`, HTTP/1.1 и отсутствие расширений; сервер принимает только GET/HTTP/1.1 с корректным `Host`, `Connection: upgrade`, `Upgrade: websocket`, версией `13` и каноническим ключом. Нарушения маскирования по роли, RSV-битов, канонических длин, control-кадров и UTF-8 завершаются протокольным close (`1002`/`1007`/`1009`), а сборка сообщений ограничена `COGITOR_WS_MAX_MESSAGE`. Расширения (включая compression) не поддерживаются; TLS для `wss://` обеспечивается передачей `hal::TlsStream`. Приложение отвечает за аутентификацию и авторизацию апгрейда в обработчике/маршруте.
- **SSE-ввод и вывод.** Парсер и клиент ограничивают длину строки, события, данных и id фиксированными ёмкостями и переходят в липкую ошибку при переполнении; `Writer` до записи отклоняет CR/LF/NUL, предотвращая инъекцию полей. `sse::Client` принимает только `200 OK` с медиатипом `text/event-stream`; для HTTPS используется `hal::TlsStream`. Содержимое событий остаётся недоверенными данными и должно валидироваться приложением.
- **LED-гирлянда и дисплей.** RPC гирлянды проверяют наличие и диапазоны `gpio`/`offset`/`length`/размера, а `parse_config` ограничивает длины, интервалы и буферы фиксированными ёмкостями; неизвестные и некорректные поля не расширяют состояние. Произвольные строки эффектов, значения `tz` и RPC-вызовы остаются недоверенным вводом: приложение отвечает за аутентификацию/авторизацию RPC и ограничение частоты смены кадров, чтобы не занять `Loop`. Драйвер дисплея и RMT-реализация лент захватывают переданные SPI/GPIO-линии; корректность назначения пинов остаётся ответственностью интегратора платы.
- **Хранение секретов.** `hal::Storage` (NVS на ESP32, файловое/памятное хранилище на других портах) используется для конфигурации и учётных данных; ключи не выводятся в логи и не должны попадать в примеры и репозиторий.
- **Прошивка уже залоченной платы ESP32.** Secure Boot не является обязательным для SDK: обычные платы собираются с `examples/netbridge/esp32/sdkconfig.defaults` и прошиваются штатным `idf.py flash`. Для платы ESP32, уже переведённой в Secure Boot v2 + Flash Encryption и Secure Download Mode, предусмотрены опциональный профиль `examples/netbridge/esp32/sdkconfig.defaults.secure` и совместимая таблица разделов `partitions_secure.csv` (16 МБ flash, `ota_0` по `0x20000`, таблица разделов по `0x10000`). Профиль написан под обычный ESP32 и содержит `CONFIG_ESP32_REV_MIN_3=y`: RSA Secure Boot v2 на этом кристалле существует только с ревизии v3.0 (ECO3), а для ESP32-S3 (`examples/cogitor-iot-garland/sdkconfig.defaults.secure`) эта строка не нужна и не является его символом. Профиль включает `CONFIG_SECURE_BOOT` и `CONFIG_SECURE_FLASH_ENC_ENABLED`, но не содержит ключей и собирает неподписанный app.
- **Инструмент `tools/cogitor_flash_secure.py`.** Он разрешает OTA-слот, `otadata` и `nvs` из partition CSV (или принимает явный `--addr`), проверяет размер app, при `--key-digest` сверяет digest ключа через `espsecure.py digest_rsa_public_key`, подписывает образ RSA-PSS через `sign_data --version 2`, проверяет подпись `verify_signature` и пишет образ в слот через `esptool.py --no-stub --encrypt` (baud `115200` по умолчанию). `--erase-otadata` опционально стирает `otadata` перед записью, чтобы загрузчик выбрал `ota_0`; `--erase-nvs` опционально стирает раздел `nvs` (например, при переходе с прошивки, использовавшей NVS-шифрование). Инструмент не трогает bootloader и partition table, имеет режимы `--sign-only` и `--dry-run` и не принимает приватные ключи из репозитория.
- **Необратимость Secure Boot.** eFuse-биты Secure Boot, Flash Encryption и Secure Download Mode нельзя сбросить обратно в обычный режим; без соответствующего ключа плата не примет новый образ, а потеря обоих ключей исключает UART-обновление. В Secure Download Mode недоступны `idf.py flash`, stub и JTAG; запись возможна только подписанным образом с `--encrypt`. Для обновления bootloader или partition table нужна отдельная подписанная процедура и понимание ограничений SDM.
- **Сверка времени.** NTP-смещение применяется только при настроенном `epoch_clock` и только если измеренный RTT не превышает 30 секунд; иначе ответ игнорируется.
- **Сетевые события.** `IotService` останавливает сессию при `NetDown`, сбрасывает NTP/метрики и возобновляет подключение с backoff после восстановления сети.

```mermaid
flowchart LR
    Cfg["sdkconfig.defaults.secure<br/>partitions_secure.csv"] --> Build["idf.py build"]
    Build --> App["unsigned app.bin"]
    Key["RSA private key<br/>вне репозитория"] --> Check["cogitor_flash_secure.py<br/>проверка digest"]
    Digest["digest ключа"] --> Check
    Check --> Sign["espsecure sign_data -v 2"]
    App --> Sign
    Sign --> Signed["signed app.bin"]
    Signed --> Verify["espsecure verify_signature"]
    Verify --> Flash["esptool --no-stub --encrypt<br/>ota_0"]
    Flash --> Board["ESP32-S3 Secure Download Mode"]
```

## 17. Тестирование и матрица сборок

Host-тесты не требуют оборудования: HAL-порты представлены фейками, а MQTT/CoAP-взаимодействие проходит через детерминированный `FakeStream` и управляемые часы. Интеграционные тесты MQTT, AliCloud и ThingsBoard поднимают реальные `Session`, `IotService`, транспорты и `MqttTransport`/`AlinkTransport`/`ThingsBoardTransport` поверх `FakeStream`, проверяя топики, форматы пакетов, RPC, атрибуты, NTP, логи, метрики, потерю связи, переподключение и остановку. Тесты HTTP работают поверх детерминированного `TestStream` с управляемыми чтениями, обрывами и ошибками записи и проверяют как точный проводной формат, так и сценарии клиент-сервер. Тесты OTA используют `FakeDownloader`, `FakeTarget`, `ScriptedBlockDevice`, `MemoryBlockDevice` и тот же `TestStream`: они покрывают разбор манифеста/URL, геометрию и ошибки блочного target, все исходы updater, классы причин сбоя загрузки (`HTTP 404`/`503`, `host not found`, `connection refused`, `network unreachable`, `connect timeout`, `TLS certificate not trusted`, `TLS handshake failed`, `socket unavailable`, голый `Status`) через `OtaTestStream::open_failure()` и фейковый `ReasonDownloader` — без оборудования и без реального стека, отмену и повторное использование, а при `COGITOR_OTA_HAVE_HTTP` — HTTP-загрузчик и сквозной сценарий `Updater + HttpDownloader + BlockDeviceTarget`; `app::OtaService` проверяется с настоящей `Session` и фейковым транспортом и загрузчиком: владение колбэками и их восстановление, отложенная установка, сообщения прогресса и версии, пропуск версии и `force`, отмена до установки и во время загрузки через прокачиваемый `Session::poll(0)`, отказ конкурирующему манифесту и переполненная очередь `post`. Тесты WebSocket/SSE работают поверх того же `TestStream`: проверяются точный формат upgrade-запросов/ответов, кадры всех длин и ролей, фрагментация, protocol/close-коды, таймауты, handshake-ошибки клиента и сервера, SSE-парсер на границах чанков и все режимы фрейминга тела SSE-клиента. Тесты гирлянды и дисплея используют детерминированные `FakeLedStrip`/`TestStorage`/управляемое время и фейковые `Gpio`/`Spi` с записью проводных команд и инъекцией ошибок; они собираются только при включённых соответствующих extra. Тесты памяти проверяют `MemArena` (инициализация, выравнивание базового адреса, разбиение и слияние блоков, точный учёт заголовков, исчерпание, `owns`, двойное/чужое освобождение) и host-размещение поверх `fake_psram_*` (отсутствие PSRAM, `cap_without_psram`, переопределение opt-in и сброс, маршрутизация `PreferPsram`/`Internal`/`Psram`, fallback при исчерпании, `calloc_place` с обнулением и переполнением, `MemBuf`, `construct_place`/`destroy_place`). Python-тест `tests/test_cogitor_flash_secure.py` подменяет `espsecure.py`/`esptool.py` и проверяет secure-flash инструмент без оборудования и без ESP-IDF (парсинг partition CSV, выбор слота, границы размеров, digest, команды подписи/верификации/`--no-stub --encrypt`, `erase_region`, dry-run и ошибки дочерних процессов).

| Тест | Что проверяет |
| --- | --- |
| `test_core`, `test_json`, `test_state_machine`, `test_loop` | Базовые контейнеры, JSON, `Result`, `StateMachine`, таймеры/подписки/`post` |
| `test_host`, `test_bus` | Host-порт и HAL-интерфейсы GPIO/UART/SPI/I2C/PWM/Encoder |
| `test_mem` | `MemArena`: invalid init, выравнивание и невыровненный base, точная ёмкость, `owns`, разбиение/слияние/коалесценция с учётом заголовков, поглощение остатка без split-заголовка, исчерпание, двойное и чужое освобождение, идемпотентный `deinit`; host PSRAM: no-PSRAM поведение и `cap_without_psram`, `fake_psram_enable`/`disable`/`prefer`/`prefer_reset`, соответствие дефолта `COGITOR_PREFER_PSRAM`, маршрутизация `PreferPsram`/`Internal`/`Psram`, освобождение по владению регионом, fallback при исчерпании, `calloc_place` (обнуление повторно используемой памяти, переполнение аргументов), `MemBuf` (move/reset/размер), `construct_place`/`destroy_place` |
| `test_coap` | Кодек и клиент CoAP, Observe, Block1/Block2, ретрансмиссии |
| `test_mqtt` | Клиент MQTT 5, keepalive, QoS, подписки и интеграционный сценарий с `IotService` |
| `test_session`, `test_iot_service` | Сессия, RPC, встроенный каталог `rpc-list` (пустой, заполненный, алиас, перекрытие обработчиком), атрибуты, NTP, отчёт версии прошивки, логи, карточка `iot` (манифест, `logs` и `level`, мгновенный `sync`, отклонённые записи, отказ синхронизации без линии, перечитывание затвора при перезапуске), метод `reboot` (ответ до сброса, `delayMs` по умолчанию/отрицательный/ограниченный, обещанный сброс через падение линии, отмена через `stop`, `500` остановки сервису, свободное имя при незакрытой опции), метрики, переподключение |
| `test_metrics` | `MetricsService`: форма кадра и порядок источников, молчащий источник, переполнение буфера (`NoMem` без отправки), офлайн (`Closed`), ошибка отправки, переполнение таблицы источников, жизненный цикл и таймер, ручной режим, дефолтный `hal::uptime_s()` |
| `test_netlink` | `hal::NetLink` и `hal::wait_link` поверх `FakeNetLink`: ссылка поднята сразу, подъём после N опросов, таймаут, нулевой таймаут, клампинг `poll_ms`, статус `start()` и `stop()` |
| `test_motor` | PID, `VelocityRamp`, DC/Stepper/Servo, `MotorService` и RPC моторов |
| `test_fs` | `MemoryBlockDevice`, SD-драйвер (SDHC/SDSC, последовательность команд, RMW, стирание, таймауты, ошибки шины), LittleFS и SPIFFS (общий набор операций, персистентность, форматирование, переполнение, повреждённый/пустой носитель, инъекция ошибок, валидация геометрии, интеграция с SD) |
| `test_http` | `Headers`, разбор/сериализация сообщений, `BodyReader`; `http::Client` (Host/фрейминг/keep-alive/валидация/1xx/сжатые и chunked ответы, ошибки, лимиты тела); `http::Server` (маршруты, 404/405/501/431/417/413/408, `Expect: 100-continue`, pipelining, чтение/отбрасывание тела, fixed/chunked/close-delimited ответы, HEAD/204/304, ограничения и некорректные вызовы API, roundtrip с клиентом) |
| `test_ota` | `parse_manifest`/`parse_url` (все поля, типы, переполнения, IPv6, порты, схемы, недопустимые символы), SHA-256 хелперы; `BlockDeviceTarget` (геометрия, границы региона, стирание/программирование/`sync`, ошибки, `abort`/повтор); `Updater` (успех, `progress_step`, неизвестный размер, `max_image_bytes`, несовпадения размеров и SHA, ошибки target/downloader, отмена во всех точках, `Busy`/реентерабельность, повторное использование); `HttpDownloader` (Host/порт/IPv6, 200/chunked/close-delimited/1xx, не-200 и редиректы, ошибки потока и sink, keep-alive) и сквозной сценарий OTA поверх `MemoryBlockDevice`; `app::OtaService` (владение колбэками, отложенная установка, отчёты прогресса и версии, пропуск версии и `force`, отмена до установки и во время загрузки, отказ занятому каналу, переполненная очередь post) |
| `test_ws` | HTTP upgrade (клиент/сервер, валидация запросов и ответов, сохранение байтов после 101, повторный `request()` → `Busy`); WS helpers (RFC accept-вектор, ключи, коды close); `ws::Connection` (все длины кадров, маскирование по роли, фрагментация, control-кадры между фрагментами, ping/pong, close handshake и эхо, UTF-8, protocol-коды `1002`/`1007`/`1009`, таймауты, обрыв потока); `WebSocketClient` и `WebSocketServer` (успешный handshake, subprotocol, все отклонения 400/405/426 и ошибки ответа 101); `sse::Parser` (BOM, CR/LF/CRLF через границы чанков, комментарии, многострочные data, id/retry, лимиты, липкие ошибки); `sse::Writer` (точный формат, инъекции, ошибки sink); `sse::Client` (chunked, Content-Length, close-delimited, trailers, таймаут простоя с продолжением, ошибки фрейминга и открытия, сброс состояния) |
| `test_extensions` | `extensions::ExtensionService`: список/информация/статус, манифесты, `config-get`/`config-set`, `start`/`stop`/`restart` с их флагами `canStart`/`canStop`, `transport.set`, зависимости и refs, `501` на динамические действия, desired-атрибуты (применение, частичное обновление, отклонённая и слишком большая запись как расхождение, неизвестные и null-ключи, применение без соединения), карточка `iot` поверх `IotService` (list/info/config-get/config-set через RPC, отказ `stop` и `reported.apps`), ошибки и отсутствие конфигурации |
| `test_garland` | `hal::LedStrip` и `LedStripService` (attach/replace/detach/ёмкости/ошибки HAL, таблицы `gpio_is_flash_bound` для ESP32/S3+C3, RPC `led_attach`/`led_detach`/`led_list`/`set_led`, границы и коды `400`/`404`/`503`); все 19 эффектов и `normalize_effect`/`effect_needs_tick`/`paint_frame` (ленты, длины, лимит команд, HSV/формулы кадров); JSON-конфигурация `write_config`/`parse_config` (полный roundtrip, частичные обновления, клампинг, окна `HH:MM`, дубликаты, ошибки без изменения состояния); `GarlandService` (загрузка/сохранение, окна `quiet`/`active` с переходом через полночь, авторежим, перепланирование таймера, перезапуск, RPC `garland.get`/`garland.set`, все ветки отрисовки); карточки `led` и `garland` через `extension_def()` (манифест-панель `gpio`/`count`/`brightness`/`color`/`action`, вычитка настоящей ленты, глагол без ленты отвечает `Unsupported`, отвергнутая запись не двигает ни курсор, ни ленту, `start`/`stop`/`running` — жизненный цикл сервиса) |
| `test_display` | `display/types` (RGB565, `swap565`, Байер, дизеринг) и шрифт 8×8 (строки глифов, ASCII 32..127, замены); валидация `Lcd::begin` и откат при ошибках SPI на каждом шаге; точные последовательности ST7789 и GC9A01 (сброс, MADCTL, COLMOD, таблица GC9A01 из 42 команд, RAMCTRL, инверсия, CASET/RASET, RAMWR, DISPON); отсечение `fill_rect`/`draw_bitmap`/`draw_text`, отрицательное начало, chunking и лимиты `COGITOR_DISPLAY_CHUNK_PIXELS`, управление дисплеем/инверсией/подсветкой, значения по умолчанию `Esp32Lcd` из `COGITOR_DISPLAY_*` |
| `test_cogitor_flash_secure.py` | `tools/cogitor_flash_secure.py`: dry-run, sign-only/verify, выбор `ota_0`/`ota_1` из CSV и явный `--addr`, проверка размеров app и подписанного образа, digest ключа (совпадение/несовпадение/формат), `erase_region` для `otadata`/`nvs` перед `write_flash`, окружения `COGITOR_SECURE_BOOT_KEY`/`COGITOR_FLASH_PORT`/`IDF_PATH`/`IDF_PYTHON_ENV_PATH`, ошибки аргументов, файлов и дочерних процессов |
| `test_alicloud` | Кодек Alink, темы, маппинг свойств/сервисов/desired/NTP/OTA и интеграционный сценарий |
| `test_thingsboard` | Standard/Short-топики, телеметрия, атрибуты, RPC и интеграционный сценарий |
| `test_linux` | Linux-порт: сокеты, storage, GPIO/UART/SPI/I2C/PWM/Encoder |
| Проверки заголовков | Каждый публичный заголовок (включая `mem`, `mem_arena`, `http`, `ota`, `ws`, `sse`, `garland`, `display`) и заголовки портов компилируются отдельно |

Типовые конфигурации сборки:

| Конфигурация | Ключевые параметры |
| --- | --- |
| Host | `COGITOR_PORT_HOST=ON`, `COGITOR_BUILD_TESTS=ON`, опционально адаптеры, HTTP и WebSocket/SSE (`COGITOR_EXTRA_HTTP=ON`, `COGITOR_EXTRA_WS=ON` по умолчанию); OTA extra больше не опция — `cogitor_ota` и `app::OtaService` собираются всегда; проверены комбинации OTA без HTTP (`COGITOR_EXTRA_HTTP=OFF`), сборка без WebSocket/SSE (`COGITOR_EXTRA_WS=OFF`), сборка без HTTP и WebSocket/SSE (`COGITOR_EXTRA_HTTP=OFF`, `COGITOR_EXTRA_WS=OFF`) и фатальная ошибка конфигурации при `COGITOR_EXTRA_HTTP=OFF`, `COGITOR_EXTRA_WS=ON` |
| Host с файловыми системами | Дополнительно `COGITOR_FS_LITTLEFS=ON` + `COGITOR_LITTLEFS_DIR=<путь>`, `COGITOR_FS_SPIFFS=ON` + `COGITOR_SPIFFS_DIR=<путь>` |
| Host с гирляндой и дисплеем | `COGITOR_EXTRA_GARLAND=ON`, `COGITOR_EXTRA_DISPLAY=ON`; проверены комбинации с выключенными extra (`OFF`/`OFF`), выбор GC9A01 и ST7789 через CMake-кэш и пресет `host-garland`, разные `COGITOR_DISPLAY_CHUNK_PIXELS`/размеры панели |
| Host/Linux/STM32 через пресеты и ccmake | `CMakePresets.json`: `host`, `host-garland`, `stm32-h743`, `stm32-f407` (Windows/MinGW); на Linux — `ccmake`/`cmake-gui` или `cmake -G Ninja`; интерактивное редактирование `COGITOR_*` |
| Linux | `CMAKE_SYSTEM_NAME=Linux`, `COGITOR_BUILD_TESTS=ON`; при необходимости `COGITOR_ENABLE_DTLS=ON` и `COGITOR_MBEDTLS_*` |
| STM32 bare-metal/FreeRTOS | `COGITOR_PORT_STM32=ON`, toolchain `arm-none-eabi.cmake`, выбор MCU H743/F407, опционально FreeRTOS и lwIP-сокеты; опции PSRAM `COGITOR_PREFER_PSRAM` и `COGITOR_STM32_PSRAM_BSS` (секция `.psram`) |
| STM32 netbridge | Дополнительно `COGITOR_NETBRIDGE_STM32=ON`, `COGITOR_NETBRIDGE_DIR=<путь>`, `NETLINK_TRANSPORT=uart|spi` |
| ESP32 | ESP-IDF-проект получает `components/cogitor-*` как managed components (`git:` + `path:` в `idf_component.yml`) или подключает локальный checkout через `EXTRA_COMPONENT_DIRS`; `idf.py menuconfig` использует `components/cogitor-core/Kconfig.projbuild`; примеры `examples/cogitor-iot-garland` и `examples/netbridge/esp32` |
| ESP32-S3 PSRAM | Профиль `sdkconfig.defaults.psram` (heap-размещение и метрики DRAM/PSRAM) в `examples/cogitor-iot-garland`; проверен на плате ESP32-S3 с octal PSRAM: telemetry `freePsram`/`minFreePsram` ≈8 МБ, статические объекты примера остаются во внутренней RAM, runtime-запись в NVS (конфиг гирлянды через RPC `extension`) при отключённом на время записи кэше PSRAM проходит без перезагрузки. Возможность переноса статики (`CONFIG_COGITOR_PSRAM_BSS` → `EXT_RAM_BSS_ATTR`, секция `.ext_ram.bss`) в SDK остаётся — на измеренной сборке она уходила 24 КБ статики в PSRAM (`0x3c0f0000`) и добавляла 37,9 КБ к внутренней DRAM-куче (`totalDram` 306 124 → 344 052); пример ей не пользуется, и профиля `sdkconfig.defaults.psram-bss` в нём больше нет |
| ESP32 / ESP32-S3 secure | Профиль `sdkconfig.defaults.secure` + `partitions_secure.csv` в обоих примерах: сборка ESP-IDF 5.5.1 под `esp32s3` в garland и под обычный `esp32` (с `CONFIG_ESP32_REV_MIN_3`) в netbridge — flash 16MB, table offset `0x10000`, `ota_0` `0x20000`, подпись и прошивка через `tools/cogitor_flash_secure.py` |
| ESP32-S3 OTA без Secure Boot | Базовый профиль `sdkconfig.defaults` + `partitions_ota.csv` в `examples/cogitor-iot-garland`: сборка ESP-IDF 5.5.1 под `esp32s3` (flash 4MB, `ota_0` `0x20000` и `ota_1` `0x1A0000` по 1,5 МБ) даёт 980 192 байта в base-профиле (0xEF4E0) и 1 051 168 с наложенным `.ota-bundle` (0x100A20), свободных в слоте остаётся 38% и 33%, тогда как штатная dual-OTA таблица IDF даёт слотам по 1 МБ, а бандл добавляет ~64 КБ `.rodata` |

### 17.1 CI

`.github/workflows/ci.yml` повторяет матрицу выше для портов, которые не требуют оборудования: host-наборы по всем документированным комбинациям опций (default; OTA без HTTP и WebSocket/SSE; сборка без WebSocket/SSE; garland+display; адаптеры; `COGITOR_PREFER_PSRAM`) с `ctest`, Linux-порт (`CMAKE_SYSTEM_NAME=Linux`, цель `cogitor_tests_linux`), host с littlefs/SPIFFS (исходки приносит `tools/ci/deps.sh ensure fs` из `deps.lock`: littlefs — свой тег, SPIFFS — `pellepl/spiffs` на commit, который ESP-IDF держит submodule-ом `components/spiffs/spiffs`, то есть ровно тот код, на который указывает дефолт `CONFIG_COGITOR_FS_SPIFFS`; старый путь `spiffs/spiffs` отдаёт 404) и негативные проверки конфигурации — `COGITOR_EXTRA_WS` без HTTP и `COGITOR_FS_LITTLEFS` без `COGITOR_LITTLEFS_DIR` обязаны падать именно на configure, а не молча собираться без extra. Отдельная matrix job кросс-собирает `ports/stm32` для H743 и F407 с выключенным и включённым PSRAM (`COGITOR_PREFER_PSRAM` + `COGITOR_STM32_PSRAM_BSS`) против CMSIS-заголовков ST: тестов на железе там нет, критерий — чистая компиляция ядра и порта. Порт обязан собираться против обеих форм CMSIS, которые используют проекты: пакеты ST (`cmsis_core/CMSIS/Core/Include`, для F4 требуется макрос `STM32F407xx`) и vendored-заголовки appcore (семейственный `STM32F4XX`, BSRR разложен на `BSRRL`/`BSRRH`); GPIO выбирает форму регистра по самому заголовку, а не по семейству, чтобы одна и та же сборка не ломалась при смене поставщика заголовков. Дополнительно job `stm32-netbridge-example` собирает `examples/netbridge/stm32` против чистых апстримовых деревьев FreeRTOS, lwIP, mbedTLS, CMSIS и netbridge — не против урезанных appcore, иначе пример теряет переносимость и дефект вида «vendor `mbedtls_config.h` перекрывает бортовой» остаётся невидимым. Критерий не только линковка, но и две проверки готового образа: TLS в нём действительно есть (`arm-none-eabi-nm` ищет `mbedtls_ssl_handshake` и `mbedtls_x509_crt_parse`, карта линковки — `mbedtls_tls.cpp.obj`), и верх образа по LOAD-сегментам `readelf -lW` не достигает сектора `0x081E0000`. CA для этой сборки генерируется одноразовый (`openssl req -x509`, ни к чему не привязанный): с пустым `COGITOR_EXAMPLE_CA_FILE` компилятор видит, что `app_task` выходит до обращения к потоку, и выбрасывает весь TLS-стек мёртвым кодом, поэтому без CA проверка «TLS собран» была бы тривиально зелёной.

`.github/workflows/esp32.yml` собирает примеры в контейнере `espressif/idf:release-v5.5`: `examples/cogitor-iot-garland` с профилями base, ota-bundle, secure, secure-bundle и psram. OTA всегда в сборке, поэтому двухслотовую таблицу разделов несёт уже базовый профиль `sdkconfig.defaults` — `partitions_ota.csv` (4 МБ, `ota_0` `0x20000` и `ota_1` `0x1A0000` по 1,5 МБ, без Secure Boot); `sdkconfig.defaults.secure` подставляет `partitions_secure.csv` (16 МБ, `ota_0`/`ota_1`, `nvs_key`) для залоченной платы, `.ota-bundle` переводит поток загрузки прошивки на системный бандл CA, `.psram` включает внешнюю RAM и накладывается поверх `.secure`. Штатные таблицы IDF не годятся: 2-мегабайтная даёт один factory-слот, а dual-OTA из шаблона — по 1 МБ на слот, куда образ с CA-бандлом не влезает. Шаги проверяют результат, а не факт сборки: base и ota-bundle — `CONFIG_ESPTOOLPY_FLASHSIZE="4MB"`, `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_ota.csv"` и `# CONFIG_SECURE_BOOT is not set`; профили бандла — `CONFIG_COGITOR_GARLAND_OTA_CA_BUNDLE=y`, `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y` и собранный `build/esp-idf/mbedtls/x509_crt_bundle` (именно это держит в компиляции ветку `Trust::Bundle`); secure, secure-bundle и psram — `CONFIG_SECURE_BOOT=y`, `CONFIG_SECURE_FLASH_ENC_ENABLED=y` и `partitions_secure.csv`; плюс `idf.py size` (образ обязан поместиться в слот) и `CONFIG_IDF_TARGET="esp32s3"`. Secure Boot в CI — только конфигурация: ключ подписи в CI не попадает, образы остаются неподписанными. Job `netbridge` собирается под обычный `esp32` (матрица garland — `esp32s3`) с профилем `sdkconfig.defaults.secure` и проверяет уже разрешённый `sdkconfig`: `CONFIG_ESP32_REV_MIN=3`, `CONFIG_SECURE_BOOT=y`, `CONFIG_SECURE_BOOT_V2_ENABLED=y`, `CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME=y`, `# CONFIG_SECURE_BOOT_V1_ENABLED is not set`, `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_secure.csv"`. Проверяется именно результат, а не факт сборки: без ревизионного минимума Kconfig не может выбрать RSA v2, молча отбрасывает `CONFIG_SECURE_BOOT_V2_ENABLED` и уезжает в v1 — а v1 требует публичный ключ верификации уже на configure, поэтому падает CI, а не тихо меняет схему. Ключи подписи, токены устройств и Wi-Fi-пароли в CI не участвуют — их нет в репозитории, — поэтому gate для ESP32 это компиляция, линковка и fit в разделы; поведение на плате проверяется локально через `tools/cogitor_flash_secure.py`. В job `netbridge` сборка передаёт `-DSDKCONFIG`, иначе `idf.py -B <dir>` пишет конфигурацию в корневой `./sdkconfig`, а уже записанные там значения имеют приоритет над `SDKCONFIG_DEFAULTS`, и профиль молча перекрывается конфигурацией предыдущего профиля матрицы.

Внешние версии — образ IDF, Arm GCC, CMSIS, littlefs, SPIFFS, FreeRTOS, lwIP, mbedTLS, netbridge — закреплены не в workflow-файлах, а в `deps.lock`: секция на зависимость с `kind` (git | archive | toolchain | container), `url`, необязательным `mirror`, `ref`, 40-символьным `rev`, `sha256` для архивов, `probe`-файлами, `sets`, `host` и `policy`. Читает замок только `tools/ci/deps.sh`; CMake по-прежнему принимает зависимости путями (`COGITOR_*_DIR`, `ARM_GNU_TOOLCHAIN_PATH`), так что приобретение дерева остаётся явным актом — человека или workflow, но не configure-шага. Команды: `check` (офлайн-валидация замка), `ensure` / `update` / `verify <id|set|all>`, `path <id>[/<sub>]`, `env <toolchain-id>` (кавычки этих строк нужны `eval`; env-файл runner'а хранит строку дословно, поэтому workflow пишут значение из `path` в `$GITHUB_ENV`/`$GITHUB_PATH`), `image <container-id>`, `list`; переменные — `COGITOR_DEPS_DIR`, `COGITOR_DEPS_LOCK`, `DEPS_OFFLINE`, `DEPS_SKIP_MIRROR`, `DEPS_DIR_<ID>`, `GIT_DEPTH`. `policy = freeze` (по умолчанию) требует `HEAD == rev`: сдвинувшийся релизный тег или зеркало, разошедшееся с origin, — ошибка, а не тихая подмена; `policy = head` разрешён именно там, где репозиторий идёт за веткой (CMSIS `master`, собственный `master` netbridge) и публикует расхождение предупреждением. `probe`-файлы в замке — те же, что смотрит CMake, поэтому удовлетворённый `ensure` не может оставить дерево, на котором configure упадёт; `DEPS_DIR_<ID>` использует чужой checkout как есть и никогда его не перезаписывает (в том числе `update`). Тулчейн переиспользуется только при совпадении версии (`arm-none-eabi-g++ -dumpversion` против `version` в замке), потому что apt-компилятор на образах runner'ов присутствует и это не тот кодогенератор, который дал опубликованные размеры. Запись с чужим `host` отсекается и в `ensure`, и в `verify`: две toolchain-записи делят одну директорию, и без гейта windows-установка отвечала бы за linux-запись (и наоборот) версией, которую тот хост никогда не запускал. Первый job CI, `deps`, гоняет `check` и `test_deps.sh` — 100 офлайн-проверок провижера на локальных фикстурах (сдвинутый тег, зеркало с другим коммитом и отказ от зеркала, неверный sha256, отсутствующий `probe`, недоступный origin, защита override, host-гейт на обеих командах и отсутствие кавычек в ответе `path`, несовпадение версии контейнера, пин на аннотированный тег и обе ветки распаковки — tar.gz и zip); job'ы ESP32 открываются `deps.sh verify idf`, который читает версию из самого запущенного контейнера — `$IDF_PATH/version.txt`, а в образе Espressif, где этого файла нет, `components/esp_common/include/esp_idf_version.h`. В `.github/workflows/*` стоит `DEPS_SKIP_MIRROR=1`: хостед-раннер не должен ходить на self-hosted зеркало netbridge, а на LAN-runner'е Gitea зеркало, наоборот, выигрывает. Windows-раннер в CI не участвует: `CMakePresets.json` рассчитан на MinGW, а host-тесты под MSVC не собираются.
