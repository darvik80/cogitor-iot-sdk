# Cogitor IoT garland example (ESP-IDF)

Тестовый проект ESP-IDF для ESP32-S3: подключается к Cogitor IoT по MQTT/TLS, публикует атрибуты расширений и управляет WS2812-гирляндой с двух лент (по умолчанию GPIO16 × 8 и GPIO17 × 8). Пины, количество светодиодов, эффект и яркость меняются из платформы через RPC `extension` (`config-get`/`config-set`) или desired-атрибут с ключом `garland`.

## Структура

- `CMakeLists.txt` — обычный ESP-IDF-проект; SDK подключается как каталог компонентов `../../ports/esp32/components` (`cogitor-*`).
- `main/CMakeLists.txt` — приложение зависит от `cogitor-core`, `cogitor-iot`, `cogitor-app`, `cogitor-garland`, `cogitor-extensions`, `cogitor-esp32`, `cogitor-fs`.
- `main/Kconfig.projbuild` — меню `Cogitor IoT garland example`: Wi-Fi, адрес MQTT-брокера и учётные данные устройства.
- `main/certs/cogitor_ca.pem` — публичный корневой сертификат платформы, встраивается в прошивку.
- `main/certs/local_ca.pem` — необязательный нетрекируемый корень своего стенда: если файл лежит рядом, `main/CMakeLists.txt` собирает из него и публичного корня один пакет и встраивает его, поэтому одна прошивка говорит и с публичной, и с локальной платформой. В репозиторий файл не попадает (`.gitignore`).
- `main/main.cpp` — точка входа: статический `GarlandApp` и `app.run()`.
- `main/garland_app.hpp` / `main/garland_app.cpp` — корень композиции `GarlandApp`: подъём Wi-Fi через `hal::esp32::WifiSta` и `hal::wait_link`, TLS, транспорт (MQTT или CoAP), сессия, расширения `iot`/`led`/`garland`, регистрация сервисов в `app::ServiceManager` и передача управления `Loop::run()`. Глобальных указателей на сервисы нет: колбэки `ExtensionOps` получают `this` в `ctx`, колбэки `IotService`/`Session`/OTA привязаны через `function_ref` или `on_installed_ctx`, а сами сервисы колбэки находят через `ServiceManager::get<T>()`.
- `sdkconfig.defaults` — профиль сборки без Secure Boot; `sdkconfig.defaults.secure` + `partitions_secure.csv` — профиль для платы с Secure Boot v2 + Flash Encryption; `sdkconfig.defaults.slots` + `partitions_ota.csv` — таблица с двумя app-слотами для обычной платы (без Secure Boot); `sdkconfig.defaults.ota`, `sdkconfig.defaults.ota-bundle`, `sdkconfig.defaults.coap`, `sdkconfig.defaults.psram` и `sdkconfig.defaults.psram-bss` — дополнительные слои для OTA, проверки загрузки по системному бандлу CA, CoAP и PSRAM.

## Сборка

Из окружения ESP-IDF (ESP-IDF 5.5):

```bash
cd examples/cogitor-iot-garland
idf.py set-target esp32s3
idf.py menuconfig
```

В `menuconfig` заполните раздел `Cogitor IoT garland example`:

- `Wi-Fi SSID` и `Wi-Fi password`;
- `Platform host` (по умолчанию `iot-mqtt.cogitor.dev`) и `MQTT broker port` (по умолчанию `8883`);
- для CoAP отдельные `CoAP platform host` (по умолчанию повторяет `Platform host`) и `CoAP platform port` (`5683` для plain UDP, `5684` для CoAPS/DTLS-PSK);
- `Cogitor product id`, `Cogitor device id`, `Cogitor device access token`.

Параметры расширений и буферов находятся в разделе `Cogitor IoT SDK`: `Extras and filesystems` (гирлянда, дисплей, HTTP/OTA/WS, extensions), `Memory and buffers` (в том числе `CONFIG_COGITOR_PREFER_PSRAM` и `CONFIG_COGITOR_PSRAM_BSS` при включённом `SPIRAM`), `LED strip and garland`, `SPI LCD display`.

