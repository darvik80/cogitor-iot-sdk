# Cogitor IoT SDK

**Languages:** [Русский](README.md) · **English**

Embedded C++20 SDK for Cogitor IoT devices: a single Cogitor IoT v1 protocol over MQTT 5 and CoAP/DTLS-PSK, a transport-independent session, a service layer, motor control, LittleFS/SPIFFS file systems on top of flash and SD cards, a native HTTP/1.1 client and server, WebSocket/SSE, OTA updates, LED garlands, an SPI display and a platform extension service as optional extras, host/Linux/STM32/ESP32 ports, and netbridge integration. ESP-IDF components `cogitor-*` ship with full `idf.py menuconfig`; host/Linux/STM32 are configured with native CMake (`ccmake`/`cmake-gui`/presets). Compatible AliCloud Alink and ThingsBoard adapters are optional and stay outside the SDK core.

```mermaid
flowchart LR
    Device["Device<br/>STM32 · ESP32 · Linux · host"] --> SDK["Cogitor IoT SDK<br/>app → iot → proto → hal → core"]
    SDK --> MQTT["MQTT 5<br/>Cogitor IoT v1"]
    SDK --> CoAP["CoAP / DTLS-PSK<br/>Cogitor IoT v1"]
    SDK -.-> ALI["AliCloud Alink<br/>optional adapter"]
    SDK -.-> TB["ThingsBoard<br/>optional adapter"]
    SDK -.-> HTTP["Native HTTP/1.1 client/server<br/>optional extra"]
    SDK -.-> OTA["OTA: manifest · SHA-256 · updater<br/>optional extra"]
    SDK -.-> WS["WebSocket (RFC 6455) · SSE<br/>optional extra"]
    SDK -.-> GARLAND["LED garland: WS2812 · effects · RPC<br/>optional extra"]
    SDK -.-> DISPLAY["SPI display: GC9A01 · ST7789 · font<br/>optional extra"]
    MQTT --> Platform["Cogitor IoT platform"]
    CoAP --> Platform
```

## Features

