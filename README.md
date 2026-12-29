# Cogitor IoT SDK

**Языки / Languages:** **Русский** · [English](README.en.md)

Встраиваемый C++20 SDK для устройств Cogitor IoT: единый протокол Cogitor IoT v1 поверх MQTT 5 и CoAP/DTLS-PSK, транспортно-независимая сессия, сервисный слой, управление моторами, файловые системы LittleFS/SPIFFS поверх flash и SD-карт, нативный HTTP/1.1 клиент и сервер, WebSocket/SSE, OTA-обновление, LED-гирлянда, SPI-дисплей и платформенный сервис расширений как опциональные extra, порты host/Linux/STM32/ESP32, интеграция с netbridge, ESP-IDF компоненты `cogitor-*` с полноценным `idf.py menuconfig` и нативная конфигурация CMake (`ccmake`/`cmake-gui`/пресеты) для host/Linux/STM32. Совместимые адаптеры AliCloud Alink и ThingsBoard подключаются опционально и не входят в ядро SDK.

Embedded C++20 SDK for Cogitor IoT devices: a single Cogitor IoT v1 protocol over MQTT 5 and CoAP/DTLS-PSK, a transport-independent session, a service layer, motor control, LittleFS/SPIFFS file systems on top of flash and SD cards, a native HTTP/1.1 client and server, WebSocket/SSE, OTA updates, LED garlands, an SPI display and a platform extension service as optional extras, host/Linux/STM32/ESP32 ports, and netbridge integration. ESP-IDF components `cogitor-*` ship with full `idf.py menuconfig`; host/Linux/STM32 are configured with native CMake (`ccmake`/`cmake-gui`/presets). Compatible AliCloud Alink and ThingsBoard adapters are optional and stay outside the SDK core.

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
    SDK -.-> GARLAND["LED-гирлянда: WS2812 · эффекты · RPC<br/>опциональный extra"]
    SDK -.-> DISPLAY["SPI-дисплей: GC9A01 · ST7789 · шрифт<br/>опциональный extra"]
    MQTT --> Platform["IoT-платформа Cogitor"]
    CoAP --> Platform
