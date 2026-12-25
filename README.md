# Cogitor IoT SDK

Встраиваемый C++20 SDK для устройств Cogitor IoT: единый протокол Cogitor IoT v1 поверх MQTT 5 и CoAP/DTLS-PSK, транспортно-независимая сессия, сервисный слой, управление моторами, файловые системы LittleFS/SPIFFS поверх flash и SD-карт, нативный HTTP/1.1 клиент и сервер, WebSocket/SSE и OTA-обновление как опциональные extra, порты host/Linux/STM32/ESP32 и интеграция с netbridge. Совместимые адаптеры AliCloud Alink и ThingsBoard подключаются опционально и не входят в ядро SDK.

```mermaid
flowchart LR
    Device["Устройство<br/>STM32 · ESP32 · Linux · host"] --> SDK["Cogitor IoT SDK<br/>app → iot → proto → hal → core"]
    SDK --> MQTT["MQTT 5<br/>Cogitor IoT v1"]
    SDK --> CoAP["CoAP / DTLS-PSK<br/>Cogitor IoT v1"]
    SDK -.-> ALI["AliCloud Alink<br/>опциональный адаптер"]
    SDK -.-> TB["ThingsBoard<br/>опциональный адаптер"]
    SDK -.-> HTTP["Native HTTP/1.1 client/server<br/>опциональный extra"]
    SDK -.-> OTA["OTA: manifest · SHA-256 · updater<br/>опциональный extra"]
    SDK -.-> WS["WebSocket (RFC 6455) · SSE<br/>опциональный extra"]
    MQTT --> Platform["IoT-платформа Cogitor"]
    CoAP --> Platform
```

## Возможности

- **Один протокол, разные транспорты.** `iot::Session` работает через абстрактный `iot::Transport`; реализации — `MqttTransport` и `CoapTransport`.
- **Совместимость с внешними платформами.** `adapter::alicloud::AlinkTransport` и `adapter::thingsboard::ThingsBoardTransport` переводят каналы сессии в родные топики Alink и ThingsBoard.
- **Без динамической памяти в ядре.** Ёмкости буферов и таблиц задаются на этапе сборки, `Result<T>` не использует исключения.
- **Кооперативная модель исполнения.** Один поток-владелец `core::Loop`; таймеры, события и RPC выполняются последовательно.
- **Сервисный слой.** `app::ServiceManager` управляет жизненным циклом, `app::IotService` — подключением, backoff, NTP, логами и метриками, `app::MotorService` — моторами через RPC.
- **Моторы.** `DcMotor`, `StepperMotor`, `ServoMotor` с PID, ограничением ускорения/скорости, энкодерами и телеметрией.
- **Файловые системы и блочные носители.** `hal::BlockDevice` абстрагирует flash и SD-карты; `fs::FileSystem` предоставляет единый API, `LittleFsVolume` и `SpiffsVolume` работают со статическими буферами, `SdCardBlockDevice` реализует SD-протокол поверх `hal::Sdio`. На ESP32 доступен `FlashBlockDevice` поверх раздела ESP-IDF, на host — детерминированный `MemoryBlockDevice`.
- **Нативный HTTP/1.1 extra.** `http::Client` и `http::Server` работают поверх `hal::Stream`/`hal::TlsStream`, поддерживают keep-alive, потоковые тела, chunked и trailers, `Expect: 100-continue`, а также строгую проверку фрейминга запросов и ответов. Компонент независим от ядра приложения и подключается опцией `COGITOR_EXTRA_HTTP`.
- **WebSocket/SSE extra.** `ws::Connection`, `ws::WebSocketClient` и `ws::WebSocketServer` реализуют RFC 6455 поверх `http::Client`/`http::Server` и `hal::Stream`: opening handshake, маскирование по роли, fragmentation, ping/pong, close handshake, UTF-8-проверку текста и фиксированную сборку сообщений. `sse::Parser`, `sse::Writer` и `sse::Client` работают с `text/event-stream`: BOM, CR/LF/CRLF, многострочные `data`, `id`, `retry`, chunked/Content-Length/close-delimited тела и повторные подключения. Extra подключается опцией `COGITOR_EXTRA_WS` (требует `COGITOR_EXTRA_HTTP=ON`).
- **OTA-обновление extra.** `ota::Updater`, `ota::BlockDeviceTarget` и опциональный `ota::HttpDownloader` реализуют контракт Cogitor IoT OTA (`o/ver`, `o/q`, `o/p`, `o/upd`, `o/can`): строгий разбор манифеста и URL, потоковую запись образа в `hal::BlockDevice`, проверку SHA-256 до `finish()`, прогресс и отмену при фиксированных буферах. Движок не зависит от HTTP; загрузчик добавляется при `COGITOR_EXTRA_HTTP=ON`, а весь extra подключается опцией `COGITOR_EXTRA_OTA`.
- **Порты и интеграции.** Детерминированный host-порт для тестов, Linux-порт, STM32 (CMSIS, FreeRTOS, lwIP), ESP-IDF компонент и netbridge для сетевого канала STM32/ESP32.