- **One protocol, different transports.** `iot::Session` works over an abstract `iot::Transport`; the implementations are `MqttTransport` and `CoapTransport`.
- **External platform compatibility.** `adapter::alicloud::AlinkTransport` and `adapter::thingsboard::ThingsBoardTransport` map the session channels onto native Alink and ThingsBoard topics.
- **No dynamic memory in the core.** Buffer and table capacities are fixed at build time, and `Result<T>` does not use exceptions.
- **PSRAM and external RAM.** `cogitor/hal/mem.hpp` provides a portable choice of allocation placement (`MemPlace::PreferPsram`/`Internal`/`Psram`, `malloc_place`/`calloc_place`/`free_place`, RAII `MemBuf`, `construct_place`/`destroy_place`, `cap_without_psram`) and the `COGITOR_PSRAM_BSS` macro for static objects. On ESP32 placement goes through `heap_caps_*` and the Kconfig options `CONFIG_COGITOR_PREFER_PSRAM`/`CONFIG_COGITOR_PSRAM_BSS` (`EXT_RAM_BSS_ATTR`); on STM32 through `COGITOR_PREFER_PSRAM`/`COGITOR_STM32_PSRAM_BSS` (the `.psram` section) and a region registered by the application (`MemArena`, `hal::stm32::psram_register_region`); on host PSRAM is simulated by a deterministic `MemArena`. `HeapMetrics` publishes heap, DRAM (`freeDram`, `minFreeDram`, `largestFreeDramBlock`, `totalDram`) and PSRAM (`freePsram`, `minFreePsram`) metrics.
- **Cooperative execution model.** A single thread owns the `core::Loop`; timers, events and RPC handlers run sequentially.
- **Service layer.** `app::ServiceManager` drives the lifecycle and resolves a service by type through `get<T>()` without RTTI, `app::IotService` handles the connection, backoff, NTP, logs and session metrics, `app::MetricsService` handles device metrics, and `app::MotorService` drives motors over RPC.
- **Device metrics.** `hal::MetricsSource` adds fields to the telemetry frame produced by `app::MetricsService` (`uptimeSeconds` plus the registered sources): `hal::esp32::HeapMetrics` (heap, DRAM and PSRAM), `hal::esp32::WifiSta` (association, RSSI, channel, SSID, IP) and `app::NetbridgeMetrics` (netlink readiness and baud, bridge Wi-Fi, bridge counters and heap).
- **Motors.** `DcMotor`, `StepperMotor` and `ServoMotor` with PID, acceleration/velocity limits, encoders and telemetry.
- **File systems and block devices.** `hal::BlockDevice` abstracts flash and SD cards; `fs::FileSystem` provides a single API, `LittleFsVolume` and `SpiffsVolume` run on static buffers, and `SdCardBlockDevice` implements the SD protocol over `hal::Sdio`. On ESP32 `FlashBlockDevice` is available on top of an ESP-IDF partition, and on host a deterministic `MemoryBlockDevice`.
- **Native HTTP/1.1 extra.** `http::Client` and `http::Server` run over `hal::Stream`/`hal::TlsStream` and support keep-alive, streaming bodies, chunked encoding and trailers, `Expect: 100-continue`, plus strict framing validation for both requests and responses. The component is independent of the application core and is enabled with `COGITOR_EXTRA_HTTP`.
- **WebSocket/SSE extra.** `ws::Connection`, `ws::WebSocketClient` and `ws::WebSocketServer` implement RFC 6455 on top of `http::Client`/`http::Server` and `hal::Stream`: opening handshake, role-based masking, fragmentation, ping/pong, close handshake, UTF-8 validation and fixed-buffer message reassembly. `sse::Parser`, `sse::Writer` and `sse::Client` handle `text/event-stream`: BOM, CR/LF/CRLF, multi-line `data`, `id`, `retry`, chunked/Content-Length/close-delimited bodies and reconnection. The extra is enabled with `COGITOR_EXTRA_WS` (requires `COGITOR_EXTRA_HTTP=ON`).
- **OTA update extra.** `ota::Updater`, `ota::BlockDeviceTarget` and the optional `ota::HttpDownloader` implement the Cogitor IoT OTA contract (`o/ver`, `o/q`, `o/p`, `o/upd`, `o/can`): strict manifest and URL parsing, streaming the image into a `hal::BlockDevice`, SHA-256 verification before `finish()`, and progress and cancellation with fixed buffers. The engine does not depend on HTTP; the downloader is added when `COGITOR_EXTRA_HTTP=ON`, and the whole extra is enabled with `COGITOR_EXTRA_OTA`. The `app::OtaService` bridge (built with the same option) takes over `Session::on_ota_update`/`on_ota_cancel`: it parses the manifest on the transport callback, queues the install on the `Loop`, skips a version the device already runs unless `force` is set, pumps `Session::poll(0)` from the cancellation callback so `o/can` still arrives mid-download, and after success reports the version and calls `on_installed` (typically a reboot wrapper). With `IotServiceOptions::fw_version` set, `IotService` reports the version on every connect, which is what fills `fw_version` on the platform and triggers auto-OTA. The slot-switching target for ESP-IDF ships in the port: `ota::esp32::EspOtaTarget` (the `cogitor-esp32` component with `CONFIG_COGITOR_EXTRA_OTA`) writes the image through `esp_ota_*` and commits it as the boot partition; it needs a partition table with two app slots — ready-made tables cover both a locked board (`partitions_secure.csv`) and a plain board without Secure Boot (`partitions_ota.csv` through `sdkconfig.defaults.slots`). Step `-1` in `o/upd` carries a cause class (`HTTP 404`, `host not found`, `connect timeout`, `TLS certificate not trusted`) rather than a bare `download failed`. `BlockDeviceTarget` remains the portable option for a custom bootloader.
- **LED garland extra.** `hal::LedStrip` abstracts addressable WS2812 strips (RMT TX on ESP32), `garland::LedStripService` manages several strips over RPC (`led_attach`, `led_detach`, `led_list`, `set_led`), and `garland::GarlandService` keeps its JSON configuration in `hal::Storage`, schedules frames on the `Loop`, supports 19 effects, silence/activity windows, automatic switching and the RPCs `garland.get`/`garland.set`. The extra is enabled with `COGITOR_EXTRA_GARLAND` (also enabled in `examples/cogitor-iot-garland`).
- **Platform extensions (applets).** `extensions::ExtensionService` publishes the device application list in the attributes (`features: ["extensions","rpc"]`, `transport`, `apps`) and serves the `extension` RPC (`list`, `info`, `config-get`, `config-set`, `start`, `stop`, `restart`, `transport.set`, `status`). A manifest describes the configuration fields for the platform UI, and `set_config` persists changes into `hal::Storage`. Desired attributes keyed by extension name go through the same path as `config-set`, and the result is reported back (`on_attribute_update` is wired to `Session`). The extra is enabled with `COGITOR_EXTRA_EXTENSIONS`.
- **SPI display extra.** `display::Lcd` is an RGB565 panel driver for GC9A01 and ST7789 over `hal::Spi`/`hal::Gpio`: controller initialization, windowing and clipping, fills, bitmaps, pixels, 8×8 font text, batched transfer through a fixed buffer, RGB565 and Bayer dithering. `display::esp32::Esp32Lcd` is an ESP32 board wrapper that takes pins and controller from Kconfig/menuconfig. The extra is enabled with `COGITOR_EXTRA_DISPLAY`.
- **Native build configuration.** For ESP-IDF the SDK ships a set of self-contained `ports/esp32/components/cogitor-*` components; a new ESP-IDF project pulls them through the component manager (`git:` + `path:` in `idf_component.yml`) or points `EXTRA_COMPONENT_DIRS` at a local checkout, declares the `cogitor-*` components it needs in dependencies/`REQUIRES`, and configures options with the standard `idf.py menuconfig` (the `Cogitor IoT SDK` menu from `Kconfig.projbuild`). For host/Linux/STM32 the same `COGITOR_*` set is used as ordinary CMake options: interactively via `ccmake`/`cmake-gui`, or through `CMakePresets.json` presets. No Python wrapper is needed.
- **Flashing ESP32 with Secure Boot / Flash Encryption.** For an ESP32 board already moved to Secure Boot v2 + Flash Encryption there is an optional `sdkconfig.defaults.secure` profile with a matching `partitions_secure.csv` partition table, plus the portable `tools/cogitor_flash_secure.py`: key-to-digest verification, RSA-PSS signing, signature verification and writing the application into the OTA partition with `--no-stub --encrypt`. Regular boards keep building and flashing with plain `idf.py flash`.
- **Ports and integrations.** A deterministic host port for tests, a Linux port, STM32 (CMSIS, FreeRTOS, lwIP), an ESP-IDF component, and netbridge for the STM32/ESP32 network link.