CoAP-транспорт держит UDP/DTLS-ассоциацию живым CoAP ping (`CoapTransportOptions::keepalive_s`, по умолчанию 15 с): NAT-binding и ассоциация протухают быстрее heartbeat, а на мёртвой ассоциации downlink-уведомления (RPC, desired-атрибуты, OTA) теряются без ошибки.

Время на устройстве — из платформы: `IotService` синхронизируется через `v1/ntp` сразу после подключения и пересинхронизируется каждые 10 мин (`ntp_resync_ms`); базовые часы — монотонные `esp_timer`, RTC и LWIP SNTP не нужны. После первой синхронизации telemetry/log и CoAP heartbeat получают поле `ts` (в логе — `ntp synced: offset=...`).

Версия прошивки берётся из `esp_app_get_description()` (в проекте задана `project(... VERSION 1.0.0)`) и отправляется на платформу при каждом подключении как OTA-версия: по ней платформа показывает `fw_version` и при наличии прошивки в каталоге продукта с другим номером запускает auto-OTA. Без `IotServiceOptions::fw_version` устройство версию не сообщает, и auto-OTA к нему не срабатывает.

Приём OTA-заданий включается готовым профилем `sdkconfig.defaults.ota` (`CONFIG_COGITOR_EXTRA_HTTP` + `CONFIG_COGITOR_EXTRA_OTA`): `garland_app.cpp` тогда поднимает `app::OtaService` с `ota::HttpDownloader` на отдельном `TlsStream` (только CA, без SNI-привязки: хост загрузки — публичный `PublicBaseURL` платформы, а не MQTT-хост) и целью `ota::esp32::EspOtaTarget` из порта `cogitor-esp32`, а после успешной установки сообщает версию, даёт `Session::poll(0)` отправить её и перезагружается в новый слот. Профиль требует таблицу разделов с двумя app-слотами; одиночный app-раздел из IDF-шаблона их не даёт, `esp_ota_get_next_update_partition()` вернёт пустоту и задание упадёт с шагом `-3`. Два слота дают обе готовые таблицы: `partitions_secure.csv` (через `sdkconfig.defaults.secure`, 16 МБ, для платы в Secure Download Mode) и `partitions_ota.csv` (через `sdkconfig.defaults.slots`, 4 МБ, для обычной платы без Secure Boot и Flash Encryption). Слои `.secure` и `.slots` взаимоисключающие.

```bash
SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.slots;sdkconfig.defaults.ota" idf.py build   # обычная плата
SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.secure;sdkconfig.defaults.ota" idf.py build  # залоченная плата
```

Без профиля (`CONFIG_COGITOR_EXTRA_OTA=n`) `o/upd` приходит в `Session` и никем не читается, а задание на платформе остаётся незакрытым.

Сбой загрузки приходит в `o/upd` шагом `-1` не с голым `download failed`, а с классом причины — `HTTP 404` (манифест указывает на несуществующий файл), `HTTP 503` (платформа не отдаёт артефакт), `host not found` (DNS не разобрался), `connect timeout`, `connection refused`, `network unreachable`, `TLS certificate not trusted` (цепь загрузки не принимается — см. абзац про `ota-bundle`), `TLS handshake failed`, `socket unavailable`. Класс определяет порт (`hal::Stream::open_failure()`), HTTP-код — `HttpDownloader`, формулировку — только `Updater`, поэтому расшифровка одна на все порты. Если порт не классифицирует отказ (STM32), а загрузчик не знает ничего кроме `Status`, остаётся имя самого `Status` (`download failed: Timeout`), и лишь при `IoError` — прежний короткий `download failed`.

```bash
idf.py build
idf.py -p <PORT> flash monitor
```