## Быстрый старт

Требуется CMake 3.20+ и компилятор с поддержкой C++20.

```bash
cmake -S . -B build/host -G Ninja
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

С опциональными адаптерами, файловыми системами, HTTP-, WebSocket/SSE- и OTA-extra:

```bash
cmake -S . -B build/host -G Ninja \
  -DCOGITOR_ADAPTER_ALICLOUD=ON \
  -DCOGITOR_ADAPTER_THINGSBOARD=ON \
  -DCOGITOR_EXTRA_HTTP=ON \
  -DCOGITOR_EXTRA_WS=ON \
  -DCOGITOR_EXTRA_OTA=ON \
  -DCOGITOR_FS_LITTLEFS=ON \
  -DCOGITOR_LITTLEFS_DIR=<путь-к-littlefs> \
  -DCOGITOR_FS_SPIFFS=ON \
  -DCOGITOR_SPIFFS_DIR=<путь-к-spiffs-src>
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

На Linux (Debian/Ubuntu/Raspberry Pi OS) порт Linux добавляется автоматически при `CMAKE_SYSTEM_NAME=Linux`; исполняемый файл тестов — `cogitor_tests_linux`.

## Документация

- [Архитектура SDK](docs/architecture.md) — слои, CMake-цели, модель исполнения, протоколы, адаптеры, нативный HTTP/1.1 extra, OTA-extra, WebSocket/SSE extra, моторы, файловые системы и блочные носители, порты, netbridge, бюджет памяти, безопасность и тестирование.

## Структура репозитория

| Путь | Назначение |
| --- | --- |
| `include/cogitor/core/` | `Loop`, `Result`, JSON, SHA-256, `StateMachine`, `function_ref`, фиксированные контейнеры |
| `include/cogitor/hal/` | Контракты платформы: потоки, датаграммы, TLS/DTLS, хранилище, `BlockDevice`, GPIO/UART/SPI/I2C/PWM/Encoder/SDIO, системные функции |
| `include/cogitor/fs/` | Контракт `FileSystem`, `LittleFsVolume`, `SpiffsVolume`, `SdCardBlockDevice` |
| `include/cogitor/proto/` | MQTT 5 и CoAP: типы, кодеки, клиенты |
| `include/cogitor/iot/` | Каналы, `Transport`, `Session`, `MqttTransport`, `CoapTransport` |
| `include/cogitor/http/` | Опциональный extra: `Headers`, `Request`/`Response`, `BodyReader`, `Client`, `Server` |
| `include/cogitor/ota/` | Опциональный extra: `Manifest`/`Url`, `Downloader`/`HttpDownloader`, `FirmwareTarget`/`BlockDeviceTarget`, `Updater` |
| `include/cogitor/ws/` | Опциональный extra: handshake, `Connection`, `WebSocketClient`, `WebSocketServer`, типы RFC 6455 |
| `include/cogitor/sse/` | Опциональный extra: `Parser`, `Writer`, `Client`, `EventView` для `text/event-stream` |
| `include/cogitor/motor/` | Интерфейс `Motor`, PID, `VelocityRamp`, драйверы моторов |
| `include/cogitor/app/` | `Service`, `ServiceManager`, `IotService`, `MotorService` |
| `include/cogitor/adapters/` | Опциональные адаптеры AliCloud Alink и ThingsBoard |
| `src/` | Реализации библиотечных целей, включая `src/http/`, `src/ota/`, `src/ws/`, `src/sse/`, `src/fs/` и `src/fs/spiffs_config/` |
| `ports/` | Порты `host`, `linux`, `stm32`, `esp32` (включая `MemoryBlockDevice` и `FlashBlockDevice`) |
| `integrations/netbridge/` | Интеграция netbridge для STM32 (CMake-цель) и ESP32 (ESP-IDF компонент) |
| `examples/netbridge/` | Примеры приложений STM32/ESP32 с `NetbridgeExampleApp` |
| `tests/` | Детерминированные host-тесты (включая `test_http`, `test_ota`, `test_ws`) и Linux-тесты |
| `cmake/` | Шаблон сгенерированного заголовка бюджета памяти `config_generated.hpp` |
