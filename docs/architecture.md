# Архитектура Cogitor IoT SDK

Документ описывает структуру SDK, модель исполнения, протокольные отображения, опциональные адаптеры, нативный HTTP/1.1 extra, OTA-extra, WebSocket/SSE extra, подсистему моторов, файловые системы и блочные носители, платформенные порты и интеграцию netbridge. Все диаграммы выполнены в Mermaid.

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
10. [Подсистема моторов](#10-подсистема-моторов)
11. [Файловые системы и блочные носители](#11-файловые-системы-и-блочные-носители)
12. [Платформенные порты](#12-платформенные-порты)
13. [Интеграция netbridge](#13-интеграция-netbridge)
14. [Бюджет памяти](#14-бюджет-памяти)
15. [Безопасность](#15-безопасность)
16. [Тестирование и матрица сборок](#16-тестирование-и-матрица-сборок)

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

Основной сценарий использования: прикладной код собирает `Loop`, платформенные HAL-объекты, транспорт, `iot::Session`, сервисы `app::IotService` и `app::MotorService`, регистрирует их в `app::ServiceManager` и запускает `Loop`.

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
    end

    subgraph Service["Сервисный уровень"]
        App["app<br/>ServiceManager · IotService · MotorService"]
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
    OTA -.->|COGITOR_EXTRA_OTA=ON| HAL
    OTA -.->|COGITOR_EXTRA_HTTP=ON| HTTP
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
| `core` | Кооперативный цикл событий, таймеры, подписки, JSON-чтение/запись, SHA-256, `Result`, `StateMachine`, фиксированные строки и очереди | `include/cogitor/core/`, `src/core/` |
| `hal` | Платформенные контракты для потоков, датаграмм, TLS/DTLS, хранилища, `BlockDevice`, GPIO/UART/SPI/I2C/PWM/Encoder/SDIO и системных функций | `include/cogitor/hal/`, `ports/*/src/` |
| `proto` | Клиент MQTT 5 и клиент/кодек CoAP (Block1/Block2, Observe, ретрансмиссии) | `proto/mqtt/`, `proto/coap/` |
| `iot` | Транспортно-независимые каналы, `Session`, реализации `MqttTransport` и `CoapTransport` | `include/cogitor/iot/`, `src/iot/` |
| `http` | Опциональный нативный HTTP/1.1: заголовки, разбор сообщений, потоковые тела, keep-alive клиент и сервер | `include/cogitor/http/`, `src/http/` |
| `ota` | Опциональное OTA-обновление: манифест и URL, потоковый загрузчик, блочный target и синхронный updater с SHA-256 и прогрессом | `include/cogitor/ota/`, `src/ota/` |
| `ws`, `sse` | Опциональные WebSocket RFC 6455 (handshake, framing, клиент/сервер поверх HTTP upgrade) и SSE (`text/event-stream`: парсер, писатель, блокирующий клиент) | `include/cogitor/ws/`, `include/cogitor/sse/`, `src/ws/`, `src/sse/` |
| `motor` | Абстракция `Motor`, PID, ограничитель скорости, драйверы DC/шагового/сервопривода | `include/cogitor/motor/`, `src/motor/` |
| `fs` | Единый API файловой системы, тома LittleFS и SPIFFS, SD-драйвер поверх `hal::Sdio` | `include/cogitor/fs/`, `src/fs/` |
| `app` | Жизненный цикл сервисов, переподключение и служебные отчёты, RPC и телеметрия моторов | `include/cogitor/app/`, `src/app/` |
| `adapters` | Опциональное преобразование каналов сессии в топики AliCloud Alink и ThingsBoard | `include/cogitor/adapters/`, `src/adapters/` |
| `ports` | Реализации HAL для host-тестов, Linux, STM32 и ESP32 | `ports/` |
| `integrations` | Сетевая интеграция netbridge для STM32 и ESP32 | `integrations/netbridge/` |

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
    Ota["cogitor_ota"] -.->|COGITOR_EXTRA_OTA=ON| Hal
    Ota -.->|COGITOR_EXTRA_OTA=ON, COGITOR_EXTRA_HTTP=ON| Http
    Ws["cogitor_ws"] -.->|COGITOR_EXTRA_WS=ON| Http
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
| `COGITOR_ENABLE_DTLS` | `OFF` | Включение DTLS-PSK через mbedTLS в host/Linux портах |
| `COGITOR_ADAPTER_ALICLOUD` | `OFF` | Сборка адаптера Alink |
| `COGITOR_ADAPTER_THINGSBOARD` | `OFF` | Сборка адаптера ThingsBoard |
| `COGITOR_EXTRA_HTTP` | `ON` | Сборка опционального нативного HTTP/1.1 клиента и сервера (`cogitor_http`) |
| `COGITOR_EXTRA_OTA` | `ON` | Сборка опционального OTA-extra (`cogitor_ota`); при `COGITOR_EXTRA_HTTP=ON` в неё также входит `HttpDownloader` |
| `COGITOR_EXTRA_WS` | `ON` | Сборка опционального WebSocket/SSE extra (`cogitor_ws`); требует `COGITOR_EXTRA_HTTP=ON`, иначе конфигурация завершается ошибкой |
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
| `COGITOR_MBEDTLS_INCLUDE_DIRS` | пусто | Каталоги заголовков mbedTLS при `COGITOR_ENABLE_DTLS=ON` |
| `COGITOR_MBEDTLS_LIBRARIES` | пусто | Библиотеки mbedTLS для линковки |

Цели ядра статически связываются в предсказуемую цепочку: `cogitor_app` зависит от `cogitor_iot` (а тот от `cogitor_mqtt`, `cogitor_coap`, `cogitor_hal`) и `cogitor_motor`. Адаптеры подключаются только при явном включении опций и линкуются с `cogitor_iot`; они не попадают в ядро приложения автоматически.

Цель `cogitor_http` (алиас `cogitor::http`) — независимый опциональный extra: она собирается при `COGITOR_EXTRA_HTTP=ON`, линкуется только с `cogitor::hal` и не входит в `cogitor_app`, `cogitor_iot` или адаптеры. HTTP-код не требует дополнительных зависимостей от платформы, поэтому цель одинаково собирается для host, Linux, STM32 и включается в ESP-IDF компонент опцией `COGITOR_EXTRA_HTTP`.

Цель `cogitor_ota` (алиас `cogitor::ota`) собирается при `COGITOR_EXTRA_OTA=ON`, линкуется с `cogitor::hal` и не входит в ядро приложения. Её движок (`manifest`, `target`, `updater`) не зависит от HTTP; только при `COGITOR_EXTRA_HTTP=ON` в цель добавляется `src/ota/http_downloader.cpp`, она линкуется с `cogitor::http` и публикует макрос `COGITOR_OTA_HAVE_HTTP=1`. Заголовок `cogitor/ota/ota.hpp` условно включает `http_downloader.hpp` по этому макросу.

Цель `cogitor_ws` (алиас `cogitor::ws`) собирается при `COGITOR_EXTRA_WS=ON`, линкуется с `cogitor::http` и не входит в ядро приложения. Она объединяет реализации `ws` (RFC 6455 handshake, framing, клиент и сервер поверх HTTP upgrade) и `sse` (`text/event-stream`: парсер, писатель, блокирующий клиент). При `COGITOR_EXTRA_WS=ON` и `COGITOR_EXTRA_HTTP=OFF` конфигурация CMake завершается фатальной ошибкой, поскольку upgrade-клиент и сервер используют `http::Client`/`http::Server`.

Цель `cogitor_fs` собирается всегда (в неё входит платформенно-независимый `SdCardBlockDevice`) и зависит от `cogitor_hal`. Бэкенды `LittleFsVolume` и `SpiffsVolume` подключаются опциями `COGITOR_FS_LITTLEFS` и `COGITOR_FS_SPIFFS`: в этом случае к сборке добавляется язык C для исходников файловых систем, а макросы `COGITOR_FS_HAVE_LITTLEFS`/`COGITOR_FS_HAVE_SPIFFS` публикуются для потребителей. Внешние исходники не копируются в репозиторий, а пути к ним передаются через CMake-кэш.

ESP32 собирается не корневым CMake, а как компонент ESP-IDF `ports/esp32/cogitor`: его `CMakeLists.txt` перечисляет исходники ядра, протоколов, IoT, моторов, приложений и платформенные реализации, а `MBEDTLS_PSK_MAX_LEN=64` задаётся для mbedTLS. Исходники HTTP подключаются в компонент опцией `COGITOR_EXTRA_HTTP` (по умолчанию `ON`), OTA — опцией `COGITOR_EXTRA_OTA` (по умолчанию `ON`), а WebSocket/SSE — опцией `COGITOR_EXTRA_WS` (по умолчанию `ON`, требует `COGITOR_EXTRA_HTTP=ON`); `http_downloader.cpp` и `COGITOR_OTA_HAVE_HTTP=1` появляются только при включённых обоих extra.

## 4. Модель исполнения

### 4.1 Единственный поток и кооперативный цикл

`core::Loop` хранит таймеры, список подписчиков системных событий и очередь отложенных вызовов (`post`). Платформенный порт поставляет `Loop::Hooks`: монотонные часы, ожидание следующего события, пробуждение цикла и примитивы блокировки. На встроенных портах ожидание может блокироваться до ближайшего таймера или входящего события, а `post()` безопасно пробуждает цикл из другого потока или ISR.

```mermaid
sequenceDiagram
    autonumber
    participant Entry as Точка входа
    participant NB as Netbridge
    participant SM as ServiceManager
    participant L as Loop
    participant IOS as IotService
    participant S as Session
    participant T as Transport
    participant P as MQTT / CoAP платформа

    Entry->>L: создание Loop(hal::loop_hooks())
    Entry->>SM: add(netbridge), add(IotService, depends_mask=1)
    SM->>NB: init() и start()
    SM->>IOS: init() и start()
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

`ServiceManager` упорядочивает жизненный цикл статически: слот может зависеть только от более ранних слотов, поэтому граф зависимостей ацикличен по построению. При ошибке `init()` или `start()` выполняется откат уже запущенных сервисов в обратном порядке.

```mermaid
stateDiagram-v2
    [*] --> Added
    Added --> Initialized: init = true
    Initialized --> Running: start = true
    Running --> Added: stop или shut_down
    Initialized --> Added: rollback
    Added --> Added: bring_up при зависимости не Running
```

### 4.2 Жизненный цикл подключения IotService

`app::IotService` связывает сетевые события, таймер цикла и `Session`:

- подписывается на `SystemEvent::NetUp` и `SystemEvent::NetDown`, а также периодически сверяет `net_up()` на случай пропущенного события;
- при старте и после восстановления сети инициирует `session.start()`;
- при неудачном старте применяет экспоненциальный backoff `retry_min_ms` → `retry_max_ms` (по умолчанию 1 с → 60 с);
- после `on_online` отправляет лог `online` и запрашивает NTP (если задан `epoch_clock`);
- периодически отправляет метрики (по умолчанию раз в 60 с) и повторяет NTP-синхронизацию (по умолчанию раз в 10 минут);
- сохраняет и вызывает ранее установленные колбэки `Session` (`on_online`, `on_offline`, `on_ntp_response`).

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

    P->>T: downlink a/res или ответ на GET /v1/a
    T-->>S: on_message(Channel::AttrResponse, json)
    S->>S: извлечение id и полезной нагрузки
    S-->>App: on_attribute_response(id, json)
```

Для неизвестного RPC-метода `Session` формирует ответ с кодом `404`; ошибки и коды результата передаются платформе в стандартном JSON-ответе.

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
- HTTP-код использует только фиксированные буферы и массивы: без `std::string`, динамических контейнеров, исключений, RTTI и изменяемых статиков. Ёмкости задаются макросами `COGITOR_HTTP_*` (см. [Бюджет памяти](#14-бюджет-памяти)); цель `cogitor_http` собирается с теми же встроенными флагами, что и ядро.

## 8. OTA-обновление (опциональный extra)

`ota` — опциональный extra, реализующий контракт Cogitor IoT OTA поверх `hal::BlockDevice` и абстрактного `Downloader`. Движок (`manifest`, `target`, `updater`) не зависит от HTTP и входит в цель `cogitor_ota`; HTTP-загрузчик `HttpDownloader` добавляется в неё только при `COGITOR_EXTRA_HTTP=ON` с публичным макросом `COGITOR_OTA_HAVE_HTTP=1`. Заголовок `cogitor/ota/ota.hpp` подключает все компоненты, включая `http_downloader.hpp` при наличии макроса.

Связь с протоколом обеспечивает `iot::Session`: uplink-методы `ota_version()`, `ota_query()`, `ota_progress()` публикуют `o/ver`, `o/q`, `o/p`, а колбэки `on_ota_update` и `on_ota_cancel` принимают `o/upd` и `o/can`. Прикладной код передаёт JSON манифеста в `ota::Updater`, транслирует `o/can` в опрос отмены и отправляет отчёты прогресса обратно через `ota_progress()`.

```mermaid
flowchart TB
    subgraph Input["Вход OTA"]
        Update["Session::on_ota_update<br/>o/upd JSON"]
        Cancel["Session::on_ota_cancel<br/>o/can"]
        Progress["Session::ota_progress<br/>o/p"]
    end
    subgraph Engine["cogitor_ota"]
        Manifest["parse_manifest · parse_url<br/>Manifest · Url"]
        Updater["Updater<br/>прогресс · отмена · SHA-256"]
        Downloader["Downloader<br/>интерфейс"]
        HttpDl["HttpDownloader<br/>если COGITOR_EXTRA_HTTP"]
        Target["FirmwareTarget<br/>интерфейс"]
        BlockTarget["BlockDeviceTarget<br/>erase → program → sync"]
    end
    Update --> Manifest --> Updater
    Updater --> Downloader
    Downloader -.-> HttpDl
    HttpDl --> Http["http::Client"]
    Http --> Stream["hal::Stream / TlsStream"]
    Updater --> Target
    Target -.-> BlockTarget
    BlockTarget --> Dev["hal::BlockDevice"]
    Cancel -.-> Updater
    Updater --> Progress
```

| Компонент | Назначение |
| --- | --- |
| `Manifest`, `Url`, `parse_manifest`, `parse_url` | Строгий разбор `o/upd` и URL прошивки в фиксированные структуры без динамической памяти |
| `is_valid_sha256_hex`, `sha256_matches` | Проверка 64-символьного hex и сравнение с `core::Sha256Digest` без учёта регистра |
| `Downloader`, `ChunkSink` | Абстракция потоковой загрузки: байты передаются в sink, при успехе возвращается заявленный `content_length` или `0` |
| `HttpDownloader` | `Downloader` поверх `http::Client`: GET, `Host` с IPv6-скобками и портом, только `200 OK`, без редиректов |
| `FirmwareTarget` | Контракт назначения образа: `begin(expected_size)`, `write(bytes)`, `finish()`, `abort()` |
| `BlockDeviceTarget` | Последовательная запись в выровненный регион `hal::BlockDevice`: стирание каждого затронутого блока перед первой записью, проверка размера и `sync()` |
| `Updater`, `UpdaterOptions` | Синхронный конвейер `parse → begin → download → checksum → finish` с прогрессом, отменой, лимитом образа и защитой от повторного входа |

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

`HttpDownloader` создаёт GET-запрос через `http::Client`, формирует `Host` (для IPv6 в скобках; порт добавляется только если он отличается от порта по умолчанию) и передаёт тело ответа в `ChunkSink`. Принимается только `200 OK`: иные статусы, включая редиректы, дают `IoError`, а тело не-`200` ответа не передаётся в sink. После успешного завершения `content_length` берётся из заголовка `Content-Length` (или `0`, если длина не задана, например для chunked/close-delimited); при любой ошибке `content_length` сбрасывается в `0`. Ошибка sink прерывает запрос и закрывает соединение. Для HTTPS вызывающий передаёт настроенный `hal::TlsStream`; загрузчик не выполняет TLS самостоятельно.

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
| Ошибка загрузчика, несовпадение размеров, пустой образ, превышение `max_image_bytes` | `DownloadFailed` | `-1` | `download failed` / `size mismatch` / `empty image` / `image too large` |
| Несовпадение SHA-256 | `ChecksumFailed` | `-2` | `sha256 mismatch` |
| Ошибка `begin`, `write` или `finish` target | `FlashFailed` | `-3` | `flash begin failed` / `flash write failed` / `flash finish failed` |
| Отмена до старта, после `begin`, во время чанка или перед коммитом | `Cancelled` | `-4` | `cancelled` |

Отмена опрашивается callback-функцией `function_ref<bool()>` в точках: перед стартом, после `begin`, перед каждым чанком и после завершения загрузки перед проверкой/коммитом. Callback прогресса и отмены очищаются после завершения или ошибки, поэтому экземпляр `Updater` можно использовать повторно; при этом `busy` защищает от реентерабельного вызова из callback прогресса.

**Интеграция с платформой.** `Updater` не содержит загрузчика образа в исполняемую прошивку и не управляет переключением банков: `BlockDeviceTarget` пишет сырой регион `hal::BlockDevice`, а для ESP-IDF или собственного bootloader платформа реализует `FirmwareTarget` поверх `esp_ota_*` или dual-bank механизма. Не следует направлять `BlockDeviceTarget` на раздел, из которого выполняется текущая прошивка, без поддержки переключения загрузчиком. Поле `force` разбирается и сохраняется, но решение о применении принимает приложение.

**Ограничения исполнения.** `Updater` и `HttpDownloader` не используют кучу, исключения, RTTI и потоки; все буферы фиксированы (`COGITOR_OTA_*`, `COGITOR_HTTP_*`). `install()` блокирует вызывающий поток на время сетевых операций, поэтому его запускают из задачи `core::Loop` или отдельного рабочего контекста платформы, не допуская одновременного использования одного `Updater`/`FirmwareTarget` из двух мест. Отмена не прерывает блокирующее чтение сокета мгновенно: она проверяется по мере поступления чанков; таймауты чтения задаются `http::ClientOptions`.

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

## 10. Подсистема моторов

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

## 11. Файловые системы и блочные носители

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
- **SPIFFS-конфигурация.** В `src/fs/spiffs_config/spiffs_config.h` включены `SPIFFS_HAL_CALLBACK_EXTRA`, `SPIFFS_CACHE`, `SPIFFS_PAGE_CHECK`, `SPIFFS_USE_MAGIC`/`SPIFFS_USE_MAGIC_LENGTH`, имена объектов до 128 байт; блокировка не требуется, так как том используется в потоке `core::Loop`. HAL-колбэки возвращают `SPIFFS_OK` (0) при успехе и отрицательный код при ошибке.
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

## 12. Платформенные порты

```mermaid
flowchart LR
    HAL["hal::Stream / Datagram / Tls / Storage / BlockDevice / Gpio / Uart / Spi / I2c / Pwm / Encoder / Sdio"]
    HOST["ports/host<br/>MemoryStorage · MemoryBlockDevice · FakeGpio/Uart/Spi/I2c<br/>TCP/UDP sockets · loop_hooks"]
    LINUX["ports/linux<br/>OS sockets · Storage · GPIO/UART/SPI/I2C/PWM/Encoder<br/>mbedTLS DTLS опционально"]
    STM32["ports/stm32<br/>CMSIS · GPIO/UART/SPI/I2C/PWM/Encoder/SDIO<br/>SD-карта через SdCardBlockDevice · FreeRTOS / lwIP опционально"]
    ESP["ports/esp32<br/>NVS · FlashBlockDevice · lwIP · esp-tls · GPIO/UART/SPI/I2C/PWM/Encoder/SDIO"]
    HOST -.-> HAL
    LINUX -.-> HAL
    STM32 -.-> HAL
    ESP -.-> HAL
```

| Порт | Подключение | Особенности |
| --- | --- | --- |
| `host` | `COGITOR_PORT_HOST=ON` (по умолчанию) | Детерминированные фейки GPIO/UART/SPI/I2C, `MemoryStorage` и `MemoryBlockDevice` (с инъекцией ошибок), POSIX-сокеты для TCP/UDP, `loop_hooks`; основа host-тестов |
| `linux` | Автоматически при `CMAKE_SYSTEM_NAME=Linux` | Реальные сокеты и системные драйверы для Debian/Ubuntu/Raspberry Pi OS; DTLS через `common/mbedtls_dtls.cpp` при `COGITOR_ENABLE_DTLS=ON`; SD-карта и файловые системы доступны через общий `cogitor_fs` |
| `stm32` | `COGITOR_PORT_STM32=ON` | ARM GNU Toolchain, CMSIS, STM32H743 (Cortex-M7, `fpv5-d16`) и STM32F407 (Cortex-M4, `fpv4-sp-d16`); опционально FreeRTOS и lwIP-сокеты; UART/SPI/PWM/Encoder/SDIO и др.; SD-карта подключается как `SdCardBlockDevice` поверх `hal::Sdio` |
| `esp32` | ESP-IDF компонент `ports/esp32/cogitor` | `NvsStorage` с отображением ключей в 15-символьные NVS-ключи, `FlashBlockDevice` поверх `esp_partition`, lwIP TCP/UDP, `esp-tls` (CA или PSK), GPIO/UART/SPI/I2C/PWM/Encoder/SDIO; SPIFFS включён по умолчанию, LittleFS — опцией `COGITOR_FS_LITTLEFS`, HTTP extra — опцией `COGITOR_EXTRA_HTTP` (по умолчанию `ON`), OTA extra — опцией `COGITOR_EXTRA_OTA` (по умолчанию `ON`) |

Требования к STM32-порту и netbridge задаются через CMake-переменные и toolchain-файл; пути к внешним SDK не зашиты в исходники и передаются извне (например, `COGITOR_NETBRIDGE_DIR`, `COGITOR_MBEDTLS_*`, каталоги CMSIS/FreeRTOS/lwIP через кэш CMake).

## 13. Интеграция netbridge

Netbridge предоставляет устройству сетевой интерфейс, поверх которого работают штатные сокеты и MQTT/CoAP. На ESP32 интеграция оформлена как сервис `app::NetbridgeEsp32`, на STM32 — как библиотека `cogitor_netbridge_stm32` с сервисом `app::NetbridgeStm32`.

```mermaid
flowchart LR
    subgraph Device["Устройство (STM32 или ESP32)"]
        App["NetbridgeExampleApp<br/>Loop · MqttTransport · Session · IotService"]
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

- **STM32.** `NetbridgeStm32` регистрирует socket-capable lwIP netif, работает в отдельной задаче FreeRTOS и требует `NO_SYS=0` и включённых сокетов lwIP. Требуется `COGITOR_PORT_STM32=ON`, `COGITOR_STM32_FREERTOS=ON`, `COGITOR_STM32_LWIP_SOCKETS=ON` и `COGITOR_NETBRIDGE_DIR`. Транспорт физического канала выбирается `NETLINK_TRANSPORT=uart|spi`; MAC-адрес выводится из уникального идентификатора STM32. Сервис поддерживает Wi-Fi-учётные данные, DHCP и отчёт о статусе ассоциации.
- **ESP32.** `NetbridgeEsp32` запускает `net::NetLinkTask`, поднимает `esp_netif` и назначает его интерфейсом по умолчанию, чтобы `hal::net_up()`, `hal::net_ip()` и сокетные адаптеры работали через bridged-канал. Сервис умеет настраивать и подключать Wi-Fi.
- **Порядок запуска.** В обоих примерах `ServiceManager` добавляет netbridge первым, а `IotService` — с маской зависимости `1u`. `IotService` получает `NetUp`/`NetDown` и не начинает подключение, пока сеть недоступна.
- **Пример приложения.** `examples/netbridge/netbridge_example_app.hpp` собирает `Loop`, `mqtt::Client`, `MqttTransport`, `Session` и `IotService`, регистрирует RPC `ping` и периодическую телеметрию.

## 14. Бюджет памяти

Значения по умолчанию задаются в корневом `CMakeLists.txt` и попадают в сгенерированный `cogitor/core/config_generated.hpp`; `include/cogitor/core/config.hpp` использует их, а при отсутствии заголовка — безопасные значения по умолчанию.

| Макрос | По умолчанию | Назначение |
| --- | --- | --- |
| `COGITOR_LOOP_MAX_TIMERS` | 8 | Активные таймеры `Loop` |
| `COGITOR_LOOP_MAX_POSTS` | 16 | Ёмкость очереди `Loop::post` |
| `COGITOR_LOOP_MAX_LISTENERS` | 8 | Подписчики системных событий |
| `COGITOR_JSON_MAX_DEPTH` | 8 | Глубина вложенности JSON |
| `COGITOR_APP_MAX_SERVICES` | 12 | Слоты `ServiceManager` |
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

## 15. Безопасность

- **CoAP по умолчанию использует DTLS-PSK.** Конструктор `CoapTransport(hal::DtlsDatagram&, ...)` требует `CoapSecurity::DtlsPsk`; обычный UDP возможен только через отдельный конструктор с `Datagram&` и явным `CoapSecurity::PlainUdp`.
- **Производные PSK.** Если `CoapTransportOptions::psk` не задан, ключом служат 64 ASCII-символа hex от `SHA-256(access_token)`; identity по умолчанию — `<product>.<device>`.
- **Plain CoAP — осознанный выбор.** В этом режиме токен передаётся в `Uri-Query` (`?token=...`); режим предназначен только для отладки или доверенных сетей и не включается автоматически.
- **TLS для MQTT.** `proto::mqtt::Client` работает поверх любого `hal::Stream`; в качестве потока можно передать `hal::TlsStream` с проверкой CA/SNI или PSK, не меняя транспорт и сессию.
- **TLS для HTTP.** `http::Client` и `http::Server` не реализуют TLS самостоятельно и работают поверх переданного `hal::Stream`; для HTTPS используется `hal::TlsStream` (CA/SNI или PSK). Сервер обрабатывает уже установленное соединение, поэтому приём сокетов, аутентификация и завершение TLS остаются за приложением и платформенным портом.
- **Целостность OTA и границы доверия.** `ota::Updater` проверяет SHA-256 всего образа до вызова `finish()`, а `parse_manifest()`/`parse_url()` строго валидируют поля и отклоняют не-URL режимы (включая `mqtt`), userinfo, фрагменты и недопустимые символы. Загрузчик принимает только `200 OK`, не следует редиректам и не передаёт тела неуспешных ответов в target. Для HTTPS используется `hal::TlsStream`; сам загрузчик TLS не реализует. SDK проверяет целостность, но не подпись и не защиту от отката версии: источник манифеста должен быть аутентифицирован сессией, а `max_image_bytes`, регион `BlockDeviceTarget` и проверка `size` ограничивают объём записи. `BlockDeviceTarget` не стирает данные при `abort()`; решение о применении и переключении банков остаётся за платформой/bootloader.
- **Строгий HTTP-фрейминг.** Дублирующиеся или конфликтующие `Content-Length`/`Transfer-Encoding`, неизвестные transfer coding, obs-fold и нестрогие переводы строк отклоняются; заголовки `Content-Length`, `Transfer-Encoding` и `Connection` принадлежат только клиенту/серверу. Лимиты `max_body_bytes`, размеров заголовков и маршрутов ограничивают расход памяти на недоверенный ввод. Это снижает поверхность атак класса request smuggling, но не заменяет аутентификацию и TLS на границе.
- **WebSocket handshake и кадры.** Клиент проверяет `Sec-WebSocket-Accept` как `Base64(SHA1(key + GUID))`, единственность `Upgrade`/`Sec-WebSocket-Accept`, HTTP/1.1 и отсутствие расширений; сервер принимает только GET/HTTP/1.1 с корректным `Host`, `Connection: upgrade`, `Upgrade: websocket`, версией `13` и каноническим ключом. Нарушения маскирования по роли, RSV-битов, канонических длин, control-кадров и UTF-8 завершаются протокольным close (`1002`/`1007`/`1009`), а сборка сообщений ограничена `COGITOR_WS_MAX_MESSAGE`. Расширения (включая compression) не поддерживаются; TLS для `wss://` обеспечивается передачей `hal::TlsStream`. Приложение отвечает за аутентификацию и авторизацию апгрейда в обработчике/маршруте.
- **SSE-ввод и вывод.** Парсер и клиент ограничивают длину строки, события, данных и id фиксированными ёмкостями и переходят в липкую ошибку при переполнении; `Writer` до записи отклоняет CR/LF/NUL, предотвращая инъекцию полей. `sse::Client` принимает только `200 OK` с медиатипом `text/event-stream`; для HTTPS используется `hal::TlsStream`. Содержимое событий остаётся недоверенными данными и должно валидироваться приложением.
- **Хранение секретов.** `hal::Storage` (NVS на ESP32, файловое/памятное хранилище на других портах) используется для конфигурации и учётных данных; ключи не выводятся в логи и не должны попадать в примеры и репозиторий.
- **Сверка времени.** NTP-смещение применяется только при настроенном `epoch_clock` и только если измеренный RTT не превышает 30 секунд; иначе ответ игнорируется.
- **Сетевые события.** `IotService` останавливает сессию при `NetDown`, сбрасывает NTP/метрики и возобновляет подключение с backoff после восстановления сети.

## 16. Тестирование и матрица сборок

Host-тесты не требуют оборудования: HAL-порты представлены фейками, а MQTT/CoAP-взаимодействие проходит через детерминированный `FakeStream` и управляемые часы. Интеграционные тесты MQTT, AliCloud и ThingsBoard поднимают реальные `Session`, `IotService`, транспорты и `MqttTransport`/`AlinkTransport`/`ThingsBoardTransport` поверх `FakeStream`, проверяя топики, форматы пакетов, RPC, атрибуты, NTP, логи, метрики, потерю связи, переподключение и остановку. Тесты HTTP работают поверх детерминированного `TestStream` с управляемыми чтениями, обрывами и ошибками записи и проверяют как точный проводной формат, так и сценарии клиент-сервер. Тесты OTA используют `FakeDownloader`, `FakeTarget`, `ScriptedBlockDevice`, `MemoryBlockDevice` и тот же `TestStream`: они покрывают разбор манифеста/URL, геометрию и ошибки блочного target, все исходы updater, отмену и повторное использование, а при `COGITOR_OTA_HAVE_HTTP` — HTTP-загрузчик и сквозной сценарий `Updater + HttpDownloader + BlockDeviceTarget`. Тесты WebSocket/SSE работают поверх того же `TestStream`: проверяются точный формат upgrade-запросов/ответов, кадры всех длин и ролей, фрагментация, protocol/close-коды, таймауты, handshake-ошибки клиента и сервера, SSE-парсер на границах чанков и все режимы фрейминга тела SSE-клиента.

| Тест | Что проверяет |
| --- | --- |
| `test_core`, `test_json`, `test_state_machine`, `test_loop` | Базовые контейнеры, JSON, `Result`, `StateMachine`, таймеры/подписки/`post` |
| `test_host`, `test_bus` | Host-порт и HAL-интерфейсы GPIO/UART/SPI/I2C/PWM/Encoder |
| `test_coap` | Кодек и клиент CoAP, Observe, Block1/Block2, ретрансмиссии |
| `test_mqtt` | Клиент MQTT 5, keepalive, QoS, подписки и интеграционный сценарий с `IotService` |
| `test_session`, `test_iot_service` | Сессия, RPC, атрибуты, NTP, логи, метрики, переподключение |
| `test_motor` | PID, `VelocityRamp`, DC/Stepper/Servo, `MotorService` и RPC моторов |
| `test_fs` | `MemoryBlockDevice`, SD-драйвер (SDHC/SDSC, последовательность команд, RMW, стирание, таймауты, ошибки шины), LittleFS и SPIFFS (общий набор операций, персистентность, форматирование, переполнение, повреждённый/пустой носитель, инъекция ошибок, валидация геометрии, интеграция с SD) |
| `test_http` | `Headers`, разбор/сериализация сообщений, `BodyReader`; `http::Client` (Host/фрейминг/keep-alive/валидация/1xx/сжатые и chunked ответы, ошибки, лимиты тела); `http::Server` (маршруты, 404/405/501/431/417/413/408, `Expect: 100-continue`, pipelining, чтение/отбрасывание тела, fixed/chunked/close-delimited ответы, HEAD/204/304, ограничения и некорректные вызовы API, roundtrip с клиентом) |
| `test_ota` | `parse_manifest`/`parse_url` (все поля, типы, переполнения, IPv6, порты, схемы, недопустимые символы), SHA-256 хелперы; `BlockDeviceTarget` (геометрия, границы региона, стирание/программирование/`sync`, ошибки, `abort`/повтор); `Updater` (успех, `progress_step`, неизвестный размер, `max_image_bytes`, несовпадения размеров и SHA, ошибки target/downloader, отмена во всех точках, `Busy`/реентерабельность, повторное использование); `HttpDownloader` (Host/порт/IPv6, 200/chunked/close-delimited/1xx, не-200 и редиректы, ошибки потока и sink, keep-alive) и сквозной сценарий OTA поверх `MemoryBlockDevice` |
| `test_ws` | HTTP upgrade (клиент/сервер, валидация запросов и ответов, сохранение байтов после 101, повторный `request()` → `Busy`); WS helpers (RFC accept-вектор, ключи, коды close); `ws::Connection` (все длины кадров, маскирование по роли, фрагментация, control-кадры между фрагментами, ping/pong, close handshake и эхо, UTF-8, protocol-коды `1002`/`1007`/`1009`, таймауты, обрыв потока); `WebSocketClient` и `WebSocketServer` (успешный handshake, subprotocol, все отклонения 400/405/426 и ошибки ответа 101); `sse::Parser` (BOM, CR/LF/CRLF через границы чанков, комментарии, многострочные data, id/retry, лимиты, липкие ошибки); `sse::Writer` (точный формат, инъекции, ошибки sink); `sse::Client` (chunked, Content-Length, close-delimited, trailers, таймаут простоя с продолжением, ошибки фрейминга и открытия, сброс состояния) |
| `test_alicloud` | Кодек Alink, темы, маппинг свойств/сервисов/desired/NTP/OTA и интеграционный сценарий |
| `test_thingsboard` | Standard/Short-топики, телеметрия, атрибуты, RPC и интеграционный сценарий |
| `test_linux` | Linux-порт: сокеты, storage, GPIO/UART/SPI/I2C/PWM/Encoder |
| Проверки заголовков | Каждый публичный заголовок (включая `http`, `ota`, `ws` и `sse`) и заголовки портов компилируются отдельно |

Типовые конфигурации сборки:

| Конфигурация | Ключевые параметры |
| --- | --- |
| Host | `COGITOR_PORT_HOST=ON`, `COGITOR_BUILD_TESTS=ON`, опционально адаптеры, HTTP, WebSocket/SSE и OTA extra (`COGITOR_EXTRA_HTTP=ON`, `COGITOR_EXTRA_WS=ON`, `COGITOR_EXTRA_OTA=ON` по умолчанию); проверены комбинации OTA без HTTP (`COGITOR_EXTRA_HTTP=OFF`), сборка без OTA (`COGITOR_EXTRA_OTA=OFF`), сборка без WebSocket/SSE (`COGITOR_EXTRA_WS=OFF`), сборка без HTTP и WebSocket/SSE (`COGITOR_EXTRA_HTTP=OFF`, `COGITOR_EXTRA_WS=OFF`) и фатальная ошибка конфигурации при `COGITOR_EXTRA_HTTP=OFF`, `COGITOR_EXTRA_WS=ON` |
| Host с файловыми системами | Дополнительно `COGITOR_FS_LITTLEFS=ON` + `COGITOR_LITTLEFS_DIR=<путь>`, `COGITOR_FS_SPIFFS=ON` + `COGITOR_SPIFFS_DIR=<путь>` |
| Linux | `CMAKE_SYSTEM_NAME=Linux`, `COGITOR_BUILD_TESTS=ON`; при необходимости `COGITOR_ENABLE_DTLS=ON` и `COGITOR_MBEDTLS_*` |
| STM32 bare-metal/FreeRTOS | `COGITOR_PORT_STM32=ON`, toolchain `arm-none-eabi.cmake`, выбор MCU H743/F407, опционально FreeRTOS и lwIP-сокеты |
| STM32 netbridge | Дополнительно `COGITOR_NETBRIDGE_STM32=ON`, `COGITOR_NETBRIDGE_DIR=<путь>`, `NETLINK_TRANSPORT=uart|spi` |
| ESP32 | ESP-IDF проект с компонентом `ports/esp32/cogitor`; пример `examples/netbridge/esp32` |