Для CoAP/DTLS есть готовый профиль `sdkconfig.defaults.coap` (транспорт, порт 5684, `CONFIG_MBEDTLS_KEY_EXCHANGE_PSK` и `CONFIG_MBEDTLS_SSL_PROTO_DTLS`) — учётные данные он не содержит, их по-прежнему задаёт локальный `sdkconfig`:

```bash
SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.coap" idf.py set-target esp32s3
```

Для платы с Secure Boot добавляется третьим слоем `sdkconfig.defaults.secure`.

Файл `sdkconfig` создаётся локально и не коммитится; не храните в нём реальные токены в общих профилях.

### Локальный стенд

Своя платформа (bench-экземпляр, свой корневой CA, свой хост) подключается нетрекируемым слоем `sdkconfig.defaults.local` и своим корнем в `main/certs/local_ca.pem` (см. «Структура»):

```bash
idf.py -DSDKCONFIG=$PWD/build-syn/sdkconfig -B build-syn reconfigure
SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.secure;sdkconfig.defaults.ota;sdkconfig.defaults.local" \
  idf.py -DSDKCONFIG=$PWD/build-syn/sdkconfig -B build-syn build
```

`-DSDKCONFIG` обязателен: `idf.py -B <dir>` иначе берёт корневой `./sdkconfig`, а значения, уже записанные в нём, имеют приоритет над `SDKCONFIG_DEFAULTS` — layer с bench-хостом молча перекрывается старым прод-хостом, и на плату уходит прошивка на `iot-mqtt.cogitor.dev`. Изолированный путь `sdkconfig` на каждый профиль это исключает; проверяйте содержимое образа (`strings … | grep iot.`) перед прошивкой.

Имя broker-сервера проверяется всегда: `garland_app.cpp` задаёт `tls_cfg.sni = CONFIG_COGITOR_GARLAND_MQTT_HOST`, что попадает в `common_name` esp-tls, а на OTA-потоке `sni` пуст и esp-tls берёт хост самого `connect()`. Пока не выставлен `skip_common_name` (в HAL SDK такого переключателя нет), mbedtls сверяет и цепочку, и имя, поэтому сертификат обязан носить в SAN ровно то имя, под которым к нему идут: лист `CN=iot.local` с SAN `iot.local, localhost, 127.0.0.1` против `iot.bench.example` даёт `-0x2700 (X509_CERT_VERIFY_FAILED)` ещё до MQTT-трафика, и убрать это из прошивки нельзя. Лечится на платформе: перегенерация сертификата с нужными именами (Настройки → «Сертификат MQTT TLS», либо `POST /api/v1/mqtt/tls/regenerate`) и перезапуск брокера — сертификат читается один раз при старте. Если при этом создан новый CA, его корень отдаётся анонимно на `GET /api/v1/mqtt/ca.pem` и кладётся в `main/certs/local_ca.pem` до пересборки, иначе устройство не примет цепочку.