## Quick start

Requires CMake 3.20+ and a C++20-capable compiler.

```bash
cmake -S . -B build/host -G Ninja
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

With the optional adapters, file systems and HTTP, WebSocket/SSE and OTA extras:

```bash
cmake -S . -B build/host -G Ninja \
  -DCOGITOR_ADAPTER_ALICLOUD=ON \
  -DCOGITOR_ADAPTER_THINGSBOARD=ON \
  -DCOGITOR_EXTRA_HTTP=ON \
  -DCOGITOR_EXTRA_WS=ON \
  -DCOGITOR_EXTRA_OTA=ON \
  -DCOGITOR_FS_LITTLEFS=ON \
  -DCOGITOR_LITTLEFS_DIR=<path-to-littlefs> \
  -DCOGITOR_FS_SPIFFS=ON \
  -DCOGITOR_SPIFFS_DIR=<path-to-spiffs-src>
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

### External trees and the toolchain

The build downloads nothing: for an embedded project a silent fetch of a TLS library at
configure time is exactly what must not happen. Instead `deps.lock` holds one section per
external tree, toolchain and container image (origin, ref, commit, sha256, probe files), and
`tools/ci/deps.sh` — when a person or a workflow asks — brings the tree into `deps/` and
prints the path that then goes into CMake:

```bash
sh tools/ci/deps.sh check            # lock validation: offline, no network
sh tools/ci/test_deps.sh             # 100 self-test checks of the fetcher, on local fixtures
sh tools/ci/deps.sh ensure fs        # littlefs + SPIFFS
sh tools/ci/deps.sh ensure stm32     # Arm GCC 15.2.1 (xPack) + CMSIS core/h7/f4
sh tools/ci/deps.sh ensure example   # FreeRTOS, lwIP, mbedTLS, netbridge + the toolchain
eval "$(sh tools/ci/deps.sh env arm-gnu-linux)"   # ARM_GNU_TOOLCHAIN_PATH + PATH

cmake -S . -B build/host -G Ninja -DCOGITOR_FS_LITTLEFS=ON \
  -DCOGITOR_LITTLEFS_DIR="$(sh tools/ci/deps.sh path littlefs)" \
  -DCOGITOR_FS_SPIFFS=ON -DCOGITOR_SPIFFS_DIR="$(sh tools/ci/deps.sh path spiffs/src)"
```

`ensure` is idempotent and reads itself against the lock: a tag that moved, or a mirror that
diverged from the origin, is an error rather than a quiet substitution. `policy = head` is
allowed where this repository deliberately follows a branch (CMSIS `master`, netbridge
`master`) — there drift is reported as a warning. Entries are checked by the same `probe`
files CMake looks for, so a satisfied `ensure` cannot leave behind a tree that fails to
configure. Environment knobs: `COGITOR_DEPS_DIR`, `COGITOR_DEPS_LOCK`, `DEPS_OFFLINE=1`,
`DEPS_SKIP_MIRROR=1`, `DEPS_DIR_<ID>` (a caller's checkout is used as given and never
rewritten) and `GIT_DEPTH`.