```

## Возможности

- **Один протокол, разные транспорты.** `iot::Session` работает через абстрактный `iot::Transport`; реализации — `MqttTransport` и `CoapTransport`.
- **Совместимость с внешними платформами.** `adapter::alicloud::AlinkTransport` и `adapter::thingsboard::ThingsBoardTransport` переводят каналы сессии в родные топики Alink и ThingsBoard.
- **Без динамической памяти в ядре.** Ёмкости буферов и таблиц задаются на этапе сборки, `Result<T>` не использует исключения.
- **PSRAM и внешняя RAM.** `cogitor/hal/mem.hpp` даёт переносимый выбор места аллокации (`MemPlace::PreferPsram`/`Internal`/`Psram`, `malloc_place`/`calloc_place`/`free_place`, RAII `MemBuf`, `construct_place`/`destroy_place`, `cap_without_psram`) и макрос `COGITOR_PSRAM_BSS` для статических объектов. На ESP32 размещение идёт через `heap_caps_*`, Kconfig `CONFIG_COGITOR_PREFER_PSRAM`/`CONFIG_COGITOR_PSRAM_BSS` (`EXT_RAM_BSS_ATTR`), на STM32 — через `COGITOR_PREFER_PSRAM`/`COGITOR_STM32_PSRAM_BSS` (секция `.psram`) и регистрируемый приложением регион (`MemArena`, `hal::stm32::psram_register_region`); на host PSRAM симулируется детерминированным `MemArena`. `HeapMetrics` публикует метрики кучи, DRAM (`freeDram`, `minFreeDram`, `largestFreeDramBlock`, `totalDram`) и PSRAM (`freePsram`, `minFreePsram`).
- **Кооперативная модель исполнения.** Один поток-владелец `core::Loop`; таймеры, события и RPC выполняются последовательно.
- **Сервисный слой.** `app::ServiceManager` управляет жизненным циклом и находит сервис по типу через `get<T>()` без RTTI, `app::IotService` — подключением, backoff, NTP, логами и метриками сессии, `app::MetricsService` — метриками устройства, `app::MotorService` — моторами через RPC.
- **Метрики устройства.** `hal::MetricsSource` добавляет поля в телеметрийный кадр `app::MetricsService` (`uptimeSeconds` плюс источники): `hal::esp32::HeapMetrics` (куча, DRAM и PSRAM), `hal::esp32::WifiSta` (ассоциация, RSSI, канал, SSID, IP) и `app::NetbridgeMetrics` (готовность и скорость netlink, Wi-Fi моста, счётчики и heap моста).
- **Моторы.** `DcMotor`, `StepperMotor`, `ServoMotor` с PID, ограничением ускорения/скорости, энкодерами и телеметрией.
- **Файловые системы и блочные носители.** `hal::BlockDevice` абстрагирует flash и SD-карты; `fs::FileSystem` предоставляет единый API, `LittleFsVolume` и `SpiffsVolume` работают со статическими буферами, `SdCardBlockDevice` реализует SD-протокол поверх `hal::Sdio`. На ESP32 доступен `FlashBlockDevice` поверх раздела ESP-IDF, на host — детерминированный `MemoryBlockDevice`.
- **Нативный HTTP/1.1 extra.** `http::Client` и `http::Server` работают поверх `hal::Stream`/`hal::TlsStream`, поддерживают keep-alive, потоковые тела, chunked и trailers, `Expect: 100-continue`, а также строгую проверку фрейминга запросов и ответов. Компонент независим от ядра приложения и подключается опцией `COGITOR_EXTRA_HTTP`.
- **WebSocket/SSE extra.** `ws::Connection`, `ws::WebSocketClient` и `ws::WebSocketServer` реализуют RFC 6455 поверх `http::Client`/`http::Server` и `hal::Stream`: opening handshake, маскирование по роли, fragmentation, ping/pong, close handshake, UTF-8-проверку текста и фиксированную сборку сообщений. `sse::Parser`, `sse::Writer` и `sse::Client` работают с `text/event-stream`: BOM, CR/LF/CRLF, многострочные `data`, `id`, `retry`, chunked/Content-Length/close-delimited тела и повторные подключения. Extra подключается опцией `COGITOR_EXTRA_WS` (требует `COGITOR_EXTRA_HTTP=ON`).
- **OTA-обновление extra.** `ota::Updater`, `ota::BlockDeviceTarget` и опциональный `ota::HttpDownloader` реализуют контракт Cogitor IoT OTA (`o/ver`, `o/q`, `o/p`, `o/upd`, `o/can`): строгий разбор манифеста и URL, потоковую запись образа в `hal::BlockDevice`, проверку SHA-256 до `finish()`, прогресс и отмену при фиксированных буферах. Движок не зависит от HTTP; загрузчик добавляется при `COGITOR_EXTRA_HTTP=ON`, а весь extra подключается опцией `COGITOR_EXTRA_OTA`. Мост `app::OtaService` (там же, при `COGITOR_EXTRA_OTA=ON`) забирает `Session::on_ota_update`/`on_ota_cancel`: разбирает манифест в транспортном колбэке, ставит установку в очередь `Loop`, пропускает уже установленную версию без `force`, качает `Session::poll(0)` из колбэка отмены, чтобы `o/can` пришёл и во время загрузки, и после успеха сообщает версию и вызывает `on_installed` (обычно обёртку перезагрузки). `IotService` с заданным `IotServiceOptions::fw_version` отправляет версию при каждом подключении — этим платформа заполняет `fw_version` устройства и запускает auto-OTA. Для ESP-IDF цель переключения слота готова в порту: `ota::esp32::EspOtaTarget` (компонент `cogitor-esp32` при `CONFIG_COGITOR_EXTRA_OTA`) пишет образ через `esp_ota_*` и фиксирует его как загрузочный раздел; нужна таблица разделов с двумя app-слотами — готовые есть и для залоченной платы (`partitions_secure.csv`), и для обычной без Secure Boot (`partitions_ota.csv` через `sdkconfig.defaults.slots`). Шаг `-1` в `o/upd` приходит с классом причины (`HTTP 404`, `host not found`, `connect timeout`, `TLS certificate not trusted`), а не с голым `download failed`. `BlockDeviceTarget` остаётся переносимым вариантом для собственного bootloader.
- **LED-гирлянда extra.** `hal::LedStrip` абстрагирует адресные WS2812-ленты (на ESP32 — RMT TX), `garland::LedStripService` управляет несколькими лентами через RPC (`led_attach`, `led_detach`, `led_list`, `set_led`), а `garland::GarlandService` хранит JSON-конфигурацию в `hal::Storage`, планирует кадры на `Loop`, поддерживает 19 эффектов, окна тишины/активности, автоматическую смену и RPC `garland.get`/`garland.set`. Extra подключается опцией `COGITOR_EXTRA_GARLAND` (включается также в `examples/cogitor-iot-garland`).
- **Платформенные расширения (applets).** `extensions::ExtensionService` публикует список приложений устройства в атрибутах (`features: ["extensions","rpc"]`, `transport`, `apps`) и обслуживает RPC `extension` (`list`, `info`, `config-get`, `config-set`, `start`, `stop`, `restart`, `transport.set`, `status`). Манифест описывает поля конфигурации для UI платформы, а `set_config` сохраняет изменения в `hal::Storage`. Desired-атрибуты с ключом имени расширения проходят тот же путь, что и `config-set`, и результат возвращается в reported (`on_attribute_update` подключается к `Session`). Extra подключается опцией `COGITOR_EXTRA_EXTENSIONS`.
- **SPI-дисплей extra.** `display::Lcd` — драйвер RGB565-панелей GC9A01 и ST7789 поверх `hal::Spi`/`hal::Gpio`: инициализация контроллера, окна и отсечение, заливка, битмапы, пиксели, текст шрифтом 8×8, пакетная передача через фиксированный буфер, RGB565 и дизеринг Байера. `display::esp32::Esp32Lcd` — обёртка платы ESP32 с пинами и контроллером из Kconfig/menuconfig. Extra подключается опцией `COGITOR_EXTRA_DISPLAY`.
- **Нативная конфигурация сборки.** Для ESP-IDF SDK поставляется набор самодостаточных компонентов `ports/esp32/components/cogitor-*`; новый ESP-IDF-проект получает их через компонентный менеджер (`git:` + `path:` в `idf_component.yml`) или подключает локальный checkout через `EXTRA_COMPONENT_DIRS`, объявляет нужные `cogitor-*` в зависимостях/`REQUIRES`, а параметры настраивает штатным `idf.py menuconfig` (меню `Cogitor IoT SDK` из `Kconfig.projbuild`). Для host/Linux/STM32 используется тот же набор `COGITOR_*` как обычные CMake-опции: интерактивно через `ccmake`/`cmake-gui` или пресетами `CMakePresets.json`; Python-обёртки не требуется.
- **Прошивка ESP32 с Secure Boot / Flash Encryption.** Для уже переведённой в Secure Boot v2 + Flash Encryption платы ESP32 предусмотрены опциональный профиль `sdkconfig.defaults.secure` с совместимой таблицей разделов `partitions_secure.csv` и переносимый `tools/cogitor_flash_secure.py`: проверка ключа по digest, подпись RSA-PSS, верификация и запись приложения в OTA-раздел с `--no-stub --encrypt`. Обычные платы продолжают собираться и прошиваться штатным `idf.py flash`.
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

### Внешние деревья и тулчейн

Сборка ничего не скачивает: для embedded-проекта тихая загрузка TLS-библиотеки на
configure недопустима. Вместо этого `deps.lock` хранит по строчке на каждое внешнее дерево,
тулчейн и образ контейнера (origin, ref, commit, sha256, контрольные файлы), а
`tools/ci/deps.sh` — по требованию человека или workflow — приносит дерево в `deps/` и
печатает путь, который и передаётся CMake:

```bash
sh tools/ci/deps.sh check            # валидность замка: офлайн, без сети
sh tools/ci/test_deps.sh             # 100 самопроверок fetcher'а на локальных фикстурах
sh tools/ci/deps.sh ensure fs        # littlefs + SPIFFS
sh tools/ci/deps.sh ensure stm32     # Arm GCC 15.2.1 (xPack) + CMSIS core/h7/f4
sh tools/ci/deps.sh ensure example   # FreeRTOS, lwIP, mbedTLS, netbridge + тулчейн
eval "$(sh tools/ci/deps.sh env arm-gnu-linux)"   # ARM_GNU_TOOLCHAIN_PATH + PATH

