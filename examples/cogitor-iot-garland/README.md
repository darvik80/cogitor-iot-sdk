# Cogitor IoT garland example (ESP-IDF)

Тестовый проект ESP-IDF для ESP32-S3: подключается к Cogitor IoT по MQTT/TLS, публикует атрибуты расширений и управляет WS2812-гирляндой с двух лент (по умолчанию GPIO16 × 8 и GPIO17 × 8). Пины, количество светодиодов, эффект и яркость меняются из платформы через RPC `extension` (`config-get`/`config-set`) или desired-атрибут с ключом `garland`.

## Структура

- `CMakeLists.txt` — обычный ESP-IDF-проект; SDK подключается как каталог компонентов `../../ports/esp32/components` (`cogitor-*`).
- `main/CMakeLists.txt` — приложение зависит от `cogitor-core`, `cogitor-iot`, `cogitor-app`, `cogitor-garland`, `cogitor-extensions`, `cogitor-esp32`, `cogitor-fs`.
- `main/Kconfig.projbuild` — меню `Cogitor IoT garland example`: Wi-Fi, адрес MQTT-брокера и учётные данные устройства.
- `main/certs/cogitor_ca.pem` — публичный корневой сертификат платформы, встраивается в прошивку.
- `main/main.cpp` — подъём Wi-Fi через `hal::esp32::WifiSta` и `hal::wait_link`, TLS, MQTT-транспорт, сессия, расширения `iot`/`led`/`garland`, старт сервисов.
- `sdkconfig.defaults` — профиль сборки без Secure Boot; `sdkconfig.defaults.secure` + `partitions_secure.csv` — профиль для платы с Secure Boot v2 + Flash Encryption.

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

Параметры расширений и буферов находятся в разделе `Cogitor IoT SDK`: `Extras and filesystems` (гирлянда, дисплей, HTTP/OTA/WS, extensions), `Memory and buffers`, `LED strip and garland`, `SPI LCD display`.

CoAP-транспорт держит UDP/DTLS-ассоциацию живым CoAP ping (`CoapTransportOptions::keepalive_s`, по умолчанию 15 с): NAT-binding и ассоциация протухают быстрее heartbeat, а на мёртвой ассоциации downlink-уведомления (RPC, desired-атрибуты, OTA) теряются без ошибки.

Время на устройстве — из платформы: `IotService` синхронизируется через `v1/ntp` сразу после подключения и пересинхронизируется каждые 10 мин (`ntp_resync_ms`); базовые часы — монотонные `esp_timer`, RTC и LWIP SNTP не нужны. После первой синхронизации telemetry/log и CoAP heartbeat получают поле `ts` (в логе — `ntp synced: offset=...`).

Версия прошивки берётся из `esp_app_get_description()` (в проекте задана `project(... VERSION 1.0.0)`) и отправляется на платформу при каждом подключении как OTA-версия: по ней платформа показывает `fw_version` и при наличии прошивки в каталоге продукта с другим номером запускает auto-OTA. Без `IotServiceOptions::fw_version` устройство версию не сообщает, и auto-OTA к нему не срабатывает.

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