On Linux (Debian/Ubuntu/Raspberry Pi OS) the Linux port is added automatically when `CMAKE_SYSTEM_NAME=Linux`; the test executable is `cogitor_tests_linux`.

Native selection of components and build options without Python scripts:

```bash
# Presets: host (tests), host-garland (tests + garland and display), stm32-h743 / stm32-f407
cmake --list-presets
cmake --preset host
cmake --build --preset host
ctest --preset host

# Interactive terminal menu (or cmake-gui -S . -B build/host)
ccmake -S . -B build/host
```

`CMakePresets.json` provides ready configurations for Windows/MinGW: `host`, `host-garland`, and the `stm32-h743`/`stm32-f407` cross builds (for STM32 set `COGITOR_STM32_CMSIS_INCLUDE_DIRS` before configuring; add `COGITOR_STM32_FREERTOS`, `COGITOR_STM32_LWIP_SOCKETS`, `COGITOR_MBEDTLS_*` when needed). On Linux the `ports/linux` port is attached automatically when `CMAKE_SYSTEM_NAME=Linux`; there use `ccmake`/`cmake-gui` or an explicit generator, for example `cmake -S . -B build/host -G Ninja`.

### ESP-IDF: the `cogitor-*` components

The SDK ships as a set of self-contained ESP-IDF components in `ports/esp32/components/`: `cogitor-core`, `cogitor-mqtt`, `cogitor-coap`, `cogitor-iot`, `cogitor-motor`, `cogitor-app`, `cogitor-fs`, `cogitor-http`, `cogitor-ota`, `cogitor-ws`, `cogitor-garland`, `cogitor-display`, `cogitor-extensions`, `cogitor-esp32`. Every component carries its own `src/`, required `include/`, `CMakeLists.txt` and `idf_component.yml`, so a project can pull them through the standard component manager as `git:` + `path:` entries in its `idf_component.yml`. A new project is created as usual (`idf.py create-project ...`), and its `main/idf_component.yml` lists the required components (transitive dependencies are resolved automatically):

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
  # ... other required components: cogitor-esp32, cogitor-app, etc.
```

For local work against an SDK checkout the same project can be built without fetching from git by adding the component directory in `CMakeLists.txt`:

```cmake
set(COGITOR_SDK_DIR "<path-to-cogitor-iot-sdk>" CACHE PATH "Cogitor IoT SDK root")
set(EXTRA_COMPONENT_DIRS "${COGITOR_SDK_DIR}/ports/esp32/components")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(my_device)
```

In `main/CMakeLists.txt` the project lists the components it needs in `REQUIRES` (for example `cogitor-core cogitor-iot cogitor-app cogitor-esp32`), and `main/` may hold its own `Kconfig.projbuild` with firmware options. Networking is taken over by the port as well: `hal::esp32::WifiSta` brings up the STA interface (`esp_netif`, event loop, automatic reconnection), and `hal::wait_link(link, timeout_ms)` waits for an IP address — the application never has to touch `esp_wifi` directly. Extra, subsystem and buffer selection happens in `idf.py menuconfig` under the `Cogitor IoT SDK` menu (`Extras and filesystems`, `Memory and buffers`, `LED strip and garland`, `SPI LCD display`); with SPIRAM enabled, `CONFIG_COGITOR_PREFER_PSRAM` and `CONFIG_COGITOR_PSRAM_BSS` appear in `Memory and buffers`. For the garland enable `CONFIG_COGITOR_EXTRA_GARLAND` and `CONFIG_COGITOR_EXTRA_EXTENSIONS`. A complete example of such a project is [`examples/cogitor-iot-garland`](examples/cogitor-iot-garland/README.md) (Russian): connecting to the IoT platform over MQTT/TLS and driving blinking strips (GPIO16 × 8 and GPIO17 × 8) from the platform through the `extension` RPC.

### ESP32 with Secure Boot / Flash Encryption

Secure Boot is not required by the SDK: a regular board builds with `sdkconfig.defaults` and flashes through `idf.py flash`. If the board has already been moved to Secure Boot v2 + Flash Encryption and runs in Secure Download Mode, plain `idf.py flash` no longer works — you need a signed image written with `--encrypt`. The ready build profile and partition table live in `examples/netbridge/esp32/sdkconfig.defaults.secure` and `examples/netbridge/esp32/partitions_secure.csv` (16 MB flash, `ota_0`/`ota_1` partitions at offset `0x20000`, partition table at `0x10000`).

The profile is written for a plain ESP32: RSA Secure Boot v2 exists only on silicon revision v3.0 (ECO3) or newer, which is why it sets `CONFIG_ESP32_REV_MIN_3=y`. Without that floor Kconfig cannot select v2, `CONFIG_SECURE_BOOT_V2_ENABLED` is dropped silently, and the build turns into Secure Boot v1 - which then demands a public verification key at configure time, because v1 embeds the key instead of a digest. On ESP32-S3 the line is neither needed (RSA v2 is always available) nor a valid symbol there; the garland profile is separate, in `examples/cogitor-iot-garland/sdkconfig.defaults.secure`.

Building the application for a plain ESP32 with this profile:

```bash
cd examples/netbridge/esp32
idf.py -B ../../../build/esp32-secure \
  -D COGITOR_NETBRIDGE_DIR=<path-to-netbridge> \
  -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.secure" \
  set-target esp32