cmake -S . -B build/host -G Ninja -DCOGITOR_FS_LITTLEFS=ON \
  -DCOGITOR_LITTLEFS_DIR="$(sh tools/ci/deps.sh path littlefs)" \
  -DCOGITOR_FS_SPIFFS=ON -DCOGITOR_SPIFFS_DIR="$(sh tools/ci/deps.sh path spiffs/src)"
```

`ensure` идемпотентен и сверяется с замком: сдвинувшийся tag или зеркало, разошедшееся с
origin, — ошибка, а не тихая подмена. `policy = head` разрешён там, где репозиторий
намеренно идёт за веткой (CMSIS `master`, `master` netbridge): расхождение публикуется
предупреждением. Деревья в замке проверяются теми же `probe`-файлами, что смотрит CMake,
поэтому удовлетворённый `ensure` не может оставить дерево, на котором configure упадёт.
Переменные окружения: `COGITOR_DEPS_DIR`, `COGITOR_DEPS_LOCK`, `DEPS_OFFLINE=1`,
`DEPS_SKIP_MIRROR=1`, `DEPS_DIR_<ID>` (чужой checkout используется как есть и никогда не
перезаписывается), `GIT_DEPTH`.

На Linux (Debian/Ubuntu/Raspberry Pi OS) порт Linux добавляется автоматически при `CMAKE_SYSTEM_NAME=Linux`; исполняемый файл тестов — `cogitor_tests_linux`.

Нативный выбор компонентов и параметров сборки без Python-скриптов:

```bash
# Пресеты: host (тесты), host-garland (тесты + гирлянда и дисплей), stm32-h743 / stm32-f407
cmake --list-presets
cmake --preset host
cmake --build --preset host
ctest --preset host