OTA-загрузка идёт по `PUBLIC_BASE_URL`, то есть на другой эндпоинт, чем брокер, и её цепь проверяется отдельно. Если отдаёт её фронт-прокси с публичным сертификатом (Synology DSM: `https://<public-host>:8443/ota/fw/<token>.bin` от nginx на Let's Encrypt), корня брокера недостаточно — манифест парсится, а `mbedtls_ssl_handshake` на потоке загрузки падает с `-0x2700` сразу после `cogitor-ota: installing into ota_1`. Штатный способ — `CONFIG_COGITOR_GARLAND_OTA_CA_BUNDLE=y`: OTA-поток переходит на `hal::TlsConfig::Trust::Bundle` (esp-idf `esp_crt_bundle`) и проверяется встроенным набором публичных корней, `main/certs/local_ca.pem` для этого трогать не нужно. Ценой ~64 КБ `.rodata`, если профиль до этого выключал `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE` (на bench-сборке образ вырос с 1 048 576 до 1 114 112 байт); в default-конфигурации esp-idf бандл уже встроен и опция ничего не добавляет. Базовый профиль бандл как раз выключает, а `select` в Kconfig перекрывает это значение, поэтому слой накладывается поверх таблицы с двумя слотами — `.secure` для залоченной и `.slots` для обычной платы — `SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.slots;sdkconfig.defaults.ota;sdkconfig.defaults.ota-bundle" idf.py build`: в одиночном app-разделе IDF-шаблона образ с бандлом уже не проходит `check_sizes.py` (0x1011b0 против 0x100000), и даже штатная dual-OTA таблица IDF даёт слотам по 1 МБ, что тоже меньше образа с бандлом — `partitions_ota.csv` поднимает слот до 1,5 МБ. Если и приватный корень нужен на том же соединении, добавляйте его в сам бандл через `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE=y` и `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH=main/certs/local_ca.pem` — `Trust::Bundle` с непустым `ca_pem` возвращает `InvalidArg`, потому что esp-tls молча игнорирует `cacert_*`, когда выставлен `crt_bundle_attach`. С опцией по умолчанию (`n`) остаётся прежнее поведение: тот же бандл, что и у брокера, поэтому публичный корень (`ISRG Root X1`) дописывается в `main/certs/local_ca.pem`; проверить якорь можно до пересборки — `openssl verify -CAfile main/certs/local_ca.pem -untrusted <промежуточные с сервера> <лист>`, промежуточные берутся из `openssl s_client -showcerts`. Альтернатива — проксировать `/ota/` сертификатом самого Cogitor, тогда ни опция, ни бандл не нужны.

## PSRAM

Готовые профили PSRAM не содержат учётных данных и накладываются поверх `sdkconfig.defaults` (при необходимости вместе с `.secure`, `.coap`, `.ota`). Модуль памяти задаётся профилем: ESP32-S3 N8R8/N16R8 — octal PSRAM (`CONFIG_SPIRAM_MODE_OCT=y`, как в профилях), N8R2 — quad (замените строку на `CONFIG_SPIRAM_MODE_QUAD=y` в локальном слое), без PSRAM — профиль не нужен.

**Heap-размещение: `sdkconfig.defaults.psram`.**

```bash
SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.psram" idf.py set-target esp32s3
SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.psram" idf.py build
```

Профиль включает `SPIRAM`, `SPIRAM_USE_CAPS_ALLOC`, `SPIRAM_IGNORE_NOTFOUND` (без PSRAM плата загрузится на внутренней RAM) и `CONFIG_COGITOR_PREFER_PSRAM=y`. Обычный `malloc` остаётся во внутренней RAM; в PSRAM идут только явные `hal::malloc_place(..., MemPlace::PreferPsram)`/`MemPlace::Psram` (например, буфер CA-сертификата в TLS-потоке ESP32) и вызовы приложения. Статические объекты примера остаются во внутренней RAM. `hal::esp32::HeapMetrics` дополнительно публикует `freeHeap`/`minFreeHeap`/`largestFreeBlock` (`MALLOC_CAP_8BIT`), `freeDram`/`minFreeDram`/`largestFreeDramBlock`/`totalDram` (`MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT`) и `freePsram`/`minFreePsram` (`MALLOC_CAP_SPIRAM`).

**Статические объекты в PSRAM: `sdkconfig.defaults.psram-bss`.**

```bash
SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.psram-bss" idf.py set-target esp32s3
SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.psram-bss" idf.py build
```

Профиль заменяет `.psram` (не накладывается на него): включает `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y` и `CONFIG_COGITOR_PSRAM_BSS=y`, поэтому макрос `COGITOR_PSRAM_BSS` в `main/garland_app.cpp` раскрывается в `EXT_RAM_BSS_ATTR`. В `.ext_ram.bss` (адреса PSRAM) попадают статические `iot::Session`, `mqtt::Client`, `garland::GarlandService`, `garland::LedStripService` и CoAP-транспорт (`DtlsDatagram` + `CoapTransport` в DTLS-профиле или `CoapTransport` в plain-UDP); guard-переменные локальной статики остаются во внутренней `.bss`. Сам `GarlandApp` с Wi-Fi, `Loop` и таблицей сервисов остаётся во внутренней RAM: объект с атрибутом переносится в PSRAM целиком, а `WifiSta` трогает задача `esp_event`, в том числе во время записи flash, когда кэш PSRAM выключен. ESP-IDF с `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` также автоматически переносит в PSRAM `.bss` lwIP, net80211, peer/pp и Bluedroid.

Ограничения профиля `.psram-bss`:

- `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` несовместима с `SPIRAM_IGNORE_NOTFOUND`: прошивка не загрузится на плате без PSRAM или с неверным режимом (quad/octal).
- `.ext_ram.bss` обнуляется при старте, но на время записи flash (NVS, OTA) кэш PSRAM отключается: объекты в PSRAM нельзя трогать из ISR, DMA, RMT/LCD-передачи и во время записи NVS/OTA. Поэтому буферы DMA, RMT/LCD и данные, доступные из прерываний, остаются во внутренней RAM и не помечаются.

## Прошивка платы с Secure Boot

Если плата уже переведена в Secure Boot v2 + Flash Encryption (Secure Download Mode), соберите образ с профилем:

```bash
cd examples/cogitor-iot-garland
SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.secure" idf.py set-target esp32s3
idf.py build
```

и подпишите/прошейте приложение инструментом из корня репозитория:

```bash
python tools/cogitor_flash_secure.py \
  --app examples/cogitor-iot-garland/build/cogitor_iot_garland.bin \
  --key <private-key.pem> \
  --key-digest <digest.bin> \
  --partitions examples/cogitor-iot-garland/partitions_secure.csv \
  --port <PORT> \
  --idf-path <IDF_PATH> \
  --python <IDF-python> \
  --erase-otadata --erase-nvs
```

Ключи и digest хранятся вне репозитория. Подробности о формате разделов и ограничениях — в корневом `README.md`.

## Проверка через платформу

После подключения устройство публикует `features: ["extensions","rpc"]`, `transport: {active:"mqtt", available:["mqtt"]}` и `apps` с расширениями `iot`, `led`, `garland`. В UI платформы появится вкладка расширений; те же действия доступны через RPC `extension`:

- `{"action":"list"}` — список расширений;
- `{"action":"info","name":"garland"}` — манифест и текущая конфигурация;
- `{"action":"config-get","name":"garland"}` — JSON-конфигурация гирлянды;
- `{"action":"config-set","name":"garland","config":{"strips":[{"gpio":16,"length":8},{"gpio":17,"length":8}],"mode":"effect","effect":"blink","interval_ms":200,"brightness":32}}` — обновление лент/эффекта с сохранением в NVS.

При первом запуске с пустым NVS пример сохраняет конфигурацию с миганием (`blink`) на GPIO16 × 8 и GPIO17 × 8.

То же самое работает без RPC: desired-атрибут с ключом `garland` (`{"brightness":40}` или любой другой частью конфигурации) применяется через `ExtensionService::on_attribute_update` — с сохранением в NVS, а итоговая конфигурация возвращается в reported, поэтому отклонённое значение остаётся видно как расхождение desired/reported. Атрибуты с другими ключами пример не трогает.

Каталог методов `Session` отдаёт сам: RPC-вызов `rpc-list` (или `rpc_list`) с любыми параметрами возвращает `{"method": "…"}` по каждому зарегистрированному обработчику — в примере это `extension`, `garland.get`, `garland.set`, `led_attach`, `led_detach`, `led_list`, `set_led` — поэтому консоль RPC на платформе показывает список без ручного описания. Метод-каталог переопределяется: если приложение регистрирует свой обработчик с именем `rpc-list`, он получает вызов и может добавить `description` и схему `params`.