idf.py -B ../../../build/esp32-secure build
cd ../../..
```

`sdkconfig.defaults*` only seed a *new* `sdkconfig`: an existing file wins, which is why CI points `SDKCONFIG` at the build directory rather than the example root.

The profile enables `CONFIG_SECURE_BOOT` and `CONFIG_SECURE_FLASH_ENC_ENABLED`, but it stores no keys and does not sign the image automatically: the build produces a normal `unsigned` app, and signing plus flashing are done by a separate tool:

```bash
python tools/cogitor_flash_secure.py \
  --app build/esp32-secure/cogitor_netbridge_esp32_example.bin \
  --key <private-key.pem> \
  --key-digest <digest.bin> \
  --partitions examples/netbridge/esp32/partitions_secure.csv \
  --port <PORT>
```

Run the command from the ESP-IDF environment (then `IDF_PATH` and `IDF_PYTHON_ENV_PATH` are already set) or pass `--idf-path <IDF_PATH>` and `--python <IDF-python>`. The tool:

- checks that the key matches the digest (`--key-digest`, recommended) and stops before signing on a mismatch;
- signs the app with `espsecure.py sign_data --version 2` into `<app>-signed.bin` and verifies the signature with `verify_signature`;
- writes the signed image into `ota_0` (`0x20000`) via `esptool.py --no-stub --encrypt` and performs a hard reset;
- erases `otadata` before writing only when `--erase-otadata` is given, so that the bootloader selects `ota_0`; by default `otadata` is left untouched;
- optionally erases the `nvs` partition before writing with `--erase-nvs` (this deletes saved configuration); this is needed, for example, when moving to an SDK image from a board whose previous firmware used NVS encryption with its own `nvs_key` — in that case pass `--erase-otadata --erase-nvs` (or flash into the active slot with `--partition ota_1`);
- supports `--sign-only` and `--dry-run`, `--addr <hex>` for a manual address, and `--partition <name>` to select a different OTA slot from the table.

The tool updates only the app partition and does **not** touch the bootloader or the partition table; updating those requires a separate signed procedure. The Secure Boot, Flash Encryption and Secure Download Mode eFuse bits are irreversible: **the board cannot be reset back to a normal unprotected mode**. Without a key matching the programmed digest the board will not accept a new image; losing both keys means UART reflashing is no longer possible. Private keys and digests are kept outside the repository and are never committed.

### STM32H743: MQTTS and a built-in status page

`examples/netbridge/stm32` is a standalone CMake project (a product firmware attaches the SDK the
same way): the node reaches the platform over **MQTTS** (TLS 1.2, pinned platform CA) through an
ESP32 netbridge on USART3 or SPI2, and at the same time serves its own status page over HTTP on
port 80. TLS is not optional: port 1883 is rejected by a `static_assert`, and with no CA the node
refuses to connect instead of silently falling back to plaintext. The
`cogitor::hal::mbedtls::TlsStream` port is enabled with `COGITOR_STM32_TLS=ON`; the HAL has no
listening-socket abstraction, so `bind`/`accept` live in `net/tcp_listener.hpp`.

```bash
sh tools/ci/deps.sh ensure example          # FreeRTOS, lwIP, mbedTLS, CMSIS, netbridge + Arm GCC
eval "$(sh tools/ci/deps.sh env arm-gnu-linux)"    # on Windows the id is arm-gnu-windows
cmake -S examples/netbridge/stm32 -B build/stm32-netbridge -G Ninja \
  -DARM_GNU_TOOLCHAIN_PATH="$ARM_GNU_TOOLCHAIN_PATH" \
  -DCOGITOR_FREERTOS_DIR="$(sh tools/ci/deps.sh path freertos)" \
  -DCOGITOR_LWIP_DIR="$(sh tools/ci/deps.sh path lwip)" \
  -DCOGITOR_MBEDTLS_DIR="$(sh tools/ci/deps.sh path mbedtls)" \
  -DCOGITOR_NETBRIDGE_DIR="$(sh tools/ci/deps.sh path netbridge)" \
  -DCOGITOR_STM32_CMSIS_INCLUDE_DIRS="$(sh tools/ci/deps.sh path cmsis_core/CMSIS/Core/Include);$(sh tools/ci/deps.sh path cmsis_device_h7/Include)" \
  -DCOGITOR_EXAMPLE_HOST=<host> -DCOGITOR_EXAMPLE_PRODUCT_ID=Main \
  -DCOGITOR_EXAMPLE_DEVICE_ID=<device> -DCOGITOR_EXAMPLE_CA_FILE=<ca.pem>