# Интерактивное меню в терминале (или cmake-gui -S . -B build/host)
ccmake -S . -B build/host
```

`CMakePresets.json` задаёт готовые конфигурации для Windows/MinGW: `host`, `host-garland` и кросс-сборку `stm32-h743`/`stm32-f407` (для STM32 перед конфигурацией задайте `COGITOR_STM32_CMSIS_INCLUDE_DIRS`; при необходимости `COGITOR_STM32_FREERTOS`, `COGITOR_STM32_LWIP_SOCKETS`, `COGITOR_MBEDTLS_*`). На Linux порт `ports/linux` подключается автоматически при `CMAKE_SYSTEM_NAME=Linux`; там используйте `ccmake`/`cmake-gui` или явный генератор, например `cmake -S . -B build/host -G Ninja`.

### ESP-IDF: компоненты `cogitor-*`

SDK поставляется как набор самодостаточных ESP-IDF-компонентов в `ports/esp32/components/`: `cogitor-core`, `cogitor-mqtt`, `cogitor-coap`, `cogitor-iot`, `cogitor-motor`, `cogitor-app`, `cogitor-fs`, `cogitor-http`, `cogitor-ota`, `cogitor-ws`, `cogitor-garland`, `cogitor-display`, `cogitor-extensions`, `cogitor-esp32`. У каждого компонента собственные `src/`, нужные `include/`, `CMakeLists.txt` и `idf_component.yml`, поэтому проект может получать их штатным компонентным менеджером по `git:` + `path:` из `idf_component.yml`. Новый проект создаётся обычным образом (`idf.py create-project ...`), и в его `main/idf_component.yml` перечисляются нужные компоненты (транзитивные зависимости подтягиваются автоматически):

```yaml
dependencies:
  cogitor-core:
    git: https://github.com/darvik80/cogitor-iot-sdk.git
    path: ports/esp32/components/cogitor-core
    version: master
  cogitor-iot:
    git: https://github.com/darvik80/cogitor-iot-sdk.git
    path: ports/esp32/components/cogitor-iot
    version: master
  # ... остальные нужные компоненты: cogitor-esp32, cogitor-app и т.д.
```

Для локальной работы с checkout'ом SDK тот же проект можно собрать без загрузки из git — добавив каталог компонентов в `CMakeLists.txt`:

```cmake
set(COGITOR_SDK_DIR "<путь-к-cogitor-iot-sdk>" CACHE PATH "Cogitor IoT SDK root")
set(EXTRA_COMPONENT_DIRS "${COGITOR_SDK_DIR}/ports/esp32/components")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(my_device)
```

В `main/CMakeLists.txt` проект перечисляет нужные компоненты в `REQUIRES` (например, `cogitor-core cogitor-iot cogitor-app cogitor-esp32`), а в `main/` может положить собственный `Kconfig.projbuild` с параметрами прошивки. Подключение к сети тоже берёт на себя порт: `hal::esp32::WifiSta` поднимает STA-интерфейс (`esp_netif`, event loop, авто-переподключение), а `hal::wait_link(link, timeout_ms)` ждёт получение IP — приложению не нужно работать с `esp_wifi` напрямую. Выбор extra, подсистем и буферов выполняется в `idf.py menuconfig` в меню `Cogitor IoT SDK` (`Extras and filesystems`, `Memory and buffers`, `LED strip and garland`, `SPI LCD display`); при включённом SPIRAM в `Memory and buffers` появляются `CONFIG_COGITOR_PREFER_PSRAM` и `CONFIG_COGITOR_PSRAM_BSS`. Для гирлянды включите `CONFIG_COGITOR_EXTRA_GARLAND` и `CONFIG_COGITOR_EXTRA_EXTENSIONS`. Готовый пример такого проекта — [`examples/cogitor-iot-garland`](examples/cogitor-iot-garland/README.md): подключение к IoT-платформе через MQTT/TLS и управление мигающими лентами (GPIO16 × 8 и GPIO17 × 8) из платформы через RPC `extension`.

### ESP32 с Secure Boot / Flash Encryption

Secure Boot не обязателен для SDK: обычная плата собирается с `sdkconfig.defaults` и прошивается через `idf.py flash`. Если плата уже переведена в Secure Boot v2 + Flash Encryption и работает в Secure Download Mode, обычный `idf.py flash` не подходит — нужен подписанный образ и запись с `--encrypt`. Готовый профиль сборки и таблица разделов лежат в `examples/netbridge/esp32/sdkconfig.defaults.secure` и `examples/netbridge/esp32/partitions_secure.csv` (16 МБ flash, разделы `ota_0`/`ota_1` со смещением `0x20000`, таблица разделов на `0x10000`).

Профиль написан для обычного ESP32: RSA Secure Boot v2 есть только у кристаллов ревизии v3.0 (ECO3) и новее, поэтому в нём стоит `CONFIG_ESP32_REV_MIN_3=y`. Без этого минимума Kconfig не может выбрать v2, `CONFIG_SECURE_BOOT_V2_ENABLED` молча отбрасывается, и сборка уезжает в Secure Boot v1 — который требует публичный ключ верификации на этапе конфигурации, потому что встраивает его, а не digest. Для ESP32-S3 эта строка не нужна (там RSA v2 доступен всегда) и не является его символом; профиль garland лежит отдельно, в `examples/cogitor-iot-garland/sdkconfig.defaults.secure`.

Сборка приложения под обычный ESP32 с этим профилем:

```bash
cd examples/netbridge/esp32
idf.py -B ../../../build/esp32-secure \
  -D COGITOR_NETBRIDGE_DIR=<путь-к-netbridge> \
  -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.secure" \
  set-target esp32