cmake --build build/stm32-netbridge            # .elf/.bin/.hex + sizes
cmake --build build/stm32-netbridge --target flash
```

The device token and the Wi-Fi password never live in the repository: they come from the
environment (`COGITOR_EXAMPLE_ACCESS_TOKEN`, `COGITOR_EXAMPLE_WIFI_PASSWORD`) or from the build
directory. The `0x081E0000` sector (DeviceSecrets/FlashConfig) is protected by the linker script
itself: `FLASH` is capped at 1920 KiB, so an image cannot land on it, and the `flash` target
never performs a full-chip erase. The HTML page and the JSON renderer are board-free and fully
covered by the host test `tests/test_stm32_web.cpp` (200/404/405/HEAD, 503 with no status source,
500 plus the rejection counter when the status does not fit the scratch buffer, and JSON
escaping).

Details: [`examples/netbridge/stm32/README.en.md`](examples/netbridge/stm32/README.en.md) and its
[Russian original](README.md).

## CI

- `.github/workflows/ci.yml` — the `deps` job comes first: `deps.sh check` plus 100 offline self-test checks, so a broken lock fails on its own instead of inside the first build that needs a tree. Then the ports that need no hardware: the host matrix over every documented option combination (default, OTA off, HTTP/WS off, WS off, garland+display, adapters, `COGITOR_PREFER_PSRAM`) with `ctest`, the Linux port (`CMAKE_SYSTEM_NAME=Linux`), a host build with littlefs/SPIFFS, and negative configuration checks (`COGITOR_EXTRA_WS` without HTTP and `COGITOR_FS_LITTLEFS` without `COGITOR_LITTLEFS_DIR` must fail at configure). A separate matrix job cross-compiles `ports/stm32` for H743/F407 with PSRAM disabled and enabled against ST CMSIS headers. The `stm32-netbridge-example` job builds `examples/netbridge/stm32` against pristine upstream trees (FreeRTOS, lwIP, mbedTLS, CMSIS, netbridge) and asserts two things about the image: TLS really is in it (`mbedtls_ssl_handshake`/`mbedtls_x509_crt_parse` in the symbol table), and its top stays clear of the `0x081E0000` sector. The throwaway CA the job generates is what makes that check mean anything — with an empty CA the compiler dead-code eliminates the whole TLS stack and the assertion would be trivially green.
- `.github/workflows/esp32.yml` — the examples inside the `espressif/idf:release-v5.5` container, each job opening with `deps.sh verify idf` (the image that is actually running must agree with the lock's `[idf]` entry, otherwise CI is building under a different IDF than it reports): `examples/cogitor-iot-garland` with the base/CoAP/OTA/OTA-CA-bundle/OTA-slots/OTA-slots-bundle/PSRAM/PSRAM-BSS profiles; every OTA profile is layered on top of a two-app-slot table — `sdkconfig.defaults.secure` + `partitions_secure.csv` for a locked board and `sdkconfig.defaults.slots` + `partitions_ota.csv` for a plain one — so OTA works without Secure Boot. The build step of the `netbridge` job passes `-DSDKCONFIG` to keep the matrix profiles' configurations isolated, and its tree arrives through `deps.sh ensure netbridge` and is handed to CMake as `deps.sh path netbridge`. That job builds for a plain `esp32` (the garland matrix is `esp32s3`) with `sdkconfig.defaults.secure` and greps the resolved `sdkconfig`: the profile must land on RSA Secure Boot v2 (`CONFIG_ESP32_REV_MIN=3`, `CONFIG_SECURE_BOOT_V2_ENABLED=y`, `CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME=y`, v1 off) rather than silently on v1.
- no secrets are involved in CI: the repository carries no tokens, signing keys or Wi-Fi passwords, so the ESP32 gate is compile, link and partition fit; on-board behaviour is verified locally with `tools/cogitor_flash_secure.py`.
- external code versions (the IDF image, CMSIS, littlefs, SPIFFS, FreeRTOS, lwIP, mbedTLS, netbridge and Arm GCC itself) are pinned in `deps.lock`, not in the workflows: a job only calls `tools/ci/deps.sh ensure <set>` and substitutes `path` into the configure command and into the runner's environment files, so the GitHub and Gitea copies of CI cannot drift apart on a pin (`env` is not used by workflows: it prints quoted `export` lines, which survive `eval` but an env file stores the line verbatim and would keep the quotes as part of the value). The IDF image is checked from the inside, by comparing the running container against `[idf]`. SPIFFS is fetched from `pellepl/spiffs` at the very commit Espressif vendors as the `components/spiffs/spiffs` submodule, so CI builds the same code the ESP32 port points at by default through `CONFIG_COGITOR_FS_SPIFFS`; the old `spiffs/spiffs` path no longer exists (404).
- CI no longer installs a compiler from apt: xPack arm-none-eabi-gcc 15.2.1 comes out of the lock by sha256, because the published image sizes and the warning list belong to one code generator and an unpinned `gcc-arm-none-eabi` changes it whenever the runner image is rebuilt. A local cross-build through apt still needs the target's C++ headers: `gcc-arm-none-eabi` does not ship them, so `libstdc++-arm-none-eabi-newlib` is required.

Locally, a host job boils down to:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCOGITOR_BUILD_TESTS=ON -DCOGITOR_PORT_HOST=ON \
  -DCOGITOR_EXTRA_HTTP=ON -DCOGITOR_EXTRA_WS=ON -DCOGITOR_EXTRA_OTA=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

## Documentation

- [SDK architecture](docs/architecture.en.md) — layers, CMake targets, execution model, protocol mappings, adapters, the native HTTP/1.1 extra, the OTA extra, the WebSocket/SSE extra, LED garland, SPI display and the extension service, Kconfig/CMake configuration, motors, file systems and block devices, ports, netbridge, memory budget, security and testing. The Russian original is [docs/architecture.md](docs/architecture.md).
- [ESP-IDF example cogitor-iot-garland](examples/cogitor-iot-garland/README.md) (Russian) — connecting to the IoT platform, applet extensions and controlling the GPIO16/GPIO17 strips from the platform.
- [STM32H743 example](examples/netbridge/stm32/README.en.md) — MQTTS with a pinned CA, netbridge over USART3/SPI2 and a built-in status page on `cogitor::http::Server`; Russian original in [README.md](examples/netbridge/stm32/README.md).

## Repository layout

| Path | Purpose |
| --- | --- |
| `ports/esp32/components/cogitor-core/include/cogitor/core/` | `Loop`, `Result`, JSON, SHA-256, `StateMachine`, `function_ref`, fixed containers |
| `ports/esp32/components/cogitor-core/include/cogitor/hal/` | Platform contracts: streams, datagrams, TLS/DTLS, storage, `BlockDevice`, GPIO/UART/SPI/I2C/PWM/Encoder/SDIO, system functions, memory placement (`mem.hpp`, `mem_arena.hpp`) |
| `ports/esp32/components/cogitor-core/include/cogitor/fs/` | `FileSystem` contract, `LittleFsVolume`, `SpiffsVolume`, `SdCardBlockDevice` |
| `ports/esp32/components/cogitor-core/include/cogitor/proto/` | MQTT 5 and CoAP: types, codecs, clients |
| `ports/esp32/components/cogitor-core/include/cogitor/iot/` | Channels, `Transport`, `Session`, `MqttTransport`, `CoapTransport` |
| `ports/esp32/components/cogitor-core/include/cogitor/http/` | Optional extra: `Headers`, `Request`/`Response`, `BodyReader`, `Client`, `Server` |
| `ports/esp32/components/cogitor-core/include/cogitor/ota/` | Optional extra: `Manifest`/`Url`, `Downloader`/`HttpDownloader`, `FirmwareTarget`/`BlockDeviceTarget`, `Updater` |
| `ports/esp32/components/cogitor-core/include/cogitor/ws/` | Optional extra: handshake, `Connection`, `WebSocketClient`, `WebSocketServer`, RFC 6455 types |
| `ports/esp32/components/cogitor-core/include/cogitor/sse/` | Optional extra: `Parser`, `Writer`, `Client`, `EventView` for `text/event-stream` |
| `ports/esp32/components/cogitor-core/include/cogitor/extensions/` | Optional extra: `ExtensionService` — extension registry, manifests, persisted configuration and the `extension` RPC |
| `ports/esp32/components/cogitor-core/include/cogitor/garland/` | Optional extra: `effects`, `config`, `LedStripService`, `GarlandService` and the garland JSON configuration |
| `ports/esp32/components/cogitor-core/include/cogitor/display/` | Optional extra: RGB565 types and dithering, 8×8 font, `Lcd` driver for GC9A01/ST7789 |
| `ports/esp32/components/cogitor-core/include/cogitor/motor/` | `Motor` interface, PID, `VelocityRamp`, motor drivers |
| `ports/esp32/components/cogitor-core/include/cogitor/app/` | `Service`, `ServiceManager`, `IotService`, `MetricsService`, `MotorService`, `OtaService` |
| `ports/esp32/components/cogitor-core/include/cogitor/adapters/` | Optional AliCloud Alink and ThingsBoard adapters |
| `src/adapters/` | Optional AliCloud Alink and ThingsBoard adapters; the rest of the code lives in self-contained ESP-IDF components under `ports/esp32/components/cogitor-*/{include,src}`, which the host/STM32 build also compiles from the root `CMakeLists.txt` |
| `ports/` | The `host`, `linux`, `stm32`, `esp32` ports (including `MemoryBlockDevice`, `FlashBlockDevice`, `EspOtaTarget`, RMT WS2812, `Esp32Lcd` and the Wi-Fi STA `WifiSta`); the `cogitor-*` ESP-IDF components live in `ports/esp32/components/` together with `Kconfig.projbuild` for `idf.py menuconfig` |
| `tools/` | `cogitor_flash_secure.py` — signing and encrypted app flashing for ESP32 boards with Secure Boot v2 + Flash Encryption; `tools/ci/` — `deps.sh` (the lock's provisioner), `test_deps.sh` (its self-test) and `idf-docker.sh` (ESP-IDF as a sibling container on the Gitea runner) |
| `integrations/netbridge/` | netbridge integration for STM32 (CMake target) and ESP32 (ESP-IDF component) |
| `examples/cogitor-iot-garland/` | ESP-IDF example: MQTT/TLS to the IoT platform, the `iot`/`led`/`garland` extensions, blinking GPIO16/GPIO17 strips, configuration from the platform |
| `examples/netbridge/` | STM32/ESP32 application examples built on `NetbridgeExampleApp`: ESP32 selects the transport through `CONFIG_COGITOR_EXAMPLE_TRANSPORT_MQTT`/`_COAP` (DTLS-PSK or plain UDP for CoAP) and ships `sdkconfig.defaults.secure`/`partitions_secure.csv` for a plain ESP32 (revision v3.0 or newer, see the "ESP32 with Secure Boot / Flash Encryption" section); STM32 (`stm32/`) is a standalone project speaking MQTTS (`hal::mbedtls::TlsStream`, pinned CA) with its own BSP, an lwIP `accept` path and a `cogitor::http::Server` status page |
| `tests/` | Deterministic host tests (including `test_mem`, `test_stm32_web`, `test_http`, `test_ota`, `test_ws`, `test_garland`, `test_extensions`, `test_display`, `test_metrics`) and Linux tests; `test_cogitor_flash_secure.py` covers the secure-flash tool without hardware |
| `cmake/` | Template of the generated memory-budget header `config_generated.hpp` |
| `.github/workflows/` | CI: `ci.yml` (dependency lock, host matrix, Linux port, littlefs/SPIFFS, STM32 cross builds, configuration guards) and `esp32.yml` (ESP-IDF example builds) |
| `.gitea/workflows/` | the same CI for the self-hosted runner: identical file names, `nproc` instead of a fixed build width, guarded cmake/ninja installs and ESP-IDF through `tools/ci/idf-docker.sh` |
| `deps.lock` | pins for the external trees, the Arm toolchain and the IDF image; read only by `tools/ci/deps.sh`, never by CMake |
| `CMakePresets.json` | The `host`, `host-garland`, `stm32-h743`, `stm32-f407` presets (Windows/MinGW) for native CMake configuration |

## License

The SDK is released under the MIT license — see [LICENSE](LICENSE).