idf.py -B ../../../build/esp32-secure build
cd ../../..
```

`sdkconfig.defaults*` засеивают только новый `sdkconfig`: уже существующий файл побеждает, поэтому `SDKCONFIG` в CI указывают на сборочный каталог, а не на корень примера.

Профиль включает `CONFIG_SECURE_BOOT` и `CONFIG_SECURE_FLASH_ENC_ENABLED`, но не хранит ключи и не подписывает образ автоматически: сборка выдаёт обычный `unsigned` app, а подпись и прошивка выполняются отдельным инструментом:

```bash
python tools/cogitor_flash_secure.py \
  --app build/esp32-secure/cogitor_netbridge_esp32_example.bin \
  --key <private-key.pem> \
  --key-digest <digest.bin> \
  --partitions examples/netbridge/esp32/partitions_secure.csv \
  --port <PORT>
```

Запускайте команду из окружения ESP-IDF (тогда `IDF_PATH` и `IDF_PYTHON_ENV_PATH` уже заданы) либо передайте `--idf-path <IDF_PATH>` и `--python <IDF-python>`. Инструмент:

- проверяет, что ключ соответствует digest (`--key-digest`, рекомендуется), и останавливается до подписи при несовпадении;
- подписывает app через `espsecure.py sign_data --version 2` в `<app>-signed.bin` и проверяет подпись `verify_signature`;
- пишет подписанный образ в `ota_0` (`0x20000`) через `esptool.py --no-stub --encrypt` и делает hard reset;
- при необходимости `--erase-otadata` стирает `otadata` перед записью, чтобы загрузчик выбрал `ota_0`; по умолчанию `otadata` не трогается;
- `--erase-nvs` опционально стирает раздел `nvs` перед записью (удаляет сохранённые настройки); это нужно, например, при переходе на образ SDK с платы, где прежняя прошивка использовала NVS-шифрование со своим `nvs_key`, — тогда указывайте `--erase-otadata --erase-nvs` (или прошивайте в активный слот через `--partition ota_1`);
- поддерживает `--sign-only` и `--dry-run`, `--addr <hex>` для ручного адреса и `--partition <name>` для выбора другого OTA-слота из таблицы.

Инструмент обновляет только app-раздел и **не** трогает bootloader и partition table; для их обновления нужна отдельная подписанная процедура. eFuse-биты Secure Boot, Flash Encryption и Secure Download Mode необратимы: **сбросить плату обратно в обычный незащищённый режим нельзя**. Без ключа, соответствующего прошитому digest, плата не примет новый образ; потеря обоих ключей означает невозможность UART-обновления. Приватные ключи и digest хранятся вне репозитория и не коммитятся.

### STM32H743: MQTTS и встроенная веб-панель

`examples/netbridge/stm32` — самостоятельный CMake-проект (продуктовая прошивка подключает
SDK так же): узел выходит на платформу по **MQTTS** (TLS 1.2, закреплённый CA платформы)
через ESP32-мост netbridge по USART3 или SPI2 и одновременно отдаёт статусную страницу по
HTTP на порту 80. TLS не опционален: порт 1883 отвергается `static_assert`, а без CA узел
не подключается, вместо того чтобы молча уйти в plaintext. Порт
`cogitor::hal::mbedtls::TlsStream` включается `COGITOR_STM32_TLS=ON`; абстракции слушающего
сокета в HAL нет, поэтому `bind`/`accept` лежат в `net/tcp_listener.hpp`.

```bash
sh tools/ci/deps.sh ensure example          # FreeRTOS, lwIP, mbedTLS, CMSIS, netbridge + Arm GCC
eval "$(sh tools/ci/deps.sh env arm-gnu-linux)"    # под Windows — arm-gnu-windows
cmake -S examples/netbridge/stm32 -B build/stm32-netbridge -G Ninja \
  -DARM_GNU_TOOLCHAIN_PATH="$ARM_GNU_TOOLCHAIN_PATH" \
  -DCOGITOR_FREERTOS_DIR="$(sh tools/ci/deps.sh path freertos)" \
  -DCOGITOR_LWIP_DIR="$(sh tools/ci/deps.sh path lwip)" \
  -DCOGITOR_MBEDTLS_DIR="$(sh tools/ci/deps.sh path mbedtls)" \
  -DCOGITOR_NETBRIDGE_DIR="$(sh tools/ci/deps.sh path netbridge)" \
  -DCOGITOR_STM32_CMSIS_INCLUDE_DIRS="$(sh tools/ci/deps.sh path cmsis_core/CMSIS/Core/Include);$(sh tools/ci/deps.sh path cmsis_device_h7/Include)" \
  -DCOGITOR_EXAMPLE_HOST=<host> -DCOGITOR_EXAMPLE_PRODUCT_ID=Main \
  -DCOGITOR_EXAMPLE_DEVICE_ID=<device> -DCOGITOR_EXAMPLE_CA_FILE=<ca.pem>
cmake --build build/stm32-netbridge            # .elf/.bin/.hex + размеры
cmake --build build/stm32-netbridge --target flash
```

Токен устройства и Wi-Fi пароль в репозитории не лежат: они приходят из переменных окружения
(`COGITOR_EXAMPLE_ACCESS_TOKEN`, `COGITOR_EXAMPLE_WIFI_PASSWORD`) или из каталога сборки.
Сектор `0x081E0000` (DeviceSecrets/FlashConfig) защищён самим линкер-скриптом: `FLASH`
ограничен 1920 КиБ, поэтому образ физически не может на него лечь, а цель `flash` не делает
полной стирания. HTML-страница и JSON-рендер не зависят от платы и полностью покрыты
host-тестом `tests/test_stm32_web.cpp` (200/404/405/HEAD, 503 без источника статуса, 500 и
счётчик отказов, когда статус не влез в scratch, экранирование JSON).

Подробности — в [`examples/netbridge/stm32/README.md`](examples/netbridge/stm32/README.md)
и [README.en.md](examples/netbridge/stm32/README.en.md).

## CI

- `.github/workflows/ci.yml` — первым идёт job `deps`: `deps.sh check` и 100 офлайн-проверок `test_deps.sh`, чтобы ошибка в замке была видна до того, как первая сборка заплатит за неё временем. Дальше — порты без оборудования: host-матрица по всем документированным комбинациям опций (default, OTA off, HTTP/WS off, WS off, garland+display, адаптеры, `COGITOR_PREFER_PSRAM`) с `ctest`, Linux-порт (`CMAKE_SYSTEM_NAME=Linux`), host с littlefs/SPIFFS (SPIFFS — `pellepl/spiffs`, `spiffs/spiffs` на GitHub больше нет и отдаёт 404) и негативные проверки конфигурации (`COGITOR_EXTRA_WS` без HTTP, `COGITOR_FS_LITTLEFS` без `COGITOR_LITTLEFS_DIR` обязаны падать на configure). Отдельная matrix job кросс-собирает `ports/stm32` для H743/F407 с выключенным и включённым PSRAM против CMSIS-заголовков ST. Job `stm32-netbridge-example` собирает `examples/netbridge/stm32` против чистых апстримовых деревьев (FreeRTOS, lwIP, mbedTLS, CMSIS, netbridge) и проверяет готовый образ: TLS в нём действительно есть (по символам `mbedtls_ssl_handshake`/`mbedtls_x509_crt_parse`), и его верх не задевает сектор `0x081E0000`. Одноразовый CA в job генерируется именно поэтому: с пустым CA компилятор выбрасывает весь TLS-стек мёртвым кодом, и проверка была бы тривиально зелёной.
- `.github/workflows/esp32.yml` — примеры в контейнере `espressif/idf:release-v5.5`, каждый job начинает с `deps.sh verify idf` (образ обязан совпасть с `[idf]`, иначе CI собирается под другой IDF, чем заявлено): `examples/cogitor-iot-garland` с профилями base/CoAP/OTA/OTA-CA-bundle/OTA-slots/OTA-slots-bundle/PSRAM/PSRAM-BSS; каждый OTA-профиль накладывается слоем вместе с таблицей из двух app-слотов — `sdkconfig.defaults.secure` + `partitions_secure.csv` для залоченной платы и `sdkconfig.defaults.slots` + `partitions_ota.csv` для обычной, поэтому OTA работает и без Secure Boot. Шаг сборки job `netbridge` передаёт `-DSDKCONFIG`, чтобы изолировать конфигурации профилей матрицы, а само дерево netbridge приходит из `deps.sh ensure netbridge` и подставляется как `deps.sh path netbridge`. Эта job собирается под обычный `esp32` (матрица garland — `esp32s3`) с профилем `sdkconfig.defaults.secure` и проверяет разрешённый `sdkconfig`: профиль должен дать именно RSA Secure Boot v2 (`CONFIG_ESP32_REV_MIN=3`, `CONFIG_SECURE_BOOT_V2_ENABLED=y`, `CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME=y`, v1 выключен), а не молча уехать в v1.
- секреты в CI не участвуют: в репозитории нет ни токенов, ни ключей подписи, ни Wi-Fi-паролей, поэтому gate для ESP32 — компиляция, линковка и fit в разделы; поведение на плате проверяется локально (`tools/cogitor_flash_secure.py`).
- версии внешнего кода (образ IDF, CMSIS, littlefs, SPIFFS, FreeRTOS, lwIP, mbedTLS, netbridge, сам Arm GCC) закреплены не в workflow, а в `deps.lock`; job'ы только зовут `tools/ci/deps.sh ensure <set>` и подставляют `path` в configure и в файлы окружения runner'а, так что GitHub- и Gitea-копии CI не могут разойтись в пинах (`env` для workflow не используется: он печатает строки `export` с кавычками — они переживают `eval`, но env-файл runner'а хранит текст строки дословно, и кавычки остались бы частью значения). Образ IDF при этом проверяется изнутри: `deps.sh verify idf` сравнивает версию запущенного контейнера с `[idf]`. SPIFFS берётся из `pellepl/spiffs` и запинен на тот же commit, который ESP-IDF держит submodule-ом `components/spiffs/spiffs`, — то есть CI собирает ровно тот код, на который ESP32-порт указывает по умолчанию через `CONFIG_COGITOR_FS_SPIFFS`; путь `spiffs/spiffs` больше не существует (404).
- компилятор в CI больше не ставится apt'ом: xPack-arm-none-eabi-gcc 15.2.1 берётся из замка по sha256, потому что опубликованные размеры образов и список warning'ов относятся к одному кодогенератору, а незаданный `gcc-arm-none-eabi` меняет его молча при каждой пересборке образа runner'а. Локальная кросс-сборка тем же apt-путём требует C++-заголовки цели: `gcc-arm-none-eabi` их не устанавливает, нужен `libstdc++-arm-none-eabi-newlib`.

Локально то же самое, что делают host-job'ы:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCOGITOR_BUILD_TESTS=ON -DCOGITOR_PORT_HOST=ON \
  -DCOGITOR_EXTRA_HTTP=ON -DCOGITOR_EXTRA_WS=ON -DCOGITOR_EXTRA_OTA=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

## Документация

- [English documentation](README.en.md) — полный перевод этого файла.
- [Архитектура SDK на английском](docs/architecture.en.md) — полный перевод документа об архитектуре.
- [Архитектура SDK](docs/architecture.md) — слои, CMake-цели, модель исполнения, протоколы, адаптеры, нативный HTTP/1.1 extra, OTA-extra, WebSocket/SSE extra, LED-гирлянда, SPI-дисплей и сервис расширений, Kconfig/CMake-конфигурация, моторы, файловые системы и блочные носители, порты, netbridge, бюджет памяти, безопасность и тестирование.
- [ESP-IDF пример cogitor-iot-garland](examples/cogitor-iot-garland/README.md) — подключение к IoT-платформе, расширения applets и управление лентами GPIO16/GPIO17 из платформы.
- [Пример STM32H743](examples/netbridge/stm32/README.md) / [English](examples/netbridge/stm32/README.en.md) — MQTTS с закреплённым CA, netbridge по USART3/SPI2 и встроенная статус-страница на `cogitor::http::Server`.

## Структура репозитория

| Путь | Назначение |
| --- | --- |
| `ports/esp32/components/cogitor-core/include/cogitor/core/` | `Loop`, `Result`, JSON, SHA-256, `StateMachine`, `function_ref`, фиксированные контейнеры |
| `ports/esp32/components/cogitor-core/include/cogitor/hal/` | Контракты платформы: потоки, датаграммы, TLS/DTLS, хранилище, `BlockDevice`, GPIO/UART/SPI/I2C/PWM/Encoder/SDIO, системные функции, размещение памяти (`mem.hpp`, `mem_arena.hpp`) |
| `ports/esp32/components/cogitor-core/include/cogitor/fs/` | Контракт `FileSystem`, `LittleFsVolume`, `SpiffsVolume`, `SdCardBlockDevice` |
| `ports/esp32/components/cogitor-core/include/cogitor/proto/` | MQTT 5 и CoAP: типы, кодеки, клиенты |
| `ports/esp32/components/cogitor-core/include/cogitor/iot/` | Каналы, `Transport`, `Session`, `MqttTransport`, `CoapTransport` |
| `ports/esp32/components/cogitor-core/include/cogitor/http/` | Опциональный extra: `Headers`, `Request`/`Response`, `BodyReader`, `Client`, `Server` |
| `ports/esp32/components/cogitor-core/include/cogitor/ota/` | Опциональный extra: `Manifest`/`Url`, `Downloader`/`HttpDownloader`, `FirmwareTarget`/`BlockDeviceTarget`, `Updater` |
| `ports/esp32/components/cogitor-core/include/cogitor/ws/` | Опциональный extra: handshake, `Connection`, `WebSocketClient`, `WebSocketServer`, типы RFC 6455 |
| `ports/esp32/components/cogitor-core/include/cogitor/sse/` | Опциональный extra: `Parser`, `Writer`, `Client`, `EventView` для `text/event-stream` |
| `ports/esp32/components/cogitor-core/include/cogitor/extensions/` | Опциональный extra: `ExtensionService` — реестр расширений, манифесты, persisted-конфигурация и RPC `extension` |
| `ports/esp32/components/cogitor-core/include/cogitor/garland/` | Опциональный extra: `effects`, `config`, `LedStripService`, `GarlandService` и JSON-конфигурация гирлянды |
| `ports/esp32/components/cogitor-core/include/cogitor/display/` | Опциональный extra: RGB565-типы и дизеринг, шрифт 8×8, драйвер `Lcd` для GC9A01/ST7789 |
| `ports/esp32/components/cogitor-core/include/cogitor/motor/` | Интерфейс `Motor`, PID, `VelocityRamp`, драйверы моторов |
| `ports/esp32/components/cogitor-core/include/cogitor/app/` | `Service`, `ServiceManager`, `IotService`, `MetricsService`, `MotorService`, `OtaService` |
| `ports/esp32/components/cogitor-core/include/cogitor/adapters/` | Опциональные адаптеры AliCloud Alink и ThingsBoard |
| `src/adapters/` | Опциональные адаптеры AliCloud Alink и ThingsBoard; основной код лежит в самодостаточных ESP-IDF-компонентах `ports/esp32/components/cogitor-*/{include,src}`, которые собирает и host/STM32-сборка из корневого `CMakeLists.txt` |
| `ports/` | Порты `host`, `linux`, `stm32`, `esp32` (включая `MemoryBlockDevice`, `FlashBlockDevice`, `EspOtaTarget`, RMT WS2812, `Esp32Lcd` и Wi-Fi STA `WifiSta`); ESP-IDF-компоненты `cogitor-*` лежат в `ports/esp32/components/` вместе с `Kconfig.projbuild` для `idf.py menuconfig` |
| `tools/` | `cogitor_flash_secure.py` — подпись и шифрованная прошивка app для плат ESP32 Secure Boot v2 + Flash Encryption; `tools/ci/` — `deps.sh` (провижер из замка), `test_deps.sh` (его самопроверка) и `idf-docker.sh` (ESP-IDF как sibling-контейнер на runner'е Gitea) |
| `integrations/netbridge/` | Интеграция netbridge для STM32 (CMake-цель) и ESP32 (ESP-IDF компонент) |
| `examples/cogitor-iot-garland/` | ESP-IDF-пример: MQTT/TLS к IoT-платформе, расширения `iot`/`led`/`garland`, мигающие ленты GPIO16/GPIO17, конфигурация из платформы |
| `examples/netbridge/` | Примеры приложений STM32/ESP32 с `NetbridgeExampleApp`: ESP32 выбирает транспорт через `CONFIG_COGITOR_EXAMPLE_TRANSPORT_MQTT`/`_COAP` (для CoAP — DTLS-PSK или plain UDP) и включает `sdkconfig.defaults.secure`/`partitions_secure.csv` для обычного ESP32 (ревизия v3.0+, см. раздел «ESP32 с Secure Boot / Flash Encryption»); STM32 (`stm32/`) — самостоятельный проект на MQTTS (`hal::mbedtls::TlsStream`, закреплённый CA) с собственным BSP, lwIP-`accept` и статус-страницей на `cogitor::http::Server` |
| `tests/` | Детерминированные host-тесты (включая `test_mem`, `test_stm32_web`, `test_http`, `test_ota`, `test_ws`, `test_garland`, `test_extensions`, `test_display`, `test_metrics`) и Linux-тесты; `test_cogitor_flash_secure.py` проверяет secure-flash инструмент без оборудования |
| `cmake/` | Шаблон сгенерированного заголовка бюджета памяти `config_generated.hpp` |
| `.github/workflows/` | CI: `ci.yml` (deps-lock, host-матрица, Linux-порт, littlefs/SPIFFS, STM32-cross, конфигурационные guard'ы) и `esp32.yml` (сборки ESP-IDF-примеров) |
| `.gitea/workflows/` | тот же CI для self-hosted runner'а: одинаковые имена файлов, `nproc` вместо фиксированного параллелизма, guarded-установка cmake/ninja и ESP-IDF через `tools/ci/idf-docker.sh` |
| `deps.lock` | пины внешних деревьев, Arm-тулчейна и образа IDF; читает его только `tools/ci/deps.sh`, CMake — никогда |
| `CMakePresets.json` | Пресеты `host`, `host-garland`, `stm32-h743`, `stm32-f407` (Windows/MinGW) для нативной настройки CMake |

## Лицензия / License

SDK распространяется под лицензией MIT — см. [LICENSE](LICENSE).

The SDK is released under the MIT license — see [LICENSE](LICENSE).
