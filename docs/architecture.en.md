# Cogitor IoT SDK Architecture

**Languages:** [Русский](architecture.md) · **English**

This document describes the SDK structure, the execution model, the protocol mappings, the optional adapters, the native HTTP/1.1 extra, the OTA extra, the WebSocket/SSE extra, the LED garland, the SPI display and the extension service (applets), the Kconfig/CMake configuration, the motor subsystem, the file systems and block devices, the platform ports and the netbridge integration. All diagrams are written in Mermaid.

## Contents

1. [Purpose and Engineering Invariants](#1-purpose-and-engineering-invariants)
2. [Architecture Layers](#2-architecture-layers)
3. [CMake Targets and Build Options](#3-cmake-targets-and-build-options)
4. [Execution Model](#4-execution-model)
5. [Transport-Independent IoT Layer](#5-transport-independent-iot-layer)
6. [Compatibility Adapters](#6-compatibility-adapters)
7. [Native HTTP/1.1 Extra](#7-native-http11-extra)
8. [OTA Update (Optional Extra)](#8-ota-update-optional-extra)
9. [WebSocket and SSE (Optional Extra)](#9-websocket-and-sse-optional-extra)
10. [LED Garland and SPI Display (Optional Extras)](#10-led-garland-and-spi-display-optional-extras)
11. [Motor Subsystem](#11-motor-subsystem)
12. [File Systems and Block Devices](#12-file-systems-and-block-devices)
13. [Platform Ports](#13-platform-ports)
14. [netbridge Integration](#14-netbridge-integration)
15. [Memory Budget](#15-memory-budget)
16. [Security](#16-security)
17. [Testing and Build Matrix](#17-testing-and-build-matrix)

## 1. Purpose and Engineering Invariants

The SDK is intended for microcontroller and Linux device firmware that needs a predictable network stack without dynamic memory allocation in the hot path and without a dependency on the C++ standard library in the form of exceptions, RTTI, and thread-safe initialization of statics.

| Invariant | Implementation |
| --- | --- |
| No exceptions, RTTI, or thread-safe statics | The `-fno-exceptions -fno-rtti -fno-threadsafe-statics` flags for the core, transports, motors, adapters, and built-in ports |
| No dynamic memory in the core | `Result<T>`, `FixedString`, fixed arrays and buffers; capacities are set by configuration macros |
| A single execution thread | The owner of the state is the thread that calls `Loop::run()` or `Loop::step()` |
| Thread-safe entry point | `Loop::post()` is the only way to hand work over from another thread or an ISR |
| Inexpensive callbacks without context capture | `cogitor::function_ref` accepts free functions and `cogitor::bind<&T::method>(obj)`; lambdas are not used |
| Explicit errors | `Status` and `Result<T>` instead of exceptions; errors are not hidden but returned to the caller |
| Deterministic verification | The host port and `FakeStream`/`Fake*` HAL allow testing protocols and services without hardware |

The main usage scenario: application code assembles a `Loop`, platform HAL objects, a transport, an `iot::Session`, the `app::IotService` and `app::MotorService` services, starts them through `init()`/`start()` in dependency order, and starts the `Loop`.

## 2. Architecture Layers

```mermaid
flowchart TB
    subgraph Upper["Application and integration level"]
        Examples["examples/<br/>netbridge examples"]
        Integrations["integrations/netbridge/<br/>STM32 · ESP32"]
        Adapters["adapters/<br/>AliCloud Alink · ThingsBoard<br/>optional"]
        HTTP["http<br/>Client · Server · BodyReader<br/>optional extra"]
        OTA["ota<br/>Manifest · Updater · BlockDeviceTarget<br/>optional extra"]
        WS["ws · sse<br/>WebSocket RFC 6455 · text/event-stream<br/>optional extra"]
        GL["garland<br/>LedStripService · GarlandService · effects<br/>optional extra"]
        LCD["display<br/>Lcd · font8x8 · RGB565/Bayer<br/>optional extra"]
    end

    subgraph Service["Service level"]
        App["app<br/>Service · IotService · MotorService · OtaService"]
    end

    subgraph Domain["Domain and transport level"]
        IoT["iot<br/>Session · Transport · MqttTransport · CoapTransport"]
        Motor["motor<br/>PID · VelocityRamp · DC/Stepper/Servo"]
        FS["fs<br/>FileSystem · LittleFsVolume · SpiffsVolume · SdCardBlockDevice"]
    end

    subgraph Protocol["Protocol level"]
        Proto["proto<br/>MQTT 5 client · CoAP codec/client"]
    end

    subgraph Contract["Contract level"]
        HAL["hal<br/>Stream · Datagram · Tls/DTLS · Storage · BlockDevice · Gpio · Uart · Spi · I2c · Pwm · Encoder · Sdio · System"]
    end

    subgraph Foundation["Foundation level"]
        Core["core<br/>Loop · Result · JSON · SHA-256 · StateMachine · function_ref · fixed containers"]
    end

    subgraph Platform["Platform level"]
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
    Ports -.->|implements contracts| HAL
    Ports -.->|provides loop_hooks| Core
```

| Layer | Responsibility | Key files |
| --- | --- | --- |
| `core` | Cooperative event loop, timers, subscriptions, JSON reading/writing, SHA-256, `Result`, `StateMachine`, fixed strings and queues | `components/cogitor-core/include/cogitor/core/`, `components/cogitor-core/src/` |
| `hal` | Platform contracts for streams, datagrams, TLS/DTLS, storage, `BlockDevice`, GPIO/UART/SPI/I2C/PWM/Encoder/SDIO, and system functions | `components/cogitor-core/include/cogitor/hal/`, `ports/*/src/` |
| `proto` | MQTT 5 client and CoAP client/codec (Block1/Block2, Observe, retransmissions) | `components/cogitor-mqtt/src/`, `components/cogitor-coap/src/` |
| `iot` | Transport-independent channels, `Session`, `MqttTransport` and `CoapTransport` implementations | `components/cogitor-core/include/cogitor/iot/`, `components/cogitor-iot/src/` |
| `http` | Optional native HTTP/1.1: headers, message parsing, streaming bodies, keep-alive client and server | `components/cogitor-core/include/cogitor/http/`, `components/cogitor-http/src/` |
| `ota` | Optional OTA update: manifest and URL, streaming loader, block target, and synchronous updater with SHA-256 and progress | `components/cogitor-core/include/cogitor/ota/`, `components/cogitor-ota/src/` |
| `ws`, `sse` | Optional WebSocket RFC 6455 (handshake, framing, client/server over HTTP upgrade) and SSE (`text/event-stream`: parser, writer, blocking client) | `components/cogitor-core/include/cogitor/ws/`, `components/cogitor-core/include/cogitor/sse/`, `components/cogitor-ws/src/ws/`, `components/cogitor-ws/src/sse/` |
| `extensions` | Optional extra: extension registry (applets), manifests, persisted configuration, and the `extension` RPC | `components/cogitor-core/include/cogitor/extensions/`, `components/cogitor-extensions/src/` |
| `garland` | Optional LED garland: effects, JSON configuration, strip service with RPC, and scheduler with windows/auto mode | `components/cogitor-core/include/cogitor/garland/`, `components/cogitor-garland/src/` |
| `display` | Optional SPI display: `Lcd` driver for GC9A01/ST7789, 8×8 font, RGB565/dithering, ESP32 board wrapper | `components/cogitor-core/include/cogitor/display/`, `components/cogitor-display/src/`, `components/cogitor-esp32/include/cogitor/display/` |
| `motor` | `Motor` abstraction, PID, velocity limiter, DC/stepper/servo drivers | `components/cogitor-core/include/cogitor/motor/`, `components/cogitor-motor/src/` |
| `fs` | Unified file system API, LittleFS and SPIFFS volumes, SD driver over `hal::Sdio` | `components/cogitor-core/include/cogitor/fs/`, `components/cogitor-fs/src/` |
| `app` | Service lifecycle, reconnection and status reports, motor RPC and telemetry | `components/cogitor-core/include/cogitor/app/`, `components/cogitor-app/src/` |
| `adapters` | Optional translation of session channels into AliCloud Alink and ThingsBoard topics | `components/cogitor-core/include/cogitor/adapters/`, `src/adapters/` |
| `ports` | HAL implementations for host tests, Linux and STM32 (the ESP32 port is the `cogitor-esp32` component) | `ports/`, `components/cogitor-esp32/` |
| `integrations` | netbridge network integration for STM32 and ESP32 | `integrations/netbridge/` |
| `tools` | `cogitor_flash_secure.py` — signing and encrypted app firmware for an ESP32 board with Secure Boot | `tools/` |

## 3. CMake Targets and Build Options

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

| CMake option | Default | Purpose |
| --- | --- | --- |
| `COGITOR_BUILD_TESTS` | `ON` | Build host tests and header self-sufficiency checks |
| `COGITOR_PORT_HOST` | `ON` | Deterministic host port for tests and emulation |
| `COGITOR_PORT_STM32` | `OFF` | Cross-build of the STM32 port |
| `COGITOR_PREFER_PSRAM` | `OFF` | Prefer PSRAM/external RAM for opt-in allocations (`MemPlace::PreferPsram`) when it is present; on ESP32 mirrored by the Kconfig option `CONFIG_COGITOR_PREFER_PSRAM` |
| `COGITOR_STM32_PSRAM_BSS` | `OFF` | On STM32 expand `COGITOR_PSRAM_BSS` to the `.psram` section attribute (mapping and zeroing the section are done by the application linker script and startup) |
| `COGITOR_STM32_MCU` | `H743` | STM32 family for the cross build (`H743` or `F407`) |
| `COGITOR_STM32_CMSIS_INCLUDE_DIRS` | empty | Directories providing the CMSIS device header (`stm32h743xx.h` / `stm32f4xx.h`); required by `ports/stm32` |
| `COGITOR_STM32_FREERTOS` | `OFF` | Use FreeRTOS kernel ticks/notifications for the `Loop` hooks |
| `COGITOR_FREERTOS_INCLUDE_DIRS` | empty | FreeRTOS include directories: kernel include plus `portable/<port>`; required with `COGITOR_STM32_FREERTOS=ON` |
| `COGITOR_STM32_LWIP_SOCKETS` | `OFF` | Compile the lwIP socket `TcpStream`/`UdpDatagram` and `hal::net_up`/`net_ip` on STM32 |
| `COGITOR_STM32_LWIP_INCLUDE_DIRS` | empty | lwIP include directories (core include, `arch`, `lwipopts.h`); required with `COGITOR_STM32_LWIP_SOCKETS=ON` |
| `COGITOR_STM32_DTLS` | `OFF` | mbedTLS PSK DTLS datagram support on STM32 |
| `COGITOR_STM32_TLS` | `OFF` | mbedTLS TLS 1.2 client stream (`hal::mbedtls::TlsStream`) on STM32 |
| `COGITOR_ENABLE_DTLS` | `OFF` | Enable DTLS-PSK via mbedTLS in the host/Linux ports |
| `COGITOR_ADAPTER_ALICLOUD` | `OFF` | Build the Alink adapter |
| `COGITOR_ADAPTER_THINGSBOARD` | `OFF` | Build the ThingsBoard adapter |
| `COGITOR_EXTRA_HTTP` | `ON` | Build the optional native HTTP/1.1 client and server (`cogitor_http`) |
| `COGITOR_EXTRA_WS` | `ON` | Build the optional WebSocket/SSE extra (`cogitor_ws`); requires `COGITOR_EXTRA_HTTP=ON`, otherwise configuration fails |
| `COGITOR_EXTRA_GARLAND` | `OFF` | Build the LED garland (`cogitor_garland`): strip service, effects, JSON configuration and scheduler |
| `COGITOR_EXTRA_EXTENSIONS` | `ON` | Build the extension service (`cogitor_extensions`): the `extension` RPC, manifests and applet configuration |
| `COGITOR_EXTRA_DISPLAY` | `OFF` | Build the SPI display (`cogitor_display`): `Lcd`, font and RGB565 types |
| `COGITOR_DISPLAY_CONTROLLER_GC9A01` | `ON` | Select the GC9A01 controller (exactly one of the two controllers when `COGITOR_EXTRA_DISPLAY=ON`) |
| `COGITOR_DISPLAY_CONTROLLER_ST7789` | `OFF` | Select the ST7789 controller; enabling it together with GC9A01 fails configuration |
| `COGITOR_DISPLAY_PIN_SCK` / `MOSI` / `DC` / `CS` / `RST` / `BLK` | empty | Display pins (empty = the controller's default value: GC9A01 12/11/8/10/9/-1, ST7789 14/15/10/13/16/21) |
| `COGITOR_DISPLAY_WIDTH` / `HEIGHT` | `240` / `240` | Panel size in pixels |
| `COGITOR_DISPLAY_X_OFFSET` / `Y_OFFSET` | `0` / `0` | Address offsets of the panel window |
| `COGITOR_DISPLAY_SPI_HOST` | `2` | ESP-IDF SPI host identifier (`0=SPI1`, `1=SPI2`, `2=SPI3`) |
| `COGITOR_DISPLAY_SPI_MHZ` / `SPI_MODE` | empty | SPI frequency and mode (empty = 20 MHz/mode 0 for GC9A01, 40 MHz/mode 3 for ST7789) |
| `COGITOR_DISPLAY_INVERT` / `BGR` | empty | Color inversion and BGR order (empty = enabled; BGR on by default for GC9A01) |
| `COGITOR_DISPLAY_CHUNK_PIXELS` | `64` | Pixel batch-transfer buffer size (2 bytes per pixel in the static `Lcd` buffer) |
| `COGITOR_WS_MAX_MESSAGE` | `1024` | Maximum size of an assembled WebSocket message, bytes |
| `COGITOR_WS_CLOSE_REASON_MAX` | `123` | Maximum `reason` length in a close frame (no more than 123), bytes |
| `COGITOR_SSE_LINE_MAX` | `768` | Maximum SSE input line length, bytes |
| `COGITOR_SSE_EVENT_MAX` | `64` | Maximum SSE event name length, bytes |
| `COGITOR_SSE_DATA_MAX` | `512` | Maximum SSE event data size including line breaks, bytes |
| `COGITOR_SSE_ID_MAX` | `128` | Maximum SSE last-event-id length, bytes |
| `COGITOR_OTA_VERSION_MAX` | `32` | Maximum version length in the OTA manifest, bytes |
| `COGITOR_OTA_MODULE_MAX` | `16` | Maximum OTA module name length, bytes |
| `COGITOR_OTA_URL_MAX` | `512` | Maximum firmware URL length in the manifest, bytes |
| `COGITOR_OTA_SHA256_MAX` | `64` | SHA-256 length in hex; must equal 64 |
| `COGITOR_FS_LITTLEFS` | `OFF` | Build the LittleFS backend (`LittleFsVolume`) |
| `COGITOR_LITTLEFS_DIR` | empty | Directory of littlefs sources with `lfs.c` and `lfs_util.c`; required when `COGITOR_FS_LITTLEFS=ON` |
| `COGITOR_FS_SPIFFS` | `OFF` | Build the SPIFFS backend (`SpiffsVolume`) |
| `COGITOR_SPIFFS_DIR` | empty | Directory of SPIFFS sources with `spiffs_nucleus.c`; required when `COGITOR_FS_SPIFFS=ON` |
| `COGITOR_FS_PATH_MAX` | `128` | Maximum file system path length including the terminator |
| `COGITOR_FS_MAX_OPEN_FILES` | `4` | Maximum number of simultaneously open files per volume |
| `COGITOR_NETBRIDGE_STM32` | `OFF` | Build the netbridge integration CMake target for STM32 |
| `COGITOR_NETBRIDGE_DIR` | empty | Path to the netbridge repository; required when the STM32 integration is enabled |
| `COGITOR_MBEDTLS_INCLUDE_DIRS` | empty | mbedTLS header directories when `COGITOR_ENABLE_DTLS=ON`, `COGITOR_STM32_DTLS=ON` or `COGITOR_STM32_TLS=ON` |
| `COGITOR_MBEDTLS_LIBRARIES` | empty | mbedTLS libraries or targets to link; the STM32 port links them `PUBLIC`, so its compile definitions reach the port sources too |

CMake never downloads the directories named by the last rows of that table (`COGITOR_LITTLEFS_DIR`, `COGITOR_SPIFFS_DIR`, `COGITOR_NETBRIDGE_DIR`, and in the examples also `COGITOR_FREERTOS_DIR`, `COGITOR_LWIP_DIR`, `COGITOR_MBEDTLS_DIR`, `COGITOR_STM32_CMSIS_INCLUDE_DIRS`): `tools/ci/deps.sh path <id>` produces them from `deps.lock` — see section 17.1.

The core targets are statically linked into a predictable chain: `cogitor_app` depends on `cogitor_iot` (which in turn depends on `cogitor_mqtt`, `cogitor_coap`, `cogitor_hal`) and `cogitor_motor`, and on `cogitor_ota`, which is always built and has no switch of its own. Adapters are added only when their options are explicitly enabled and link against `cogitor_iot`; they do not end up in the application core automatically.

The `cogitor_http` target (alias `cogitor::http`) is an independent optional extra: it builds when `COGITOR_EXTRA_HTTP=ON`, links only against `cogitor::hal`, and is not part of `cogitor_app`, `cogitor_iot`, or the adapters. The HTTP code requires no additional platform dependencies, so the target builds identically for host, Linux, and STM32 and is included in the ESP-IDF component by the `COGITOR_EXTRA_HTTP` option.

The `cogitor_ota` target (alias `cogitor::ota`) is always built, links against `cogitor::hal`, and belongs to the application core. Its engine (`manifest`, `target`, `updater`) does not depend on HTTP; only when `COGITOR_EXTRA_HTTP=ON` does the target add `components/cogitor-ota/src/http_downloader.cpp`, link against `cogitor::http`, and publish the `COGITOR_OTA_HAVE_HTTP=1` macro. The `cogitor/ota/ota.hpp` header conditionally includes `http_downloader.hpp` based on this macro. Under the same option the HTTP downloader joins the target; `cogitor_app` compiles `components/cogitor-app/src/ota_service.cpp` and links `cogitor::ota` either way, so the session bridge is available to applications without a separate component and a caller-supplied `Downloader` still serves `o/upd` without HTTP.

The `cogitor_ws` target (alias `cogitor::ws`) builds when `COGITOR_EXTRA_WS=ON`, links against `cogitor::http`, and is not part of the application core. It combines the `ws` implementation (RFC 6455 handshake, framing, client and server over HTTP upgrade) and `sse` (`text/event-stream`: parser, writer, blocking client). With `COGITOR_EXTRA_WS=ON` and `COGITOR_EXTRA_HTTP=OFF`, CMake configuration fails fatally, since the upgrade client and server use `http::Client`/`http::Server`.

The `cogitor_garland` target (alias `cogitor::garland`) builds when `COGITOR_EXTRA_GARLAND=ON`, links against `cogitor::iot` (and through it against `cogitor::hal` and `cogitor::app::Service`), and is not part of the application core. It includes the effects, JSON configuration, `LedStripService`, and `GarlandService`; the platform implementation of `hal::LedStrip` stays in the port. The `cogitor_display` target (alias `cogitor::display`) builds when `COGITOR_EXTRA_DISPLAY=ON`, links only against `cogitor::hal`, and contains the `Lcd` driver, the 8×8 font, and constant RGB565/dithering helpers; the `display::esp32::Esp32Lcd` wrapper lives in the ESP32 port.

No external configuration generator is needed to select components and options. ESP-IDF uses the standard Kconfig from `components/cogitor-core/Kconfig.projbuild` (the `Cogitor IoT SDK` menu) and `idf.py menuconfig`; on host/Linux/STM32 — regular `COGITOR_*` CMake options, which are edited interactively via `ccmake`/`cmake-gui` and shipped as `CMakePresets.json` presets (`host`, `host-garland`, `stm32-h743`, `stm32-f407`). External paths (`COGITOR_SPIFFS_DIR`, `COGITOR_LITTLEFS_DIR`, `COGITOR_STM32_CMSIS_INCLUDE_DIRS`, `COGITOR_MBEDTLS_*`) remain CMake variables and are not part of Kconfig.

The `cogitor_fs` target always builds (it includes the platform-independent `SdCardBlockDevice`) and depends on `cogitor_hal`. The `LittleFsVolume` and `SpiffsVolume` backends are enabled by the `COGITOR_FS_LITTLEFS` and `COGITOR_FS_SPIFFS` options: in that case the C language is added to the build for the file system sources, and the `COGITOR_FS_HAVE_LITTLEFS`/`COGITOR_FS_HAVE_SPIFFS` macros are published for consumers. External sources are not copied into the repository; paths to them are passed through the CMake cache.

For ESP32 the SDK is packaged as a set of self-contained ESP-IDF components `components/cogitor-*` (`cogitor-core`, `cogitor-mqtt`, `cogitor-coap`, `cogitor-iot`, `cogitor-motor`, `cogitor-app`, `cogitor-fs`, `cogitor-http`, `cogitor-ota`, `cogitor-ws`, `cogitor-garland`, `cogitor-display`, `cogitor-extensions`, `cogitor-esp32`): every component has its own `src/`, `include/`, `CMakeLists.txt` and `idf_component.yml` with no outward paths. A new ESP-IDF project consumes them through the component manager: `git:` + `path: components/cogitor-<name>` entries in `main/idf_component.yml` (transitive dependencies resolve automatically), or, for local work against an SDK checkout, via `EXTRA_COMPONENT_DIRS` pointing at `components`; the needed components are listed in `REQUIRES` or manifest dependencies. The `cogitor-esp32` port sets `MBEDTLS_PSK_MAX_LEN=64` on the real mbedTLS targets, and `components/cogitor-esp32/src/mbedtls_dtls.cpp` is compiled only with `CONFIG_MBEDTLS_KEY_EXCHANGE_PSK` and `CONFIG_MBEDTLS_SSL_PROTO_DTLS`; in ESP-IDF `CONFIG_MBEDTLS_PSK_MODES` merely opens the PSK settings menu and defines no mbedTLS macro, so it cannot enable DTLS-PSK on its own. Parameters come from `CONFIG_COGITOR_*` (edited in `idf.py menuconfig`): `CONFIG_COGITOR_EXTRA_EXTENSIONS` (`ON`), `CONFIG_COGITOR_EXTRA_HTTP` (`ON`), `CONFIG_COGITOR_EXTRA_WS` (`ON`, requires HTTP), `CONFIG_COGITOR_EXTRA_GARLAND` (`OFF`, adds the RMT implementation `led_strip.cpp`), `CONFIG_COGITOR_EXTRA_DISPLAY` (`OFF`, adds `esp32_lcd.cpp`), `CONFIG_COGITOR_FS_SPIFFS` (`ON`, default path `$ENV{IDF_PATH}/components/spiffs/spiffs/src`), `CONFIG_COGITOR_FS_LITTLEFS` (`OFF`), `CONFIG_COGITOR_PREFER_PSRAM` (`OFF`, depends on `SPIRAM`) and `CONFIG_COGITOR_PSRAM_BSS` (`OFF`, depends on `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`). `http_downloader.cpp` and `COGITOR_OTA_HAVE_HTTP=1` appear when HTTP is enabled, while the OTA engine, `ota_service.cpp` in `cogitor-app` and `esp_ota_target.cpp` in `cogitor-esp32` are compiled always — OTA has no Kconfig switch. A ready-made example project is `examples/cogitor-iot-garland` (MQTTS to the platform, the `iot`/`led`/`garland` extensions, GPIO16/GPIO17 strips, configuration from the platform).

## 4. Execution Model

### 4.1 Single Thread and Cooperative Loop

`core::Loop` stores the timers, the list of system event subscribers, and the queue of deferred calls (`post`). The platform port supplies `Loop::Hooks`: a monotonic clock, waiting for the next event, waking the loop, and locking primitives. On embedded ports the wait may block until the nearest timer or an incoming event, and `post()` safely wakes the loop from another thread or an ISR.

```mermaid
sequenceDiagram
    autonumber
    participant Entry as Entry point
    participant NB as Netbridge
    participant L as Loop
    participant IOS as IotService
    participant S as Session
    participant T as Transport
    participant P as MQTT / CoAP platform

    Entry->>L: create Loop(hal::loop_hooks())
    Entry->>NB: init() and start()
    Entry->>IOS: init() and start()
    IOS->>L: add_timer(poll 10 ms), subscribe(NetUp/NetDown)
    IOS->>S: start() when the network is available
    S->>T: start()
    T->>P: MQTT CONNECT + SUBSCRIBE / CoAP open + Observe
    P-->>T: CONNACK + SUBACK / responses
    T-->>S: on_connected()
    S-->>IOS: on_online()
    IOS->>S: log("online"), request_ntp()
    loop Every step of Loop::run()
        L->>IOS: on_tick()
        IOS->>S: poll(0)
        S->>T: poll(0)
        T->>P: keepalive / receiving incoming messages
        P-->>T: PINGRESP / PUBLISH / CoAP notify
        T-->>S: on_message(channel, payload)
        S-->>Entry: application callbacks and RPC handlers
    end
```

Services are ordinary objects of the application composition, with no registry or service locator: application code assembles them in dependency order, calls `init()` and `start()` in that same order and `stop()` in reverse. The shared contract is the `app::Service` base (`name()`, `init()`, `start()`, `stop()`, `healthy()`), and `init()`/`start()` are idempotent on every SDK service. Dependencies are expressed by constructor types (netbridge takes an `iot::Session`), so the graph is acyclic by construction: the netbridge examples start `Netbridge*` → `IotService` → `MetricsService`, garland starts `LedStripService` → `GarlandService` → `IotService` → `MetricsService` → `OtaService`.

### 4.2 IotService Connection Lifecycle

`app::IotService` ties together network events, the loop timer, and the `Session`:

- subscribes to `SystemEvent::NetUp` and `SystemEvent::NetDown`, and also periodically checks `net_up()` in case an event was missed;
- on start and after network recovery, initiates `session.start()`;
- on a failed start, applies exponential backoff `retry_min_ms` → `retry_max_ms` (by default 1 s → 60 s);
- the status of the most recent failed attempt stays in `last_connect_status()` (`Ok` once the session is up) — `connect_failures` says how many times, this says why;
- after `on_online`, sends the `online` log entry and requests NTP (if `epoch_clock` is set);
- periodically sends metrics (every 60 s by default) and repeats NTP synchronization (every 10 minutes by default);
- preserves and invokes the previously set `Session` callbacks (`on_online`, `on_offline`, `on_ntp_response`, `on_attribute_update`, `on_attribute_response`).

```mermaid
stateDiagram-v2
    [*] --> Stopped
    Stopped --> WaitingNet: start, network unavailable
    Stopped --> Connecting: start, network available
    WaitingNet --> Connecting: NetUp
    Connecting --> TransportActive: session.start = Ok
    Connecting --> RetryWait: session.start != Ok
    RetryWait --> Connecting: backoff interval expired
    TransportActive --> WaitingNet: NetDown and session.stop
    TransportActive --> Stopped: stop
    WaitingNet --> Stopped: stop
    RetryWait --> Stopped: stop
    Connecting --> Stopped: stop
```

The `TransportActive` state means that the `Session` is started and the transport is responsible for the connection. Within it, the session may be online or temporarily offline while the transport performs its own reconnection with backoff.

```mermaid
stateDiagram-v2
    [*] --> Disconnected
    Disconnected --> Online: CONNACK + SUBACK / CoAP open + Observe
    Online --> ReconnectWait: connection lost, on_offline
    ReconnectWait --> Online: reconnection, on_connected
    Online --> [*]: stop
    ReconnectWait --> [*]: stop
```

### 4.3 Device Metrics

`app::IotService` publishes session metrics (connection counters, NTP, `uptimeMs`). The device's own metrics are collected by a separate service, `app::MetricsService`: once per period (30 s by default) it forms one telemetry frame — `uptimeSeconds` plus the fields of all registered `hal::MetricsSource` sources.

```cpp
class MetricsSource {
public:
    virtual ~MetricsSource() = default;
    /// Appends `"key":value` pairs to an already open JSON object.
    /// false — this cycle the source added nothing.
    virtual bool write(JsonWriter& out) noexcept = 0;
};
```

- Sources are not owned by the service and must outlive it; `add_source()` accepts at most `kMaxSources` (8), beyond that it returns `Status::Full`.
- The frame is assembled in the static buffer `MetricsService::kJsonBytes` (640 bytes) without allocations. Overflow cancels the entire frame (`Status::NoMem`, `frames_dropped`) — partial JSON never goes to the network.
- `interval_ms == 0` disables the timer: frames are published only via `report()`. Publication uses QoS `AtMostOnce`.
- `MetricsServiceOptions::uptime` overrides `hal::uptime_s()` (deterministic tests).
- An offline session yields `Status::Closed` and does not increment counters; a send error increments `frames_dropped`.

Sources:

| Source | Keys |
| --- | --- |
| `hal::esp32::HeapMetrics` | `freeHeap`, `minFreeHeap`, `largestFreeBlock` (`MALLOC_CAP_8BIT` heap); `freeDram`, `minFreeDram`, `largestFreeDramBlock`, `totalDram` (`MALLOC_CAP_INTERNAL\|MALLOC_CAP_8BIT`); `freePsram`, `minFreePsram` (`MALLOC_CAP_SPIRAM`) |
| `hal::esp32::WifiSta` | `wifiConnected`; when associated — `wifiRssi`, `wifiChannel`, `wifiSsid`; `wifiIp` when an address is present |
| `app::NetbridgeMetrics` | `linkReady`, `linkBaud`; when the bridge is associated — `wifiRssiDbm`, `wifiChannel`, `wifiSsid`; from the `Stats` response — `bridgeHeapFree`, `bridgeHeapMin`, `linkCrcErrors`, `linkOversize`, `linkRxFrames` |

`NetbridgeMetrics` does not publish `linkTxFrames`: the netlink host interface does not return a transmitted-frame counter.

## 5. Transport-Independent IoT Layer

### 5.1 Session and Transport

`iot::Session` is the single point through which application services communicate with the platform. It does not know whether MQTT or CoAP is used: the protocol differences are encapsulated in `iot::Transport`.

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

    Session --> Transport : uses
    Transport <|-- MqttTransport
    Transport <|-- CoapTransport
    Transport <|-- AlinkTransport
    Transport <|-- ThingsBoardTransport
    MqttTransport --> MqttClient
    AlinkTransport --> MqttClient
    ThingsBoardTransport --> MqttClient
    CoapTransport --> CoapClient
```

`Session` takes a `DeviceConfig` (host, port, product, device, access token) and a `hal::Storage`. It stores a fixed table of RPC methods, JSON and response buffers, maintains the request identifier sequence, and turns incoming messages into callbacks and RPC handler invocations.

### 5.2 Channels and Cogitor IoT v1 Paths

A single `channelPath()` table defines the path suffix for each channel. Short MQTT topics and CoAP resources are built from it.

**Uplink channels (device → platform):**

| Channel | Purpose | `channelPath()` | MQTT Short | MQTT Full (`iot/v1/<product>/<device>/up/…`) | CoAP |
| --- | --- | --- | --- | --- | --- |
| `Status` | Status/heartbeat | `s` | `v1/me/s` | `status` | `POST /v1/s` |
| `Telemetry` | Telemetry | `t` | `v1/me/t` | `telemetry/data` | `POST /v1/t` |
| `Events` | Events | `e` | `v1/me/e` | `events/post` | `POST /v1/e` |
| `AttrReport` | Attribute report | `a` | `v1/me/a` | `attributes/report` | `POST /v1/a` |
| `AttrRequest` | Attribute request | `a/req` | `v1/me/a/req` | `attributes/request` | `GET /v1/a` |
| `RpcResponse` | RPC response | `r/res` | `v1/me/r/res` | `rpc/response` | `POST /v1/r/res` |
| `RpcClientRequest` | RPC request to the device | `r/creq` | `v1/me/r/creq` | `rpc/request` | `POST /v1/r/creq` |
| `NtpRequest` | Time request | `n/req` | `v1/me/n/req` | `ntp/request` | `POST /v1/ntp` |
| `OtaVersion` | Firmware version | `o/ver` | `v1/me/o/ver` | `ota/version` | `POST /v1/o/ver` |
| `OtaQuery` | OTA query | `o/q` | `v1/me/o/q` | `ota/query` | `POST /v1/o/q` |
| `OtaProgress` | OTA progress | `o/p` | `v1/me/o/p` | `ota/progress` | `POST /v1/o/prog` |
| `Logs` | Logs | `l` | `v1/me/l` | `logs/report` | `POST /v1/l` |

For CoAP, most uplink channels are sent with `POST` to `v1/<channelPath>`; the exceptions are `NtpRequest` (`v1/ntp`), `OtaProgress` (`v1/o/prog`) and `AttrRequest` (`GET v1/a`).

**Downlink channels (platform → device):**

| Channel | Purpose | MQTT Short / legacy | MQTT Full tail | CoAP |
| --- | --- | --- | --- | --- |
| `AttrResponse` | Response with attributes | `a/res` | `attributes/response` | Response to `GET /v1/a` (tag `AttrResponse`), resource `v1/a/res` |
| `AttrUpdate` | Attribute update | `a/upd` | `attributes/update` | Observe `v1/a/upd` |
| `RpcRequest` | Incoming RPC | `r/req` | `rpc/request` | Observe `v1/r/cmd` |
| `RpcClientResponse` | Response to a device RPC | `r/cres` | `rpc/response` | Not set up as Observe |
| `NtpResponse` | Time response | `n/res` | `ntp/response` | Response to `POST /v1/ntp` (tag `NtpResponse`), resource `v1/n/res` |
| `OtaUpdate` | OTA task | `o/upd` | `ota/update` | Observe `v1/o/upd` |
| `OtaCancel` | OTA cancellation | `o/can` | `ota/cancel` | Not set up as Observe |

MQTT transport specifics:

- Short mode publishes `v1/me/<suffix>` and subscribes to `v1/me/a/res`, `v1/me/a/upd`, `v1/me/r/req`, `v1/me/r/cres`, `v1/me/n/res`, `v1/me/o/upd`, `v1/me/o/can`; the classifier also accepts the legacy prefix `v1/<suffix>`.
- Full mode publishes `iot/v1/<product>/<device>/up/<tail>` and subscribes to `iot/v1/<product>/<device>/down/#`; incoming messages are filtered by matching the product and device from the topic.
- The MQTT CONNECT uses `client_id` and `username` of the form `<product>.<device>`, the password is the access token, and a retained LWT is published to the status topic with the payload `{"online":false,"ts":0,"reason":"lwt"}` (QoS 1).
- For QoS 2 the SDK returns an error/does not support it: the transport works with QoS 0 and 1; `QoS::AtMostOnce` maps to QoS 0, the remaining values map to QoS 1.

CoAP transport specifics:

- Observe is set up for three resources: `v1/r/cmd` (`RpcRequest`), `v1/a/upd` (`AttrUpdate`) and `v1/o/upd` (`OtaUpdate`).
- Uplink requests are matched with responses by CoAP tag; `AttrResponse` and `NtpResponse` are given separate tags.
- Block1/Block2 and retransmissions are supported; the parameters are set in `CoapTransportOptions` (`response_timeout_ms`, `separate_response_timeout_ms`, `retransmit_ms`, `max_retransmit`, `initial_block_szx`).
- The transport limits the number of concurrently pending requests (`kOutboundQueueLimit = 24`) and sends RPC responses as urgent (`urgent`).
- Every `keepalive_s` (default 15 s) the transport sends an empty CON (CoAP ping, RFC 8323): NAT bindings and the DTLS association expire faster than the MQTT-style heartbeat, and Observe notifications pushed onto a dead association are lost silently.

### 5.3 Uplink Send Sequence

```mermaid
sequenceDiagram
    autonumber
    participant App as Application code or service
    participant S as Session
    participant T as Transport
    participant P as Platform

    App->>S: telemetry(json, QoS::AtLeastOnce)
    S->>S: JSON validation and buffering
    S->>T: send(Channel::Telemetry, json, qos, retain=false)
    T->>T: topic or path construction via channelPath()
    T->>P: MQTT PUBLISH / CoAP POST
    P-->>T: PUBACK / CoAP ACK
    T-->>S: Status::Ok
    S-->>App: Status::Ok
```

### 5.4 RPC and Attribute Handling Sequence

```mermaid
sequenceDiagram
    autonumber
    participant P as Platform
    participant T as Transport
    participant S as Session
    participant H as RPC handler
    participant App as Application code

    P->>T: downlink r/req or Observe v1/r/cmd
    T->>T: classify topic/resource as Channel::RpcRequest
    T-->>S: on_message(Channel::RpcRequest, json)
    S->>S: parse id, method, params
    S->>H: handler(params_json, JsonWriter)
    H-->>S: result code and response data
    S->>T: send(Channel::RpcResponse, response_json)
    T->>P: uplink r/res or POST v1/r/res

    P->>T: downlink a/upd or Observe v1/a/upd
    T-->>S: on_message(Channel::AttrUpdate, json)
    S-->>App: on_attribute_update(json)
    App->>S: attribute_report({"<extension>": <applied configuration>})

    P->>T: downlink a/res or response to GET /v1/a
    T-->>S: on_message(Channel::AttrResponse, json)
    S->>S: extract id and payload
    S-->>App: on_attribute_response(id, json)
```

For an unknown RPC method, `Session` produces a response with code `404`; errors and result codes are delivered to the platform in the standard JSON response. The names `rpc-list` and `rpc_list` are reserved: unless the application registers its own handler for them, `Session` answers with `code 0` and a `data` array of `{"method": "<name>"}` entries in registration order, which is the catalog the platform RPC console reads. A handler registered under `rpc-list` shadows the built-in answer and can add `description` and `params` schema; a catalog that does not fit into `COGITOR_IOT_RESP_BUF` returns `500`.

Two method names are taken by services rather than left to the application, and both stay out of the catalog unless the service that owns them is configured. `extensions::ExtensionService::start` registers `extension` and answers `list`, `status`, `transport.set`, `info`, `config-get`, `config-set`, `start`, `stop` and `restart`. The platform's dynamic-extension actions — `create`, `remove`, `install-*`, `source-*` — need a package store, a chunk sink and an ABI loader, which a builtin image has none of, so they answer `501` instead of `404`: the console reports an unsupported device rather than a mistyped extension name. `app::IotService::start` registers `reboot` only when `IotServiceOptions::reboot` is set (`hal::reboot` is the usual value) and claims the name once per object, so a restart does not register it twice; with the option null the name is left for the application. A `reboot` call writes `{"delayMs":N}` and returns `code 0`, and the reset happens on a later timer tick: `N` is the caller's `delayMs`, or `IotServiceOptions::reboot_delay_ms` when the payload carries none, a negative value means immediately, and the result is capped at `3600000` ms. The gap is what flushes the reply — a chip that is already down never sends the socket it answered with. The owed reset is served ahead of the link checks on the same tick, so a network that drops in the meantime does not cancel it, while `stop()` does cancel it and a call that arrives while the service is stopped answers `500`.

Every card `list` and `info` return carries `canStart` and `canStop` — whether the firmware really has an `ops.start` / `ops.stop` to call — beside `role`, and `reported.apps` repeats the same fields for the offline view. The console shows a lifecycle verb only when the flag says the device answers it, so a card like the display or the voice feed offers no Stop instead of replying `500` to one; absent flags mean false rather than true, which leaves an older image without the buttons. `restart` needs both verbs, while the remaining Stop guards — the active transport, the `core` role, extensions held by others — stay as disabled controls with a reason, because those states change without a reflash.

Desired attributes arrive as a flat JSON object. `extensions::ExtensionService::on_attribute_update` takes the keys that match a registered extension with a `set_config` operation and runs the value through the same path as the `config-set` RPC (a partial configuration update), then reports the actual configuration back as reported attributes — even when the write was rejected, so the desired/reported gap stays visible. Other keys are left to the application; extensions never read them.

Session control is one builtin card named `iot`, and `app::IotService` is what describes it: `iot_extension()` returns an `extensions::ExtensionDef` carrying the manifest and pointers into the service, and the application hands it to `extensions::ExtensionService::add()` after adding nothing but its dependencies. `ExtensionDef` and `ExtensionOps` are declared in a cogitor-core header, so the iot module gains no new build dependency. The name `iot` is meaningful to the platform: `iot_extension()` declares `role: "core"` and hands the card no `ops.stop`, so the console reads it as the core row that has no Stop or Restart to show — dropping the session would also drop the way back. So its controls are properties rather than lifecycle buttons: `logs` opens and closes the upload, `level` moves the floor (`trace`, `debug`, `info`, `warn`, `crit`; `error` and `fatal` are accepted as the platform's `crit`, and the case of the value does not matter), and `sync` is a momentary trigger — writing `true` sends one NTP request and reads back as `false`, so the next save arms it again instead of finding it already on. The card's `running` is the link itself (`online()`), and `start` stays the recovery affordance: bring the service up if it was stopped, or forget the backoff the failed attempts earned and try the link now. A write is validated in full before any of it lands: a payload with no recognised key or a malformed value gets `InvalidArg`, the RPC answers `400`, and the gate and the floor stay exactly where they were — including `{"logs":false,"level":"nope"}`, where one correct field must not smuggle in a wrong one. A sync the link cannot carry (no session, no `epoch_clock`, a request already in flight) is refused through `Unsupported`: an RPC reply has no room for an explanation, and refusing is the only way to tell the operator that no time arrived. A log that does not pass the gate answers `Status::Ok` without publishing: the caller does not distinguish "not wanted" from "could not send".

The card's lifecycle also settles the question of persisting desired state: `start` re-reads both the gate and the floor from `opts_`, so a reboot returns the device to its compiled defaults. The connect-time desired read-back is gone, and with it the extra `a/req` frame, the race between the `online` log and a read-back that has not landed, and the case where a stored "off" arrives as no push at all. The node still describes itself to the platform through `reported.apps`, where the card appears as `{"iot":{"kind":"builtin","role":"core","state":"running","version":"1.0.0","ram":0,"canStart":true,"canStop":false}}`: the Extensions tab enumerates extensions through a live `extension/list`, and that report remains the offline fallback. Extension configuration is not kept across reboots — a builtin image has neither a package store nor a desired push for extensions — so the gate is defined by the compiled defaults and by whatever the platform does with the card after the device connects. The desired-attribute mechanism from the previous paragraph still stands: applications whose extensions really do store configuration use it.

The driver and the engine describe their own cards too: `garland::LedStripService::extension_def()` returns the `led` card and `garland::GarlandService::extension_def()` returns the `garland` card with `dependsOn: "led"`, leaving the applet to call `add()`. The `led` manifest is a panel for one strip (abi 2): `gpio` (0..48), `attached` (the one status field: the device says whether a strip is live on that pin, and saving the checkbox asks for nothing), `count` (1..256), `brightness` (0..255), `color` as `RRGGBB`, and a momentary `action` out of `none`/`attach`/`detach`/`fill`/`clear`. The old `exports` list of RPC names is gone — it controlled nothing. Reading answers with the real strip: length and brightness come from the entry the service is holding, so what `led_attach` and `set_led` did shows up in the form as well and `attached` says whether that pin has a strip; `color` is the last paint asked for, and `action` always reads back as `none`. A write is validated as a whole before anything is applied — a broken number, a color that is not six hex digits, an unknown verb, or not one recognized key returns `InvalidArg` and moves neither the panel cursor nor the strip. The verb then runs through the same API the RPCs use: `attach` rebuilds the strip at the requested brightness and paints it `color` immediately, `fill`, `clear` and `detach` only work on an attached strip and answer `Unsupported` otherwise — an input mistake, not a device fault — and a pin the port refuses is `InvalidArg`. A `color` with no verb repaints the attached strip, because a field that does nothing would be decoration. `start`/`stop` are the service lifecycle rather than a redraw: stopping takes every strip down and makes `running` false. The `garland` card hands out the engine's own JSON — `garland::write_config` on read, `garland::set_config` with a `hal::Storage` save on write — so the strip array, mode, effect, intervals, brightness, timezone and both windows are editable from the form; an unknown effect is not an error but `off` (the whitelist), so the card cannot leave a strip in an unknown state.

## 6. Compatibility Adapters

The adapters are separate static libraries that are not part of the core. They implement the same `iot::Transport`, so `Session`, `IotService` and the application services do not change when switching to AliCloud Alink or ThingsBoard.

```mermaid
flowchart LR
    App["app::IotService and application code"] --> S["iot::Session"]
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

| Capability | Cogitor MQTT | Cogitor CoAP | AliCloud Alink | ThingsBoard |
| --- | --- | --- | --- | --- |
| Telemetry | `t` | `POST /v1/t` | `/sys/<pk>/<dn>/thing/event/property/post` | `v1/devices/me/telemetry` or `v2/t` |
| AttrReport | `a` | `POST /v1/a` | the same property post | `v1/devices/me/attributes` or `v2/a` |
| AttrRequest | `a/req` | `GET /v1/a` | `/sys/<pk>/<dn>/thing/property/desired/get` and `delete` | `v1/devices/me/attributes/request/<id>` or `v2/a/req/<id>` |
| AttrUpdate | `a/upd` | Observe `v1/a/upd` | `/sys/<pk>/<dn>/thing/service/property/set` | `v1/devices/me/attributes` or `v2/a` |
| AttrResponse | `a/res` | response by tag | `/sys/<pk>/<dn>/thing/property/desired/get_reply` and `delete_reply` | `v1/devices/me/attributes/response/<id>` or `v2/a/res/<id>` |
| RPC request/response | `r/req` / `r/res` | Observe `v1/r/cmd` / `POST v1/r/res` | `/sys/<pk>/<dn>/thing/service/<method>` / `.../_reply` and `property/set_reply` | `v1/devices/me/rpc/request/<id>` / `response/<id>` or `v2/r/...` |
| Events | `e` | `POST /v1/e` | `/sys/<pk>/<dn>/thing/event/<type>/post` | Not supported |
| Logs | `l` | `POST /v1/l` | `/sys/<pk>/<dn>/thing/log/post` | Not supported |
| NTP | `n/req` / `n/res` | `POST /v1/ntp` | `/ext/ntp/<pk>/<dn>/request` and `response` | Not supported |
| OTA | `o/*` | `/v1/o/*`, Observe `v1/o/upd` | `/ota/device/inform/...`, `/ota/device/progress/...`, `/ota/device/upgrade/...`, `/sys/.../thing/ota/firmware/get` | Not supported |

AliCloud adapter details:

- `AlinkTransport` uses `proto::mqtt::Client` and converts the internal JSON into the Alink format: a property post with `id`, `params`, `version`; events — with `type`, `data`, `ts`; logs — with `utcTime`, `logLevel`, `module`, `logContent`; RPC responses — bound to the method through a table of the last incoming requests.
- An incoming `/sys/.../thing/service/property/set` is classified as `AttrUpdate` and converted into the attributes JSON; the remaining `thing/service/<method>` — as `RpcRequest`, and the response goes to `thing/service/<method>/_reply`.
- Incoming desired-get/delete replies and NTP/OTA messages are decoded into `AttrResponse`, `NtpResponse`, `OtaUpdate` or `OtaCancel` (by code `1000` / `-1`).
- `AlinkTransport` subscribes to the service topics, desired-reply and property-set-reply.

ThingsBoard adapter details:

- Two topic styles are supported: `TopicStyle::Standard` (`v1/devices/me/...`) and `TopicStyle::Short` (`v2/t`, `v2/a`, `v2/a/req/<id>`, `v2/a/res/<id>`, `v2/r/req/<id>`, `v2/r/res/<id>`).
- Incoming attributes (`v1/devices/me/attributes` / `v2/a`) are treated as `AttrUpdate`; RPC requests are converted into `RpcRequest` with `id`, `method`, `params`, and responses are published to `rpc/response/<id>` / `v2/r/res/<id>`.
- An incoming attribute response accepts both `client`/`reported` and `shared`/`desired` and normalizes to `{"id":...,"reported":...,"desired":...}`.
- `ThingsBoardTransport` works only through the MQTT client; events, logs, NTP and OTA are not supported in it.

## 7. Native HTTP/1.1 Extra

`http` is an independent optional layer on top of `hal::Stream`: it does not depend on `iot`, `proto`, `fs` or `app` and does not own network sockets. The client takes an already created stream (`hal::Stream&`, including `hal::TlsStream`), and the server serves an accepted connection via `Server::handle_connection(hal::Stream&)`; accepting connections remains the platform's task.

```mermaid
flowchart LR
    subgraph ClientSide["Client"]
        AppC["Application"] --> Client["http::Client<br/>keep-alive · Host · Content-Length"]
        Client --> ConnC["http::Connection<br/>receive buffer"]
        Client --> MsgC["Request / Response<br/>Headers · BodyReader"]
    end

    Stream["hal::Stream / hal::TlsStream"]
    ConnC <--> Stream

    subgraph ServerSide["Server"]
        Server["http::Server<br/>routes · limits"] --> Ctx["RequestContext<br/>read_body · send/begin_chunked · write"]
        Ctx --> ConnS["http::Connection"]
        Handlers["Handlers"] --> Ctx
    end
    Stream <--> ConnS
```

| Component | Purpose |
| --- | --- |
| `Headers` | Fixed-capacity header table: names and values are copied into the built-in buffer, name comparison is case-insensitive, `set()` replaces all headers with the same name |
| `Connection` | Buffered reading from `hal::Stream`: header/status line, exact body reading, writing that distinguishes `Closed` from `IoError` |
| `Request`, `Response` | Parsing and serialization of the start line and headers; `Request` stores the method (including `Other` with text), target, version and query |
| `BodyReader` | Incremental body decoder: `Content-Length`, chunked (extensions and trailers), close-delimited responses; the `max_body_bytes` limit; error state and `drain()` |
| `Client` | HTTP/1.1 client with keep-alive, automatic request framing and streaming of the response into a `BodySink` |
| `Server`, `RequestContext` | Server protocol engine with a route table, streaming body reading, and fixed/chunked responses |

### 7.1 Client

- `ClientOptions` sets the connect and I/O timeouts, the response body size limit, and whether keep-alive is allowed. `Client::request()` opens or reuses a stream, sends the request, parses the final response header, and passes the body to a `BodySink` (or reads and discards it when no sink is given).
- For HTTP/1.1 the caller must pass exactly one non-empty `Host`; an empty or duplicated `Host` and an invalid method/target/version are rejected before sending. When the host or port changes, the connection is reopened.
- The client manages framing itself: caller-supplied `Content-Length` and `Transfer-Encoding` headers are forbidden (`InvalidArg` is returned). `Content-Length` is added automatically for a non-empty body and for `POST`/`PUT`/`PATCH`, and `Connection` is derived from the version and the keep-alive settings.
- Intermediate `1xx` responses are skipped (up to four in a row); in a regular `request()` a `101 Switching Protocols` response returns `Unsupported`. A separate `Client::upgrade()` is provided for the upgrade protocols: it sends the request with `Upgrade`/`Connection: upgrade` and an empty body, accepts `101` without a body, keeps the bytes already buffered after the header, and leaves the stream open (`upgraded() == true`); subsequent `request()` calls before `close()` return `Busy`. For `HEAD`, `1xx`, `204` and `304` the body is not read; for a response without `Content-Length`/`Transfer-Encoding` the body is read until the stream is closed.
- The connection remains usable for the next request (`reusable() == true`) only if the request and the response allow keep-alive, the body has been fully read, and there was no close-delimited body. Any validation error, timeout, sink error, or stream break closes the connection.

### 7.2 Server

`Server` stores up to `COGITOR_HTTP_MAX_ROUTES` routes and matches the path exactly, ignoring the query. The `Other` method has no routes and yields `501 Not Implemented`; `HEAD` uses an explicit `HEAD` route and, in its absence, the `GET` route with the response body suppressed. Re-registering a method+path pair returns `AlreadyExists`, a table overflow returns `Full`.

```mermaid
sequenceDiagram
    autonumber
    participant C as http::Client
    participant S as http::Server
    participant H as Handler
    C->>S: POST /api/cmd HTTP/1.1 + Host + Content-Length
    S->>S: header parsing, Host and framing validation
    S->>H: dispatch(RequestContext)
    loop Request body
        H->>S: read_body()
        S-->>H: streaming bytes
    end
    H->>S: begin_chunked(200) · write() · finish()
    S-->>C: HTTP/1.1 200 OK + Transfer-Encoding: chunked
    C->>C: BodySink / drain, body completion check
    C->>S: next request on the same stream
    S-->>C: handler response or 404 / 405 / 501
```

Automatic server responses:

| Situation | Response |
| --- | --- |
| Invalid start line, header, CRLF, version, target or `Host` | `400 Bad Request` |
| The line, target, header count or total header size limit is exceeded | `431 Request Header Fields Too Large` |
| Invalid or unsupported `Expect` (including a duplicate and HTTP/1.0) | `417 Expectation Failed` |
| Unknown method (`Method::Other`) or unknown transfer coding | `501 Not Implemented` |
| `max_body_bytes` exceeded | `413 Payload Too Large` |
| No route for the path | `404 Not Found` |
| The path exists, but the method is not registered | `405 Method Not Allowed` with an `Allow` header |
| The handler did not start a response on a body read error or another error | `408 Request Timeout`, `413`, `400`, `501` or `500` according to the error code |

Processing details:

- `Expect: 100-continue` (case-insensitive, HTTP/1.1 only) is acknowledged with an intermediate `HTTP/1.1 100 Continue\r\n\r\n` before the handler is called.
- The handler reads the body in a streaming fashion via `RequestContext::read_body()` and can discard it with `discard_body()`. If the body is neither fully read nor discarded by the time the response starts, the server forcibly closes the connection (`Connection: close`) so as not to break the framing of the next request.
- The response is sent either as fixed (`send()`, `begin_fixed()` + `write()` + `finish()`) or chunked (`begin_chunked()`). On HTTP/1.0 a chunked response is converted to close-delimited and requires closing the connection. For `HEAD` and the `204`/`304` statuses the body is suppressed, while `Content-Length` for `HEAD` keeps the declared size.
- The `Content-Length`, `Transfer-Encoding` and `Connection` headers are reserved for the server: passing them in `Headers` returns `InvalidArg`. The response code must be in the range `200..599`, and the reason and `Content-Type` are validated for allowed characters and length. The exception for Connection/Upgrade is `RequestContext::send_upgrade()`: it sends `101 Switching Protocols` with the headers passed (without `Content-Length`/`Transfer-Encoding`), marks the connection as switched, and makes `Server` close the stream after the handler returns. Writing beyond `content_length` returns `Full`, writing less before `finish()` returns `InvalidArg`.
- By default an HTTP/1.1 connection is reused; HTTP/1.0 only with an explicit `Connection: keep-alive` and no close-delimited body. `max_requests_per_connection` sets the request limit per connection; an idle stream ends servicing normally, a timeout on partially received headers or body returns `408`.

### 7.3 Framing and Embedded Constraints

- Parsing is strict: a single start line with single spaces, CRLF only, no obs-fold, allowed method tokens and target, limited line and header sizes. Duplicate or conflicting `Content-Length`/`Transfer-Encoding` count as a parse error, an unknown transfer coding as `Unsupported`; chunk sizes and overflows are checked before the data is read.
- Protocol errors before routing are sent with `Connection: close`; automatic `404`/`405`/`501` keep the negotiated keep-alive if the request was valid.
- The HTTP code uses only fixed buffers and arrays: no `std::string`, dynamic containers, exceptions, RTTI or mutable statics. Capacities are set by the `COGITOR_HTTP_*` macros (see [Memory Budget](#15-memory-budget)); the `cogitor_http` target is built with the same embedded flags as the core.

## 8. OTA Update (Optional Extra)

`ota` is a baseline layer, always built, implementing the Cogitor IoT OTA contract on top of `hal::BlockDevice` and an abstract `Downloader`. The engine (`manifest`, `target`, `updater`) does not depend on HTTP and is part of the `cogitor_ota` target; the HTTP downloader `HttpDownloader` is added to it only when `COGITOR_EXTRA_HTTP=ON`, with the public macro `COGITOR_OTA_HAVE_HTTP=1`. The `cogitor/ota/ota.hpp` header pulls in all components, including `http_downloader.hpp` when the macro is present. `esp32::EspOtaTarget` belongs to the ESP-IDF port rather than to this layer: it is compiled into `cogitor-esp32` unconditionally.

Protocol connectivity is provided by `iot::Session`: the uplink methods `ota_version()`, `ota_query()`, `ota_progress()` publish `o/ver`, `o/q`, `o/p`, while the `on_ota_update` and `on_ota_cancel` callbacks receive `o/upd` and `o/can`. `app::OtaService` is the bridge between the two: it owns those callbacks, parses the manifest on the transport callback, installs it later on the loop thread through `ota::Updater`, forwards progress into `ota_progress()` and reports the installed version with `ota_version()`.

```mermaid
flowchart TB
    subgraph Input["OTA input"]
        Update["Session::on_ota_update<br/>o/upd JSON"]
        Cancel["Session::on_ota_cancel<br/>o/can"]
        Progress["Session::ota_progress<br/>o/p"]
        Version["Session::ota_version<br/>o/ver"]
    end
    subgraph Bridge["cogitor_app"]
        Svc["app::OtaService<br/>queue on Loop · skip · cancel · report"]
    end
    subgraph Engine["cogitor_ota"]
        Manifest["parse_manifest · parse_url<br/>Manifest · Url"]
        Updater["Updater<br/>progress · cancellation · SHA-256"]
        Downloader["Downloader<br/>interface"]
        HttpDl["HttpDownloader<br/>if COGITOR_EXTRA_HTTP"]
        Target["FirmwareTarget<br/>interface"]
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
    Target -.-> EspTarget
    EspTarget --> OtaApi["esp_ota_* · otadata"]
    Cancel -.-> Svc
    Svc --> Progress
    Svc --> Version
    Updater -.->|progress · cancel poll| Svc
```

| Component | Purpose |
| --- | --- |
| `Manifest`, `Url`, `parse_manifest`, `parse_url` | Strict parsing of `o/upd` and of the firmware URL into fixed structures without dynamic memory |
| `is_valid_sha256_hex`, `sha256_matches` | Validation of a 64-character hex string and comparison against `core::Sha256Digest` case-insensitively |
| `Downloader`, `ChunkSink` | Streaming download abstraction: bytes are passed to the sink, and on success the declared `content_length` or `0` is returned |
| `HttpDownloader` | `Downloader` on top of `http::Client`: GET, `Host` with IPv6 brackets and port, `200 OK` only, no redirects |
| `FirmwareTarget` | Image destination contract: `begin(expected_size)`, `write(bytes)`, `finish()`, `abort()` |
| `BlockDeviceTarget` | Sequential writing to an aligned region of a `hal::BlockDevice`: erasing each affected block before the first write, size validation and `sync()` |
| `esp32::EspOtaTarget` | `FirmwareTarget` over `esp_ota_*` in the `cogitor-esp32` port: IDF picks the slot and the commit changes the boot partition |
| `Updater`, `UpdaterOptions` | Synchronous `parse → begin → download → checksum → finish` pipeline with progress, cancellation, image limit and re-entrancy protection |
| `app::OtaService` | Session bridge: owns `on_ota_update`/`on_ota_cancel`, queues the install on the `Loop`, forwards progress, skips the version the device already runs, pumps `Session::poll(0)` for cancellation and reports the installed version |

### 8.1 Manifest and URL

`parse_manifest()` accepts a JSON object only and validates the fields:

| Field | Required | Rules |
| --- | --- | --- |
| `version` | yes | Non-empty string no longer than `COGITOR_OTA_VERSION_MAX`; overflow — `Full` |
| `module` | no | Defaults to `main`; an empty string also means `main`; overflow — `Full` |
| `size` | no | Non-negative integer; absence or `0` means unknown size; negative, fractional, string or `null` — `ParseError` |
| `url` | yes | Non-empty string validated by `parse_url()`; URL errors and a scheme other than `http`/`https` are propagated (`Unsupported` for the scheme) |
| `sha256` | yes | Exactly 64 hex characters (case does not matter); any other value or length — `ParseError` |
| `stream` | no | Absence or an empty string — download by URL; any non-empty value (including `mqtt`) — `Unsupported` |
| `force` | no | Strict JSON `true`/`false`, default `false`; a number, string or `null` — `ParseError` |

Unknown fields are ignored. String values are decoded with JSON escaping; unsupported escape sequences and control characters (`< 0x20`, `0x7f`) in the decoded value are rejected as `ParseError`. `Manifest` and `Url` are trivially copyable and are stored entirely in fixed fields.

`parse_url()` supports only `http://` and `https://` (the scheme is case-insensitive), the default port `80`/`443`, an explicit port `1..65535`, IPv4/domain names and a bracketed IPv6 literal. The IPv6 host is stored without brackets in `Url::host`, and `ipv6=true` tells the downloader to add brackets to the `Host` header. The path is normalized: an empty path becomes `/`, and a target starting with `?` gets a leading `/`. Rejected are an empty host, userinfo (`@`), a fragment (`#`), a backslash, spaces, control and non-ASCII characters, invalid host characters, several colons outside IPv6 brackets, unclosed or invalid IPv6 brackets, and an invalid port. Overflow of the host, target or overall URL capacities returns `Full`.

### 8.2 Target and Downloader

`BlockDeviceTarget` takes a device, an offset and an optional maximum region size. `begin(expected_size)` validates the geometry (`erase_size != 0`, capacity a multiple of the erase size, offset and `max_size` aligned and within the device); a known expected size larger than the region is rejected with `Full`. `write()` checks region overflow before any erase operations, then erases each block the write reaches exactly once and programs the bytes at the current position. `finish()` requires the written amount to match the expected size exactly when that size is known and calls `sync()`; if `sync()` fails the target stays active so the caller can run `abort()`. `abort()` resets the handle state but does not erase blocks already written. A repeated `begin()` after `finish()`/`abort()` starts the image over, while `begin()` with an active target returns `Busy`.

`HttpDownloader` creates a GET request through `http::Client`, builds the `Host` (with brackets for IPv6; the port is added only if it differs from the default port) and passes the response body to a `ChunkSink`. Only `200 OK` is accepted: other statuses, including redirects, return `IoError`, and the body of a non-`200` response is not passed to the sink. The code itself is recorded in `last_error().http_status`, because that is the path on which the failure becomes visible. After successful completion `content_length` is taken from the `Content-Length` header (or `0` if no length is set, for instance for chunked/close-delimited); on any error `content_length` is reset to `0`. A sink error aborts the request and closes the connection. For HTTPS the caller passes a configured `hal::TlsStream`; the downloader does not perform TLS itself.

```mermaid
sequenceDiagram
    autonumber
    participant App as Application / Updater
    participant U as ota::Updater
    participant D as Downloader
    participant T as FirmwareTarget
    App->>U: install(manifest_json, progress, cancel)
    U->>U: parse_manifest + policy validation
    U-->>App: progress(module, 0, "Starting OTA download")
    U->>U: cancellation and image limit polling
    U->>T: begin(size)
    U->>D: fetch(url, ChunkSink, content_length)
    loop Each chunk
        D->>U: on_chunk(bytes)
        U->>U: cancellation · size · SHA-256
        U->>T: write(bytes)
        U-->>App: progress(module, 1..99, "Downloading firmware")
    end
    D-->>U: Status + content_length
    U->>U: size and SHA-256 validation
    U->>T: finish()
    U-->>App: progress(module, 101, "OTA complete")
```

### 8.3 Updater Contract

`Updater::install()` is synchronous and runs in the calling thread. The step order is:

1. Busy check (`busy`): re-entering during an install returns `Outcome::Busy` and reports `ota busy` (step `-1`).
2. Parsing the JSON (`install(json)`) or manual validation of a `Manifest`: non-empty version, valid URL and correct SHA-256. Errors yield `Outcome::InvalidManifest`; for raw JSON the report module is `main`.
3. Report `0` with the description `Starting OTA download`; cancellation check; when the size is known — a check of `UpdaterOptions::max_image_bytes`; `target.begin(size)`.
4. Download via `Downloader`; every non-empty chunk checks cancellation, overflow of `max_image_bytes` and of the declared size, writes to the target and updates SHA-256. An empty chunk is not written but also polls cancellation.
5. After the download, sink/downloader errors, cancellation, a `size` mismatch, `content_length` and whether the image is empty (`empty image`) are checked, then the image SHA-256 is compared against the manifest's `sha256`.
6. `target.finish()` is called only after a successful SHA-256 check, after which step `101` (`OTA complete`) is sent. On any failure after `begin()`, `target.abort()` is called.

Progress follows the `o/p` contract: `0` — start, `1..99` — download, `101` — completion, negative values — errors. Intermediate percentages are computed as `floor(100 * received / size)`, capped at `99`, and are sent when the value is not less than the previous report plus `progress_step`; a `progress_step` outside the range `1..99` is normalized to `10`. When the size is unknown (`size == 0`) only `0` and the final step are sent, and `content_length` and `max_image_bytes` are used to control the actual amount transferred.

| Situation | `Outcome` | Step | `desc` |
| --- | --- | --- | --- |
| Successful validation and `finish()` | `Completed` | `101` | `OTA complete` |
| Invalid/unsupported manifest, invalid URL or SHA | `InvalidManifest` | `-1` | `invalid OTA manifest` |
| Re-entering while an install is active | `Busy` | `-1` | `ota busy` |
| Downloader error, size mismatch, empty image, `max_image_bytes` exceeded | `DownloadFailed` | `-1` | `download failed: <cause>` / `size mismatch` / `empty image` / `image too large` |
| SHA-256 mismatch | `ChecksumFailed` | `-2` | `sha256 mismatch` |
| `begin`, `write` or `finish` error of the target | `FlashFailed` | `-3` | `flash begin failed` / `flash write failed` / `flash finish failed` |
| Cancellation before the start, after `begin`, during a chunk or before commit | `Cancelled` | `-4` | `cancelled` |

Cancellation is polled by a `function_ref<bool()>` callback at these points: before the start, after `begin`, before each chunk, and after the download completes before validation/commit. The progress and cancellation callbacks are cleared after completion or an error, so the `Updater` instance can be reused; meanwhile `busy` protects against a reentrant call from the progress callback.

**Download failure cause.** `download failed` is never sent bare: `Updater::describe_download()` appends the failure class collected by `Downloader::last_error()` (`ota::DownloadError` — a `hal::OpenFailure` plus the HTTP status; the default implementation returns an empty structure, so custom downloaders keep compiling). The precedence is: HTTP status (`HTTP 404`, `HTTP 503` — the server answered, so a stale URL is distinguishable from a backend that cannot serve the artifact), then the connect class (`host not found`, `socket unavailable`, `connection refused`, `network unreachable`, `connect timeout`, `TLS certificate not trusted`, `TLS handshake failed`), then `status_name(Status)` for every code except `IoError`, which the ports use as a catch-all and repeating it adds nothing. The port decides the connect class: `hal::Stream::open_failure()` defaults to `Unknown`; the ESP32 port separates DNS, socket, connect and TLS from esp-tls error codes, `errno`/`SO_ERROR` and certificate-verify flags; the host port maps winsock codes (its own `connect_failure` on Windows) and POSIX `errno`, the Linux port maps `errno` (`cogitor/hal/detail/link_errno.hpp`); STM32 stays at `Unknown`, as does any stream that does not classify its own failure. The description buffer is a `FixedString<COGITOR_OTA_REASON_MAX>` (48 bytes) with no allocations; on overflow the short `download failed` is sent instead.

**Platform integration.** `Updater` contains no loader of the image into the running firmware and does not manage bank switching: `BlockDeviceTarget` writes a raw region of a `hal::BlockDevice` and on its own never changes the boot slot. It should not be pointed at the partition the current firmware runs from without bootloader support for switching. For a custom dual-bank bootloader the platform implements `FirmwareTarget` on top of it; for ESP-IDF the implementation already ships in the SDK as `ota::esp32::EspOtaTarget` (header `cogitor/ota/esp_ota_target.hpp`, source compiled into the `cogitor-esp32` component unconditionally). `begin()` takes the next app slot through `esp_ota_get_next_update_partition()` and returns `NotFound` on a single-slot table, `write()` is `esp_ota_write()` with slot-overflow checking, `finish()` is `esp_ota_end()` with an exact-length check plus `esp_ota_set_boot_partition()`, and `abort()` is `esp_ota_abort()`. IDF picks the slot rather than the caller, so the target cannot be aimed at the running partition; the switch takes effect on the next reset, and without `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` the image is considered good immediately. The `force` field is parsed and stored, but the decision to apply it is made by the application — `app::OtaService` applies it as "install even if this version is already running".

**Execution constraints.** `Updater` and `HttpDownloader` use no heap, exceptions, RTTI or threads; all buffers are fixed (`COGITOR_OTA_*`, `COGITOR_HTTP_*`). `install()` blocks the calling thread for the duration of the network operations, so it is run from a `core::Loop` task or a separate platform worker context, and a single `Updater`/`FirmwareTarget` must not be used from two places at once. Cancellation does not interrupt a blocking socket read instantly: it is checked as chunks arrive; read timeouts are set by `http::ClientOptions`.

### 8.4 Session Bridge (`app::OtaService`)

`app::OtaService` is the only OTA consumer in the SDK: without it `o/upd` and `o/can` arrive on `Session` and are dropped. It is built into `cogitor_app` always (the ESP-IDF component `cogitor-app` keeps the source and the `cogitor-ota` requirement in its base list), takes a `Downloader`, a `FirmwareTarget` and `OtaServiceOptions`, and starts after `IotService` so that it stops before the session is torn down.

```mermaid
sequenceDiagram
    autonumber
    participant P as Platform
    participant S as iot::Session
    participant O as app::OtaService
    participant L as core::Loop
    participant U as ota::Updater

    P-->>S: o/upd (manifest JSON)
    S->>O: on_ota_update(json)
    O->>O: parse_manifest (reject → step -1 "invalid OTA manifest")
    O->>L: post(run_job)  (queue full → step -1)
    L->>O: run_job
    O->>O: current_version == manifest.version and not force?
    O-->>S: ota_progress(101 "version already installed") + ota_version
    O->>U: install(manifest, report, cancelled)
    U-->>S: ota_progress 0 / 1..99 / 101
    U->>O: cancelled()
    O->>S: poll(0)
    P-->>S: o/can ({"module":"main","reason":"..."})
    S->>O: on_ota_cancel(json)
    O-->>U: true → abort, target.abort(), step -4
    U-->>O: Outcome::Completed
    O-->>S: ota_version(version, module)
    O->>O: on_installed(ctx) — typically a reboot that does not return
```

Behavior details:

- **Deferral.** The transport callback only parses and stores the manifest, then posts the install, so a download never blocks packet processing. `pending()` reports a queued job, `installing()` reports an install in progress.
- **Re-entrancy.** `ota::Updater` borrows the module name from the `Manifest` it is installing, so the running job keeps its slot. A manifest for a different version pushed while an install is running is refused with step `-1` (`ota busy`); a re-push of the running job is ignored, which matters because the platform flushes pending jobs on every reconnect. The refusal cannot be aimed at one job: the platform resolves `o/p` by device only (`UPDATE ota_jobs … WHERE device_pk=? AND status IN ('pending','running')`), so the `-1` also fails the job being installed — a false failure the later version report corrects, which is preferable to a job that reads as pending forever.
- **Cancellation.** `Session::poll(0)` runs inside the cancellation callback — the only place the session is served while the loop is busy — so a cancel pushed during the download still lands. A cancel without a `module`, with an empty one, or with the module of the held job sets the cancellation flag; a job cancelled before its install starts is reported as step `-4` with `cancelled before install` and the image is not fetched.
- **Version policy.** `OtaServiceOptions::current_version` should be the same string reported through `IotServiceOptions::fw_version`; a matching version is skipped unless the manifest sets `force`, and the skip still closes the job on the platform with step `101` plus an `o/ver` report instead of leaving the job running.
- **Completion.** After `Outcome::Completed` the service reports `ota_version(job.version, job.module)` and only then calls `on_installed`, so the platform learns the version even when the hook reboots the device immediately.
- **Callback ownership.** `start()` saves and overrides `Session::on_ota_update`/`on_ota_cancel`; `stop()` restores them. The loop must keep polling the session, which `IotService` does on its poll timer.

`OtaService` performs no reboot and no image-slot bookkeeping of its own: those belong to the `FirmwareTarget` implementation and to `on_installed`.

## 9. WebSocket and SSE (Optional Extra)

`ws` and `sse` are part of the `cogitor_ws` target (alias `cogitor::ws`), which is built when `COGITOR_EXTRA_WS=ON` and links against `cogitor::http`. Both components work on top of `http::Connection` and `hal::Stream`/`hal::TlsStream` and are not part of `cogitor_app`, `cogitor_iot` or the adapters. For WebSocket, the base `http::Client` gained the `upgrade()` method and `http::RequestContext` gained `send_upgrade()`: they send and receive `101 Switching Protocols`, keep the bytes already read after the response header, and leave the stream open for the subsequent frame exchange.

```mermaid
sequenceDiagram
    autonumber
    participant C as ws::WebSocketClient
    participant H as http::Client / http::Server
    participant S as ws::WebSocketServer
    participant RH as Handler
    C->>H: GET + Upgrade: websocket + Connection: Upgrade<br/>Sec-WebSocket-Key + Sec-WebSocket-Version: 13
    H->>S: RequestContext
    S->>S: validation of method, version, Host, Upgrade, version 13 and key
    S->>H: send_upgrade(101, Upgrade, Connection, Sec-WebSocket-Accept)
    H-->>C: HTTP/1.1 101 Switching Protocols
    S->>RH: handler(Connection, request)
    loop RFC 6455 frames
        C->>S: masked Text/Binary/Ping/Close
        S-->>C: frame text/binary/pong/close
    end
    RH-->>S: return
    S->>C: Normal close (if the connection is still open)
```

| Component | Purpose |
| --- | --- |
| `handshake.hpp` | Validation of `Sec-WebSocket-Key` (canonical base64 of exactly 16 bytes), key generation, computation of `Sec-WebSocket-Accept` |
| `Connection` | RFC 6455 framing engine on top of an already upgraded `http::Connection`: role, masking, lengths, fragmentation, control frames, close handshake, UTF-8 and the message limit |
| `WebSocketClient` | Blocking client on top of `hal::Stream`: HTTP/1.1 upgrade, validation of the 101 response, sending and receiving messages |
| `WebSocketServer` | `http::Server` GET-route handler: validation of the upgrade request, the 101 reply and the call of the user's `WebSocketHandler` |
| `sse::Parser` | Incremental `text/event-stream` parser with fixed buffers |
| `sse::Writer` | Serialization of SSE fields and events into an `http::Connection` or a user sink |
| `sse::Client` | Blocking SSE client on top of `hal::Stream`: GET, parsing of `200 text/event-stream` and streaming delivery of events |

### 9.1 Handshake and HTTP Upgrade

- `WebSocketClient::connect()` builds the `Host` (with IPv6 brackets and port), `Upgrade: websocket`, `Connection: Upgrade`, a random `Sec-WebSocket-Key` and `Sec-WebSocket-Version: 13`; the optional `subprotocol` is passed as a single token in `Sec-WebSocket-Protocol`. User `extra_headers` are copied before the mandatory headers; reserved names (`Host`, `Upgrade`, `Connection`, `Sec-WebSocket-*`, `Content-Length`, `Transfer-Encoding`) are rejected with `InvalidArg`.
- The response must be `101` over HTTP/1.1, without a body, with a single `Upgrade: websocket`, the `upgrade` token in `Connection`, a single `Sec-WebSocket-Accept` equal to `Base64(SHA1(key + GUID))`, and no `Sec-WebSocket-Extensions`. If a subprotocol was requested, the server must return exactly one matching value; a mismatch or a duplicate is a `ParseError`. Non-101 responses return `Unsupported`, transport/parse errors return the corresponding `Status`.
- `WebSocketServer::on_request()` is meant to be registered as a GET route in `http::Server`. A non-GET yields `405` with `Allow: GET`; HTTP/1.0, a duplicated `Host`, an incomplete body, or a missing or duplicated `Upgrade` or `Connection: upgrade` yields `400`. A missing protocol version or one other than `13` yields `426 Upgrade Required` with `Sec-WebSocket-Version: 13`, while a duplicated `Sec-WebSocket-Version` yields `400`; a missing, duplicated or non-canonical key yields `400`.
- After `101` the server creates a `ws::Connection` with the `Server` role, passes it to the handler together with the original `http::Request`, and closes the underlying stream after the handler returns. If the handler leaves the connection open and sends no close, the server sends a close with code `1000`.

### 9.2 Frames, Fragmentation and Close Handshake

- `ws::Connection` is a platform-independent framing engine. The client masks outgoing frames and rejects masked incoming ones, the server does the opposite; a violation yields a protocol close `1002`.
- The RSV bits are checked (extensions are not supported), along with known opcodes, canonical 7/16/64-bit lengths, control frame constraints (FIN, payload of at most 125 bytes) and the validity of close codes. The text and reason of a close frame are checked for valid UTF-8; errors yield close `1007`, overflow of `COGITOR_WS_MAX_MESSAGE` yields `1009`.
- `receive()` assembles fragmented messages into a fixed buffer, allows control frames between fragments, automatically answers `pong` to a `ping`, and returns a `MessageView` valid until the next `receive()` call. Upon receiving a close, the connection sends an echo close with the same code (the reason is truncated to `COGITOR_WS_CLOSE_REASON_MAX`) and returns `Closed`; the reason and code are available via `close_code()`/`close_reason()`.
- `send_text()`, `send_binary()`, `send_ping()`, `send_pong()`, `send_close()` and `send_close_empty()` return `Closed` after a close has been sent or received, or after a fatal error. A timeout on an idle connection is not fatal; a timeout in the middle of a frame or header ends the connection with an error.

### 9.3 Blocking WebSocket Client

`WebSocketClient` owns an `http::Client` configured without keep-alive and a `ws::Connection` with the client role. After a successful `connect()` the send methods delegate frames to the engine, and `receive()` marks the connection closed on any error other than `Timeout`. `close()` closes the transport immediately without generating a close frame. Like the other blocking components, the client uses no heap, exceptions, RTTI or threads; all buffers are fixed (`COGITOR_WS_*`, `COGITOR_HTTP_*`).

### 9.4 SSE: Parser and Writer

`sse::Parser::feed()` accepts arbitrary byte fragments, so a line or an event may span call boundaries:

- A leading UTF-8 BOM (`EF BB BF`) is dropped, even if its bytes arrive in different chunks; line breaks are recognized as CR, LF and CRLF, including a CRLF split between chunks.
- Comment lines (`:`) are ignored; the `event`, `data`, `id` and `retry` fields are parsed with one leading space after the colon removed. Unknown fields are ignored.
- Several `data` lines of one event are joined with `\n`; an empty line dispatches the event only if there was at least one `data` field. Without an `event` field the event type is `"message"`. An empty field or a missing `id` does not reset the stored `last_event_id`; an `id` containing NUL is ignored.
- `retry` accepts decimal digits only and saturates at `UINT32_MAX`; an invalid value leaves the previous `retry_ms` unchanged. Overflow of a line, event name, data or id puts the parser into a sticky `Full` state, and subsequent `feed()` calls return the same error until `reset()`.
- `EventHandler` is a `function_ref<void(const EventView&)>`; `EventView` points into the parser buffers and is valid until the next `feed()`. `last_event_id()`, `has_last_event_id()`, `retry_received()` and `retry_ms()` are available after dispatch.

`sse::Writer` writes fields through an `http::Connection` or a `Sink` (`function_ref<Status(std::span<const uint8_t>)>`, for instance `cogitor::bind` on `http::RequestContext::write`). `write_comment()`, `write_retry()`, `write_id()` and `write_event()` check CR/LF/NUL before the first write; multi-line `data` is split into several `data:` lines, and `write_event()` ends the event with an empty line.

### 9.5 Blocking SSE Client

`sse::Client::open()` sends a `GET` with `Host`, `Accept: text/event-stream`, `Cache-Control: no-cache` and an optional `Last-Event-ID`, and validates `200 OK` and the `text/event-stream` media type (parameters after `;` are allowed). The body is decoded incrementally for `Content-Length`, `chunked` (with extensions and trailers) and close-delimited responses. `receive()` returns one event at a time; the `EventView` is copied into the client's internal `FixedString`s and stays valid until the next call. An idle timeout does not close the connection and preserves the framing and parser state; after the stream ends or a close-delimited end, `receive()` returns `Closed`. The parser's `last_event_id()`/`retry_ms()` remain available for reconnecting with `Last-Event-ID`. Duplicated or invalid `Transfer-Encoding`/`Content-Length`, chunk-framing errors and trailer errors put the client into a sticky error state.

## 10. LED Garland and SPI Display (Optional Extras)

Both extras live outside the core and are built with the same embedded flags (`-fno-exceptions`, `-fno-rtti`, `-fno-threadsafe-statics`), without dynamic memory, exceptions or lambdas. They are enabled independently by the `COGITOR_EXTRA_GARLAND` and `COGITOR_EXTRA_DISPLAY` options or by the Kconfig symbols of the same names.

### 10.1 LED Garland Extra

```mermaid
flowchart LR
    Session["iot::Session"] -->|RPC: led_attach · led_detach · led_list · set_led · garland.get · garland.set| LSS["garland::LedStripService"]
    LSS --> HAL["hal::LedStrip<br/>ESP32 RMT WS2812 · host FakeLedStrip"]
    GS["garland::GarlandService<br/>Loop timer · windows · auto · JSON"] --> LSS
    Storage["hal::Storage<br/>key garland_cfg"] <-->|load/save| GS
    Eff["effects<br/>paint_frame · normalize_effect"] --> GS
    GS -->|garland.get / garland.set| Session
```

`hal::LedStrip` is the platform contract for addressable strips: `attach(gpio, count)`, `detach`, `detach_all` and `show(gpio, pixels)`; a frame is transmitted in the wired protocol order (GRB for WS2812). On ESP32 the implementation uses RMT TX (40 MHz resolution, WS2812 timings `0` = 12/36 and `1` = 36/12 ticks, starting with the MSB, `eot_level=0`, waiting for completion and a scheduler tick), on host a deterministic `FakeLedStrip` with error injection. `garland::LedStripService` keeps up to `COGITOR_LED_MAX_STRIPS` strips (4 by default) keyed by `gpio` and up to `COGITOR_LED_MAX_PIXELS` pixels per strip (256); on `attach` an existing strip on the same `gpio` is replaced, `brightness=0` selects `COGITOR_LED_DEFAULT_BRIGHTNESS`, brightness is applied when building the frame without changing the stored colors. The ESP32 port refuses the GPIOs wired to the SPI flash/PSRAM bus: `esp32::gpio_is_flash_bound()` matches the number against a per-chip table (`FlashGpios` — ESP32 6..11 and 28..31, ESP32-S3 26..32, 26..37 with PSRAM enabled, ESP32-C3 11..17), and the build selects the table through `kTargetFlashGpios`; RMT accepts such a pin without complaining and cuts off the flash reads the firmware is executing from, so `attach` returns `Status::InvalidArg` and logs a warning.

Effects are moved into `garland/effects.hpp`: `normalize_effect` (an empty or unknown name → `off`), `effect_needs_tick` (animated versus static) and `paint_frame(strips, count, effect, frame, out, cap)`. 19 effects are supported: static `off`, `white`, `warm`, `red`, `green`, `blue`; animated `blink`, `strobe`, `breathe`, `chase`, `comet`, `scanner`, `fill`, `theater`, `sparkle`, `fire`, `rainbow`, `police`, `christmas`. Auto mode picks from 13 animated effects; the number of frame commands is limited by `COGITOR_GARLAND_MAX_CMD` (64), strips without pixels are skipped, several strips are handled within a single frame.

The `garland::Config` configuration is stored in `hal::Storage` under the `garland_cfg` key (JSON, buffer `COGITOR_GARLAND_CONFIG_MAX`, 1024 bytes by default). Fields and default values:

| JSON field | Default | Meaning |
| --- | --- | --- |
| `strips` | `[{"gpio":16,"length":8},{"gpio":17,"length":8}]` (when the capacity is ≥ 2, otherwise a single strip) | List of `gpio`/`length` strips; on update the list is replaced wholesale, the length is limited to 1..256, the number of strips — by the capacity |
| `mode` | `"effect"` | `"auto"` enables cyclic effect rotation, other values are treated as `"effect"` |
| `effect` | `"off"` | Current effect in `"effect"` mode |
| `interval_ms` | `200` | Frame/tick period, limited to 80..5000 ms |
| `auto_ms` | `8000` | Full auto-mode cycle; values below 1000 are replaced with 8000 |
| `brightness` | `32` | Brightness 1..255 (0 is replaced with 32, >255 — with 255) |
| `tz` | empty | Time zone string (up to 39 characters), stored for the upper layer |
| `quiet` | `enabled=false`, `23:00`–`07:00`, `effect="off"` | Silence window: `{enabled, from, to, effect}` |
| `active` | `enabled=false`, `23:00`–`07:00`, `effect=""` | Activity window: outside it the garland is off |

`parse_config` applies a partial update to the existing configuration: empty, malformed or non-object JSON returns an error without changing `cfg_`; missing fields are preserved; for duplicate keys the first one wins; an invalid `HH:MM` time disables the window; a missing `effect` in a window does not overwrite an already set non-empty effect. A window is treated as a half-open interval `[from, to)`: when `from > to` it crosses midnight, when `from == to` it is considered always active. Rendering priority: if the `active` window is enabled and the current time is outside it — effect `off` (the `quiet` window and auto mode are not applied); otherwise an enabled `quiet` window inside its interval yields its effect (empty — `off`); otherwise `mode="auto"` cycles the auto list with a step of `auto_ms / max(interval_ms, 200)`; in all other cases `effect` is used. For a static effect with no enabled windows and not in auto mode the timer is rescheduled for 15 s, for animated ones — for `interval_ms`; the timer lives on `Loop` and is cancelled in `stop()`, which also turns the strips off.

RPC methods (`LedStripService` and `GarlandService` register their handlers on the first successful `start()`):

| Method | Parameters | Response and codes |
| --- | --- | --- |
| `led_attach` | `gpio`, `count` (1..256), optionally `brightness` | `{"gpio","count","brightness"}`; `400` — missing parameters/invalid values/flash-bus pin, `500` — HAL error/no slot |
| `led_detach` | `gpio` | `{"gpio"}`; `404` — strip not attached |
| `led_list` | none | `{"strips":[{"gpio","count","brightness"}, ...]}` (up to 8 entries) |
| `set_led` | `gpio`, `offset`, `length`, optionally `on` (`true` by default), `r`/`g`/`b` (255 by default) | Empty success response; `404` — strip not attached, `400` — out of bounds or `length < 1`; `on=false` sets the black color |
| `garland.get` | none | The current JSON configuration; `500` — buffer overflow |
| `garland.set` | Partial JSON configuration object | The updated JSON configuration; `400` — invalid parameters, `500` — save/buffer error |

Before the services are started for the first time the RPC handlers are not registered yet, so `Session` answers `404` unknown method; after `stop()` the handlers remain and return `503`. The default session limits are `COGITOR_IOT_RPC_PARAMS_MAX=4096` bytes for parameters and `COGITOR_IOT_RESP_BUF=4096` bytes for the response, so the full configuration JSON fits into `garland.set`; partial updates remain supported. `GarlandService` also provides the direct methods `config_json()`, `set_config()` and `paint()` for applications and tests.

### 10.2 SPI Display Extra

```mermaid
flowchart LR
    App["Application / service"] --> Lcd["display::Lcd<br/>begin · fill · draw_bitmap · draw_text · controls"]
    Lcd --> Spi["hal::Spi"]
    Lcd --> Gpio["hal::Gpio<br/>DC (required) · CS · RST · BLK (optional)"]
    Lcd --> Types["display/types.hpp<br/>rgb565 · swap565 · bayer4x4 · rgb565_dithered"]
    Lcd --> Font["display/font8x8<br/>ASCII 32..127, 8×8"]
    Board["display::esp32::Esp32Lcd"] --> Lcd
    Board --> EspHal["hal::esp32::Spi · GpioPin"]
    Cfg["Kconfig / menuconfig<br/>controller · pins · size · offset · SPI · invert/BGR · chunk"] -.-> Board
```

`display::Lcd` drives a GC9A01 or ST7789 panel (chosen in `display::Config::controller`) on top of `hal::Spi` and `hal::Gpio`. `begin()` validates the configuration, brings up SPI with `spi_hz`/`spi_mode`, performs a hardware reset (`RST`, 10+10 ms) or a software `SWRESET` (20 ms), `SLPOUT` (100 ms), `MADCTL` with the `swap_xy`/`mirror_x`/`mirror_y`/`bgr` flags, `COLMOD=0x55`, the GC9A01 initialization table (42 commands) or the ST7789 `RAMCTRL` (`0xB0 {0x00, 0xF0}`), enables/disables inversion, clears the screen to black, turns the display on (`DISPON`) and enables the backlight. If any step fails, `begin()` rolls the state back: `begun_=false`, `CS` driven to the high level, `BLK` off, and a repeated call starts initialization over from the beginning. Delays go through `Lcd::Options::delay` (for deterministic tests) or `hal::delay_ms`.

The window is set with the `CASET`/`RASET` commands taking `x_offset`/`y_offset` into account and using inclusive end addresses; `RAMWR` (0x2C) opens the pixel stream. `fill`, `fill_rect`, `draw_pixel`, `draw_bitmap` and `draw_text` work; all operations are clipped to the panel bounds, for `draw_bitmap` a negative origin (source shift) is additionally handled, and when `pixels` is too small `InvalidArg` is returned. `draw_text` draws 8×8 characters with the ASCII 32..127 font in `color` on a black background, breaks lines on `\n`, replaces unknown/non-printable characters with a space. Pixels go to the wire in big-endian order through the fixed buffer `chunk_[COGITOR_DISPLAY_CHUNK_PIXELS * 2]` (64 pixels by default): large rectangles and bitmap rows are cut into packets no bigger than the capacity, each bitmap row is transmitted row by row. `display/types.hpp` provides `rgb565`, `swap565`, `bayer4x4` and `rgb565_dithered` for preparing frames without floating point.

`display::esp32::Esp32Lcd` is a board wrapper: it owns the `hal::esp32::Spi` bus and the control `GpioPin`s (pins set to `-1` are not created), assembles an `Lcd` from `default_pins()`/`default_config()` or user-supplied `Pins`/`Config`/`Lcd::Options` and proxies `begin()`/`lcd()`. The default values come from Kconfig/menuconfig (`COGITOR_DISPLAY_*`):

| Controller | Default pins (SCK/MOSI/DC/CS/RST/BLK) | SPI | INV | BGR | Default size |
| --- | --- | --- | --- | --- | --- |
| GC9A01 (`COGITOR_DISPLAY_CONTROLLER_GC9A01`) | 12/11/8/10/9/-1 | host 2, 20 MHz, mode 0 | on | on | 240×240 |
| ST7789 (`COGITOR_DISPLAY_CONTROLLER_ST7789`) | 14/15/10/13/16/21 | host 2, 40 MHz, mode 3 | on | off | 240×240 |

Host tests use fake `Gpio`/`Spi` with recording of commands, data, `DC`/`CS`/`RST`/`BLK` levels and error injection; they check the exact initialization sequences, MADCTL, clipping, the font, chunking and the rollback on failures.

### 10.3 Kconfig and Native Build Configuration

```mermaid
flowchart LR
    KC["components/cogitor-core/Kconfig.projbuild<br/>Cogitor IoT SDK menu"] --> IDF["idf.py menuconfig<br/>sdkconfig.h / CONFIG_*"]
    IDF --> ESP["ESP-IDF project<br/>components/cogitor-*"]
    CMake["CMakeLists.txt<br/>COGITOR_* options"] --> Cache["CMake cache"]
    Cache --> UI["ccmake · cmake-gui"]
    Presets["CMakePresets.json<br/>host · host-garland · stm32-*"] --> Cache
    Cache --> Gen["cogitor/core/config_generated.hpp"]
    Gen --> Host["host / Linux / STM32 build"]
```

For ESP-IDF, `components/cogitor-core/Kconfig.projbuild` with the `Cogitor IoT SDK` menu (`Extras and filesystems`, `Memory and buffers`, `LED strip and garland`, `SPI LCD display`) is the single description of the symbols. `idf.py menuconfig` writes the values into `sdkconfig`, and `config.hpp` turns `CONFIG_COGITOR_*` into `COGITOR_*` macros; the same mechanism is used by the `examples/cogitor-iot-garland` example, whose own `main/Kconfig.projbuild` adds the Wi-Fi, broker and device credential parameters.

For host/Linux/STM32 the same set of parameters is defined by ordinary CMake options from the root `CMakeLists.txt`; they can be changed interactively through `ccmake -S . -B build/host` or `cmake-gui -S . -B build/host`, or ready-made configurations can be selected with presets (in `CMakePresets.json` they are configured for Windows/MinGW Makefiles):

```bash
cmake --list-presets
cmake --preset host                 # host tests
cmake --build --preset host
ctest --preset host

cmake --preset host-garland         # COGITOR_EXTRA_GARLAND=ON, COGITOR_EXTRA_DISPLAY=ON
cmake --preset stm32-h743           # COGITOR_PORT_STM32=ON, MCU=H743, toolchain arm-none-eabi.cmake

# Linux/WSL: the ports/linux port is attached automatically when CMAKE_SYSTEM_NAME=Linux
cmake -S . -B build/host -G Ninja && cmake --build build/host && ctest --test-dir build/host
```

The `stm32-h743`/`stm32-f407` presets expect the `COGITOR_STM32_CMSIS_INCLUDE_DIRS` environment variable holding the CMSIS directories; `COGITOR_STM32_FREERTOS`, `COGITOR_STM32_LWIP_SOCKETS` and `COGITOR_MBEDTLS_*` are added when needed. The `COGITOR_*` values land in `generated/cogitor/core/config_generated.hpp` after configuration. External paths (`COGITOR_SPIFFS_DIR`, `COGITOR_LITTLEFS_DIR`, `COGITOR_MBEDTLS_*`) are deliberately not exposed in Kconfig and remain CMake variables.

## 11. Motor Subsystem

`motor::Motor` defines the common contract (state, mode, faults, position, velocity, duty cycle, capabilities). `app::MotorService` registers motors by string id (no more than `COGITOR_MOTOR_MAX_MOTORS`), polls them on a `Loop` timer and publishes a state snapshot into telemetry.

```mermaid
flowchart TB
    Session["iot::Session"] <-->|RPC motor.set, motor.stop, motor.status and motors telemetry| MS["app::MotorService"]
    Loop["Loop<br/>10 ms poll timer"] --> MS
    MS --> MI["motor::Motor<br/>abstract interface"]
    MI --> DC["DcMotor<br/>PWM + GPIO, optional encoder<br/>velocity/position PID, VelocityRamp"]
    MI --> ST["StepperMotor<br/>STEP PWM + DIR GPIO<br/>VelocityRamp, pulse counting"]
    MI --> SV["ServoMotor<br/>PWM in microseconds"]
    DC --> HAL["hal::Pwm · hal::Gpio · hal::Encoder"]
    ST --> HAL
    SV --> HAL
```

| RPC method | Parameters | Purpose |
| --- | --- | --- |
| `motor.set` | `id`, `velocity` or `position` | Turn the motor on and set the velocity/position (driver capabilities are checked) |
| `motor.stop` | `id`, optionally `mode`: `coast`, `brake`, `hold` | Stop the motor |
| `motor.status` | `id` | Return a motor state snapshot |
| `motor.home` | `id` | Start the homing procedure if the driver supports it |
| `motor.clear_faults` | `id` | Clear the faults |

Key features:

- Periodic telemetry publishes a `{"motors":[...]}` object with the state of each motor; the interval is set by `MotorServiceOptions::telemetry_interval_ms` (1000 ms by default, `0` disables it).
- If `command_timeout_ms` is set (`0` by default — disabled), an active command works as a lease: when there is no update for longer than the timeout, `MotorService` stops the motor in `coast` mode and raises the `CommandTimeout` fault.
- Any `motor.set` refreshes the lease time; `motor.stop` and stopping the service clear the active command and stop the motors.
- RPC error codes: `400` — invalid parameters, `404` — motor not found, `409` — a fault is active, `501` — unsupported capability, `503` — service not started.
- `DcMotor` supports closed velocity/position loops through PID and `VelocityRamp`; `StepperMotor` limits velocity/acceleration and tracks position by the emitted pulses; `ServoMotor` controls the pulse width.

## 12. File Systems and Block Devices

Storage is split into two contracts: `hal::BlockDevice` describes a byte-addressable block device (a flash partition or an SD card), while `fs::FileSystem` describes a transport-independent file system on top of such a device. Application code works only with `fs::FileSystem` and does not depend on the concrete backend.

```mermaid
flowchart TB
    App["Application / services"] --> FSApi["fs::FileSystem<br/>mount · open/read/write · stat/list_dir · rename/remove"]
    FSApi --> LFS["LittleFsVolume<br/>directories · static buffers · FS_HAVE_LITTLEFS"]
    FSApi --> SPIFFS["SpiffsVolume<br/>flat namespace · virtual directories · FS_HAVE_SPIFFS"]
    LFS --> BD["hal::BlockDevice<br/>info · read · program · erase · sync"]
    SPIFFS --> BD
    SDIO["hal::Sdio<br/>CMD/R1/R3/R6/R7 + data"] --> SD["fs::SdCardBlockDevice<br/>SDHC and SDSC · 512 B sector"]
    SD --> BD
    BD --> MEM["MemoryBlockDevice<br/>host tests"]
    BD --> FLASH["FlashBlockDevice<br/>ESP32 data partition"]
    BD --> CARD["SD / SDHC / SDSC"]
```

| Component | Purpose | Key features |
| --- | --- | --- |
| `hal::BlockDevice` | Medium contract | `BlockDeviceInfo{capacity, read_size, program_size, erase_size}`; `read()`/`program()` accept an arbitrary range, `erase()` is aligned to `erase_size` and fills the block with `0xFF` bytes, `sync()` flushes caches |
| `fs::FileSystem` | Volume contract | Paths are absolute (`/a/b`), segments are non-empty and not `.`/`..`, the path length is below `COGITOR_FS_PATH_MAX`; errors are returned through `Status`/`Result`, calls on an unmounted volume yield `Closed` |
| `LittleFsVolume` | LittleFS 2.x | Full directories, `mkdir`, `rename`, `list_dir`, `info`; all buffers (`read_cache`, `prog_cache`, `lookahead`, the per-file cache) are static, LittleFS is built with `LFS_NO_MALLOC` |
| `SpiffsVolume` | SPIFFS | Flat namespace; directories are virtual and derived from path prefixes (`mkdir` returns `Unsupported`), nested paths are created directly on write |
| `fs::SdCardBlockDevice` | SD protocol on top of `hal::Sdio` | Initialization at 400 kHz in 1-bit mode, CMD8/ACMD41 identification, reading the CSD (SDHC v2 and SDSC v1), CMD7, ACMD6 for 4-bit mode, CMD16 for SDSC; single-block transfers with CMD17/CMD24 |
| `hal::host::MemoryBlockDevice` | Deterministic medium for tests | Memory with geometry, call counters and `read/program/erase/sync` error injection |
| `hal::esp32::FlashBlockDevice` | ESP32 SPI flash | Wrapper over an `esp_partition` (type `data`, default label `storage`), `read_size=program_size=1`, erasing in partition blocks |

Key contracts and behavior:

- **Mounting and formatting.** `mount(false)` mounts only an existing file system. `mount(true)` formats the medium only if the first erase block consists entirely of `0xFF`; foreign data (a non-empty block) is never erased automatically and a mount error is returned. An explicit `format()` recreates the file system and closes the previous descriptors.
- **Descriptors and static memory.** `FileId` is a slot index (`uint8_t`, `kInvalidFile = 0xFF`), the number of slots is set by `COGITOR_FS_MAX_OPEN_FILES`. Opening beyond the limit returns `NoMem`; after `unmount()`/`format()` the old descriptors are invalid.
- **File operations.** `OpenOptions{access, create, truncate}`, modes `Read`, `Write`, `Append`; `read`/`write` take `std::span`, `seek` takes `SeekOrigin::Start/Current/End`, `flush` writes data out to the medium, `stat` distinguishes a file from a directory. `list_dir` yields the direct children as names without a path and stops when the visitor returns `false`.
- **Capacity and errors.** `info()` returns `total_bytes`/`used_bytes`. For LittleFS these are the volume size and the occupied blocks (including metadata); for SPIFFS — the capacity available for data and the occupied data pages according to `SPIFFS_info`. Volume overflow yields `Status::Full`, a missing file — `NotFound`, a name conflict — `AlreadyExists`, a non-empty directory on removal — `NotEmpty`.
- **Geometry and validation.** `LittleFsVolume` checks the cache sizes (up to 512 B, multiples of `read_size`/`program_size`, `erase_size % cache_size == 0`), `lookahead` (up to 64 B), `block_cycles`, an erase size from 128 B and at least two blocks. `SpiffsVolume` requires `page_size` to be a power of two in the range 256..512 B, `erase_size % page_size == 0`, at least 4 pages per block, from 3 to 65535 blocks and no more than 65535 pages; the work-area, descriptor and cache sizes are computed statically.
- **SPIFFS configuration.** In `components/cogitor-fs/src/spiffs_config/spiffs_config.h` `SPIFFS_HAL_CALLBACK_EXTRA`, `SPIFFS_CACHE`, `SPIFFS_PAGE_CHECK`, `SPIFFS_USE_MAGIC`/`SPIFFS_USE_MAGIC_LENGTH` are enabled, object names up to 128 bytes; locking is not required because the volume is used in the `core::Loop` thread. The HAL callbacks return `SPIFFS_OK` (0) on success and a negative code on error.
- **SD driver.** Addressing accounts for the card type: SDHC/SDXC use the sector number (LBA), SDSC uses the byte address `sector * 512`. Arbitrary byte ranges are served through a 512-byte buffer on the stack with read-modify-write; whole sectors are written and read without extra reads. `erase()` is aligned to 4 KiB and writes `0xFF` into the sectors; capacity is rounded down to 4 KiB. The completion of write operations is checked by polling CMD13 (the `READY_FOR_DATA` bit and the transfer state) with the `timeout_ms` timeout; busy time during initialization is bounded by `init_timeout_ms`. Invalid parameters (`init_clock_hz`, `max_clock_hz`, a `bus_width` other than 1/4, zero timeouts) are rejected before any bus access.

Example of attaching a file system to a medium:

```cpp
// ESP32: LittleFS on top of the SPI flash data partition
cogitor::hal::esp32::FlashBlockDevice flash("storage");
if (flash.init() == cogitor::Status::Ok) {
    cogitor::fs::LittleFsVolume fs(flash);
    (void)fs.mount(true); // formats only an empty (0xFF) partition
}

// SD card on any port with a hal::Sdio implementation
cogitor::fs::SdCardConfig sd_cfg{}; // 4 lines, 400 kHz init, up to 25 MHz transfer
cogitor::fs::SdCardBlockDevice card(sdio, sd_cfg);
if (card.init() == cogitor::Status::Ok) {
    cogitor::fs::LittleFsVolume fs(card); // or SpiffsVolume
    (void)fs.mount(true);
}
```

## 13. Platform Ports

```mermaid
flowchart LR
    HAL["hal::Stream / Datagram / Tls / Storage / BlockDevice / NetLink / Gpio / Uart / Spi / I2c / Pwm / Encoder / Sdio"]
    HOST["ports/host<br/>MemoryStorage · MemoryBlockDevice · FakeNetLink · FakeGpio/Uart/Spi/I2c<br/>TCP/UDP sockets · loop_hooks"]
    LINUX["ports/linux<br/>OS sockets · Storage · GPIO/UART/SPI/I2C/PWM/Encoder<br/>optional mbedTLS DTLS"]
    STM32["ports/stm32<br/>CMSIS · GPIO/UART/SPI/I2C/PWM/Encoder/SDIO<br/>SD card via SdCardBlockDevice · MemArena external RAM<br/>optional FreeRTOS / lwIP"]
    ESP["components/cogitor-esp32<br/>NVS · FlashBlockDevice · lwIP · esp-tls · WifiSta · GPIO/UART/SPI/I2C/PWM/Encoder/SDIO<br/>RMT WS2812 · Esp32Lcd · PSRAM via heap_caps"]
    HOST -.-> HAL
    LINUX -.-> HAL
    STM32 -.-> HAL
    ESP -.-> HAL
```

Bringing up the network interface is part of the HAL as well: `hal::NetLink` describes the link of the port (`start()` non-blocking, `stop()`, `link_up()`), and `hal::wait_link(link, timeout_ms, poll_ms)` polls the link until an IP address is obtained. On ESP32 the contract is implemented by `hal::esp32::WifiSta` (`esp_netif`, event loop, automatic reconnection after a drop), on host by the deterministic `FakeNetLink`; the application does not need to work with `esp_wifi` directly.

| Port | Integration | Features |
| --- | --- | --- |
| `host` | `COGITOR_PORT_HOST=ON` (default) | Deterministic GPIO/UART/SPI/I2C fakes, `FakeNetLink`, `MemoryStorage` and `MemoryBlockDevice` (with error injection), POSIX sockets for TCP/UDP, `loop_hooks`, `fake_psram_enable`/`disable`/`prefer`/`prefer_reset` (simulated PSRAM region and opt-in for tests); the basis of the host tests |
| `linux` | Automatically when `CMAKE_SYSTEM_NAME=Linux` | Real sockets and system drivers for Debian/Ubuntu/Raspberry Pi OS; DTLS through `components/cogitor-esp32/src/mbedtls_dtls.cpp` when `COGITOR_ENABLE_DTLS=ON`; the SD card and the file systems are available through the shared `cogitor_fs`; no PSRAM (`PreferPsram`/`Internal` allocations go to `std::malloc`, `Psram` returns `nullptr`) |
| `stm32` | `COGITOR_PORT_STM32=ON` | ARM GNU Toolchain, CMSIS, STM32H743 (Cortex-M7, `fpv5-d16`) and STM32F407 (Cortex-M4, `fpv4-sp-d16`); optionally FreeRTOS (`COGITOR_STM32_FREERTOS`), lwIP sockets (`COGITOR_STM32_LWIP_SOCKETS`), mbedTLS DTLS-PSK (`COGITOR_STM32_DTLS`) and the TLS 1.2 client stream `hal::mbedtls::TlsStream` (`COGITOR_STM32_TLS`); UART/SPI/PWM/Encoder/SDIO and others; the SD card is attached as `SdCardBlockDevice` on top of `hal::Sdio`; external RAM (SDRAM/Octal PSRAM) is registered by the application in `MemArena` via `hal::stm32::psram_register_region`, options `COGITOR_PREFER_PSRAM` and `COGITOR_STM32_PSRAM_BSS` |
| `esp32` | ESP-IDF components `components/cogitor-*` (the port is `cogitor-esp32`) | `NvsStorage` with keys mapped to 15-character NVS keys, `FlashBlockDevice` on top of `esp_partition`, `EspOtaTarget` on top of `esp_ota_*`, lwIP TCP/UDP, `esp-tls` (CA or PSK; mbedtls always checks the server name — `sni`, or else the connect host, so the certificate must carry that name in its SAN), Wi-Fi STA (`WifiSta` on top of `esp_netif`/`esp_wifi`, automatic reconnection, waiting for the IP through `hal::wait_link`), GPIO/UART/SPI/I2C/PWM/Encoder/SDIO; PSRAM placement through `heap_caps_*` and `EXT_RAM_BSS_ATTR`; `idf.py menuconfig` selects `CONFIG_COGITOR_EXTRA_EXTENSIONS` (`ON`), `CONFIG_COGITOR_EXTRA_HTTP` (`ON`), `CONFIG_COGITOR_EXTRA_WS` (`ON`), `CONFIG_COGITOR_EXTRA_GARLAND` (`OFF`, RMT WS2812), `CONFIG_COGITOR_EXTRA_DISPLAY` (`OFF`, GC9A01/ST7789 through `Esp32Lcd`), `CONFIG_COGITOR_FS_SPIFFS` (`ON` by default), `CONFIG_COGITOR_FS_LITTLEFS` (`OFF`), `CONFIG_COGITOR_PREFER_PSRAM` (`OFF`, depends on `SPIRAM`) and `CONFIG_COGITOR_PSRAM_BSS` (`OFF`, depends on `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`) |

The requirements for the STM32 port and the netbridge are set through CMake variables and a toolchain file; paths to external SDKs are not hard-coded in the sources and are passed from outside (for example, `COGITOR_NETBRIDGE_DIR`, `COGITOR_MBEDTLS_*`, the CMSIS/FreeRTOS/lwIP directories through the CMake cache). The port links `COGITOR_MBEDTLS_LIBRARIES` as `PUBLIC`, so a configuration macro (`MBEDTLS_CONFIG_FILE`) declared by the consumer's own mbedTLS target reaches the port sources (`ports/common/mbedtls_tls.cpp`) and everything that links the port — the SDK has no separate option for it.

## 14. netbridge Integration

Netbridge provides the device with a network interface on which the regular sockets and MQTT/CoAP operate. On ESP32 the integration is packaged as the `app::NetbridgeEsp32` service, on STM32 as the `cogitor_netbridge_stm32` library with the `app::NetbridgeStm32` service.

```mermaid
flowchart LR
    subgraph Device["Device (STM32 or ESP32)"]
        App["NetbridgeExampleApp<br/>Loop · IoT transport · Session · IotService"]
        NB["Netbridge service"]
        Net["lwIP / sockets"]
        App --> Net
        NB -.->|"virtual network interface"| Net
    end

    subgraph Link["Physical link"]
        STM["STM32: UART (USART3) or SPI (SPI2 slave)"]
        ESPW["ESP32: Wi-Fi / esp_netif"]
    end

    Bridge["Remote netbridge host<br/>routing · DHCP · network egress"]
    Broker["MQTT broker / Cogitor CoAP platform"]

    NB <--> STM
    NB <--> ESPW
    STM <--> Bridge
    ESPW <--> Bridge
    Bridge <--> Broker
    Net --> Broker
```

- **STM32.** `NetbridgeStm32` registers a socket-capable lwIP netif, runs in a separate FreeRTOS task and requires `NO_SYS=0` and lwIP sockets enabled. `COGITOR_PORT_STM32=ON`, `COGITOR_STM32_FREERTOS=ON`, `COGITOR_STM32_LWIP_SOCKETS=ON` and `COGITOR_NETBRIDGE_DIR` are required. The physical-link transport is selected by `NETLINK_TRANSPORT=uart|spi`; the MAC address is derived from the unique STM32 identifier. The service supports Wi-Fi credentials, DHCP and reporting of the association status; the link frame counters (`link_stats()`) are sampled by its own task, which owns `NetLink` — that is why a blocking query for the bridge's statistics has no place in the service.
- **ESP32.** `NetbridgeEsp32` starts `net::NetLinkTask`, brings up `esp_netif` and assigns it as the default interface so that `hal::net_up()`, `hal::net_ip()` and the socket adapters work over the bridged link. The service can configure and connect Wi-Fi.
- **Startup order.** In both examples the services start explicitly in the order `Netbridge*` → `IotService` → `MetricsService`: netbridge brings up the link, `IotService` connects through it. `IotService` receives `NetUp`/`NetDown` and does not start connecting while the network is unavailable.
- **Link on real hardware (H743 ↔ ESP32-C3).** Both transports were checked on a DevEBox STM32H743VIT6 with an ESP32-C3 bridge (the bridge image is dual-listen and prefers SPI). SPI (`-DNETLINK_TRANSPORT=spi`) comes up within tens of milliseconds (`SPI Hello → lock SPI`, `link ready (SPI2, 5000000 bit/s)` in the bridge log); over roughly four minutes of observation there is not a single retransmit and no CRC error, with about 2600 frames received and 2800 sent at `err=0`, and DHCP plus the CoAPS session running through the bridge. The only anomaly in that window was one `peer silent for 3000 ms` → `wl0 link down` episode, which cleared itself with an immediate `peer ready`. UART (`-DNETLINK_TRANSPORT=uart`) carries traffic too (same address, `linkCrcErrors=0`) but parks at 115200 bit/s and keeps retransmitting two data frames with backoff up to about 10 s — whole frames or ACKs are lost rather than corrupted, since the CRC counter stays at zero. The SDK integration compiles the very same `hosts/stm32/net/net_link_{uart,spi}.cpp`, so this channel limit carries over as is: pick SPI on H743. Note that the H7 host is the SPI slave (`SPI2 slave`), so `NETLINK_SPI_CLOCK_HZ` only feeds its own timing estimates while the bridge generates the clock — the 4 MHz (host cache) versus 5 MHz (bridge) mismatch works but contradicts the "must match" requirement in `hosts/stm32/CMakeLists.txt`. Episodes of `peer silent for 3000 ms` → `bridge association lost` on a roughly 10 s period while `linkCrcErrors` and `linkOversize` stay at zero are the bridge's radio (RSSI −68 dBm), not the SPI: in those windows the node loses its route and an MQTTS attempt returns `IoError`.
- **Example application.** `examples/netbridge/netbridge_example_app.hpp` assembles `Session`, `IotService` and `MetricsService` on top of an injected `iot::Transport` and registers the `ping` RPC. It also owns an `extensions::ExtensionService`, so both netbridge examples answer the platform's Extensions tab with the cards their `main` registers (`netlink` is status only — the Wi-Fi credentials must not become a platform-editable field — while the `iot` card comes from `IotService` itself, log gate, floor and momentary `sync` included), and `IotServiceOptions::reboot` is `hal::reboot`, which gives the node a real `reboot` method. The service is started through `start_extensions()` before `IotService::start()`: IotService chains whichever online/desired callbacks are installed at the moment it starts, so reversing the order would drop the attribute report. The transport itself (`mqtt::Client` + `MqttTransport` over `hal::Stream`, or `CoapTransport` over `hal::Datagram`/`hal::DtlsDatagram`) is created by `main`. In the ESP32 example `CONFIG_COGITOR_EXAMPLE_TRANSPORT_MQTT`/`_COAP` selects the transport (`idf.py menuconfig` → Cogitor netbridge example), with `CONFIG_COGITOR_EXAMPLE_COAP_PLAIN_UDP` for plain CoAP with `?token=` instead of DTLS-PSK and `CONFIG_COGITOR_EXAMPLE_HOST`/`_PORT` (1883, 5684 or 5683); the STM32 example offers no transport choice — MQTTS only, see the next bullet. In the ESP32 example the `app::NetbridgeMetrics` source is added to `MetricsService`, so the frame contains the netlink state, Wi-Fi and the bridge counters.
- **STM32 example (MQTTS + built-in HTTP server).** `examples/netbridge/stm32` is a standalone CMake project: the dependencies are given by the cache variables `COGITOR_FREERTOS_DIR`, `COGITOR_LWIP_DIR`, `COGITOR_MBEDTLS_DIR`, `COGITOR_STM32_CMSIS_INCLUDE_DIRS`, `COGITOR_NETBRIDGE_DIR` and are not downloaded automatically. The node stack is `hal::stm32::TcpStream → hal::mbedtls::TlsStream → proto::mqtt::Client → iot::MqttTransport`, then `netbridge_example_app.hpp`. TLS is mandatory: port 1883 is rejected by a `static_assert` in `main.cpp`, the platform root is pinned through `COGITOR_EXAMPLE_CA_FILE` (which writes `platform_ca_pem.h` into the build directory), and with no CA the node does not connect at all — it logs `no platform CA`. The SDK flags for this build are `COGITOR_PORT_STM32`, `COGITOR_STM32_FREERTOS`, `COGITOR_STM32_LWIP_SOCKETS`, `COGITOR_STM32_TLS`, `COGITOR_NETBRIDGE_STM32`, `COGITOR_EXTRA_HTTP`; the node configuration arrives as `COGITOR_EXAMPLE_*` macros, so one built image corresponds to one platform installation. Accepting connections lives in the example (`net/tcp_listener.{hpp,cpp}`): `hal::Stream` is a client-only abstraction and `hal::stm32::TcpStream` cannot adopt an already accepted connection. The status page (`web/status_page.{hpp,cpp}`, `web/web_routes.{hpp,cpp}`) depends only on the snapshot struct and `hal::Stream`, so its whole interface is covered by the host test `tests/test_stm32_web.cpp` without a board. The surface the platform sees is host-covered too: `iot/telemetry.{hpp,cpp}` registers a `TelemetrySource` with `MetricsService` (the part's RAM from the linker map, the `pvPortMalloc` heap, DTCM, flash, netlink, Wi-Fi — the key names are shared with the ESP32 demo and stm32-appcore, so one dashboard reads both nodes; `totalHeap` is deliberately absent: a pool size is a build choice, not a property of the silicon), `iot/identity.{hpp,cpp}` publishes the node attributes on every transition into online (`mcu`, `netlink`, `coreHz`, `httpPort`, `tls`; `apps`/`features`/`transport` are not faked — `ExtensionService` owns those), and the frame plus the attribute document are tested by `tests/test_stm32_telemetry.cpp` and `tests/test_stm32_identity.cpp`. The linker script caps `FLASH` at 1920 KiB, so the image cannot be placed over the `0x081E0000` sector (DeviceSecrets/FlashConfig); a full-chip erase target deliberately does not exist.

## 15. Memory Budget

The defaults are set in the root `CMakeLists.txt` and end up in the generated `cogitor/core/config_generated.hpp`; `components/cogitor-core/include/cogitor/core/config.hpp` uses them, and in the absence of the header — safe default values.

| Macro | Default | Purpose |
| --- | --- | --- |
| `COGITOR_LOOP_MAX_TIMERS` | 8 | Active `Loop` timers |
| `COGITOR_LOOP_MAX_POSTS` | 16 | Capacity of the `Loop::post` queue |
| `COGITOR_LOOP_MAX_LISTENERS` | 8 | Subscribers of system events |
| `COGITOR_JSON_MAX_DEPTH` | 8 | JSON nesting depth |
| `COGITOR_MQTT_RX_BUF` | 1024 | MQTT receive buffer, bytes |
| `COGITOR_MQTT_TX_BUF` | 1536 | MQTT control-packet buffer, bytes |
| `COGITOR_MQTT_TOPIC_MAX` | 128 | Maximum MQTT topic length, bytes |
| `COGITOR_MQTT_MAX_SUBS` | 8 | Maximum MQTT subscriptions |
| `COGITOR_IOT_MAX_RPC` | 16 | Registered RPC methods |
| `COGITOR_IOT_RPC_METHOD_MAX` | 32 | RPC method name length |
| `COGITOR_IOT_RPC_PARAMS_MAX` | 256 | Size of RPC JSON parameters |
| `COGITOR_IOT_RESP_BUF` | 512 | RPC response buffer |
| `COGITOR_IOT_JSON_BUF` | 1024 | Session uplink JSON buffer |
| `COGITOR_IOT_ID_MAX` | 64 | Request/response identifier length |
| `COGITOR_COAP_PACKET_MAX` | 640 | CoAP datagram buffer |
| `COGITOR_COAP_PAYLOAD_MAX` | 512 | Payload of an outgoing CoAP request |
| `COGITOR_COAP_MAX_PENDING` | 24 | Concurrent CoAP requests |
| `COGITOR_COAP_MAX_OBSERVES` | 8 | Active Observe subscriptions |
| `COGITOR_COAP_PATH_MAX` | 64 | Uri-Path length |
| `COGITOR_COAP_QUERY_MAX` | 256 | Uri-Query length |
| `COGITOR_COAP_BLOCKWISE_MAX` | 1024 | Block2 response assembly |
| `COGITOR_MOTOR_MAX_MOTORS` | 4 | Motors in `MotorService` |
| `COGITOR_MOTOR_ID_MAX` | 16 | Motor id length with terminator |
| `COGITOR_FS_PATH_MAX` | 128 | Maximum file-system path length with terminator |
| `COGITOR_FS_MAX_OPEN_FILES` | 4 | Maximum simultaneously open files per volume |
| `COGITOR_HTTP_HOST_MAX` | 128 | Maximum host length in `http::Client`, bytes |
| `COGITOR_HTTP_METHOD_MAX` | 16 | Maximum non-standard HTTP method length, bytes |
| `COGITOR_HTTP_MAX_TARGET` | 256 | Maximum request target and route path length, bytes |
| `COGITOR_HTTP_MAX_REASON` | 64 | Maximum status reason phrase length, bytes |
| `COGITOR_HTTP_MAX_LINE` | 512 | Maximum start line and header line length, bytes |
| `COGITOR_HTTP_MAX_HEADERS` | 16 | Maximum headers in one message |
| `COGITOR_HTTP_MAX_HEADER_BYTES` | 1024 | Total header block size, bytes |
| `COGITOR_HTTP_MAX_CHUNK_LINE` | 64 | Maximum chunk size line length, bytes |
| `COGITOR_HTTP_RX_BUF` | 256 | Receive buffer of `http::Connection`, bytes |
| `COGITOR_HTTP_MAX_ROUTES` | 8 | Maximum `http::Server` routes |
| `COGITOR_OTA_VERSION_MAX` | 32 | Maximum version length in the OTA manifest, bytes |
| `COGITOR_OTA_MODULE_MAX` | 16 | Maximum OTA module name length, bytes |
| `COGITOR_OTA_URL_MAX` | 512 | Maximum firmware URL length in the manifest, bytes |
| `COGITOR_OTA_SHA256_MAX` | 64 | SHA-256 length in hex; equality with 64 is checked statically |
| `COGITOR_WS_MAX_MESSAGE` | 1024 | Maximum size of an assembled WebSocket message, bytes |
| `COGITOR_WS_CLOSE_REASON_MAX` | 123 | Maximum reason length in a close frame; `<= 123` is checked statically |
| `COGITOR_SSE_LINE_MAX` | 768 | Maximum SSE input line length, bytes |
| `COGITOR_SSE_EVENT_MAX` | 64 | Maximum SSE event name length, bytes |
| `COGITOR_SSE_DATA_MAX` | 512 | Maximum SSE event data size including line breaks, bytes |
| `COGITOR_SSE_ID_MAX` | 128 | Maximum last-event-id SSE length, bytes |
| `COGITOR_LED_MAX_STRIPS` | 4 | Maximum simultaneously connected LED strips and `strips` entries in the configuration |
| `COGITOR_LED_MAX_PIXELS` | 256 | Maximum pixels per strip in `LedStripService` |
| `COGITOR_LED_DEFAULT_BRIGHTNESS` | 32 | Default brightness if `attach`/`led_attach` did not set one |
| `COGITOR_GARLAND_CONFIG_MAX` | 1024 | Size of the garland configuration JSON buffer, bytes |
| `COGITOR_GARLAND_MAX_CMD` | 64 | Maximum `paint_frame` commands per frame |
| `COGITOR_DISPLAY_CHUNK_PIXELS` | 64 | Pixels in the batch-transfer buffer of `Lcd` (2 bytes per pixel); `Lcd` allocates a static array |

### 15.1 PSRAM and External RAM Placement

`components/cogitor-core/include/cogitor/hal/mem.hpp` defines a portable placement contract repeating the semantics of the embed-framework PSRAM helpers:

- **Queries.** `has_psram()`, `prefer_psram()`, `psram_total_bytes()`, `psram_free_bytes()`; `prefer_psram()` is true only when PSRAM is present and opt-in is enabled (`COGITOR_PREFER_PSRAM=ON` in CMake or `CONFIG_COGITOR_PREFER_PSRAM=y` in ESP-IDF; on host the opt-in is overridden by the fake).
- **Allocations.** `MemPlace::PreferPsram` — PSRAM when `prefer_psram()` is true, otherwise internal RAM; `MemPlace::Internal` — always internal RAM; `MemPlace::Psram` — PSRAM only (returns `nullptr` without fallback when the region is absent or exhausted). `malloc_place(bytes, place)`, `calloc_place(count, size, place)` (with overflow check and zeroing), `free_place(ptr)` (deallocation is chosen by region ownership, not by the current opt-in). `MemBuf` is a move-only RAII buffer, `construct_place<T>(place, args...)`/`destroy_place(ptr)` construct and destroy an object in place, and `cap_without_psram(bytes, no_psram_cap)` clamps the payload when external RAM is absent.
- **Static objects.** The `COGITOR_PSRAM_BSS` macro before a variable/static instance declaration moves the whole object into external RAM: on ESP32 to `EXT_RAM_BSS_ATTR` when `CONFIG_COGITOR_PSRAM_BSS` and `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` are set, on STM32 to the `.psram` section when `COGITOR_STM32_PSRAM_BSS=ON`, and expands to nothing on other platforms. The macro applies only to variables and static class instances, not to individual class members (GCC does not allow `section` on members).
- **ESP32.** `cogitor-esp32` implements the API through `heap_caps_*`: `MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT` for PSRAM and `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT` for internal RAM with a fallback from `PreferPsram`. `SPIRAM_USE_CAPS_ALLOC` keeps regular `malloc` in internal RAM, so only explicit opt-in calls and marked static objects are affected. `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` additionally moves the `.bss` of lwIP, net80211, peer/pp and Bluedroid into PSRAM automatically, is mutually exclusive with `SPIRAM_IGNORE_NOTFOUND` (the firmware will not boot without a correctly configured PSRAM), and the `.ext_ram.bss` section is zero-initialized at boot. While flash is being written (NVS, OTA) the PSRAM cache is disabled, so no DMA buffers, RMT/LCD transfer buffers or ISR-visible data may live in PSRAM; they are not marked.
- **STM32.** SDRAM and memory-mapped QSPI are usable only after the application initializes the controller, so the region is passed at runtime: `hal::stm32::psram_register_region(base, bytes)` registers one contiguous region in `MemArena` (`components/cogitor-core/include/cogitor/hal/mem_arena.hpp`), and `psram_unregister_region()` resets it. `MemArena` is a header-only first-fit allocator with inline block headers: alignment `alignof(std::max_align_t)`, splitting that accounts for the header size, coalescing of adjacent free blocks, `used_bytes()`/`free_bytes()`/`largest_free_bytes()`/`owns()`; it is not thread-safe and callers serialize access. Without a registered region, `PreferPsram`/`Internal` use `std::malloc` and `Psram` returns `nullptr`. For static objects the application itself adds a region and a `.psram` section (`*(.psram) *(.psram*)`) to the linker script and zeroes it at startup before the C++ constructors:

```ld
MEMORY {
  PSRAM (rwx) : ORIGIN = <external RAM base>, LENGTH = <size>
}
SECTIONS {
  .psram (NOLOAD) : { *(.psram) *(.psram*) } > PSRAM
}
```

- **Example and profiles.** In `examples/cogitor-iot-garland` the `sdkconfig.defaults.psram` profile enables SPIRAM and `CONFIG_COGITOR_PREFER_PSRAM` (heap placement and the new `HeapMetrics` keys); the example's static objects stay in internal RAM — `COGITOR_PSRAM_BSS` remains an SDK and STM32-port mechanism (`COGITOR_STM32_PSRAM_BSS`), while moving all statics into PSRAM is not a goal. The OTA download stream chooses its trust store with `CONFIG_COGITOR_GARLAND_OTA_CA_BUNDLE`: off (default) pins the project CA PEM, on switches that stream to `hal::TlsConfig::Trust::Bundle` (`esp_crt_bundle`), which is what a firmware URL under a public CA needs without any extra root in the project. Details and restrictions are in `examples/cogitor-iot-garland/README.md`.
- **Tests.** The host port substitutes PSRAM with a deterministic `MemArena` (`fake_psram_enable`/`fake_psram_disable`, `fake_psram_prefer`/`fake_psram_prefer_reset`), so all routing, exhaustion, fallback and opt-in behavior is verified without hardware.

## 16. Security

- **CoAP uses DTLS-PSK by default.** The `CoapTransport(hal::DtlsDatagram&, ...)` constructor requires `CoapSecurity::DtlsPsk`; plain UDP is possible only through a separate constructor taking `Datagram&` with an explicit `CoapSecurity::PlainUdp`.
- **Derived PSKs.** If `CoapTransportOptions::psk` is not set, the key is the 64 ASCII characters of the hex `SHA-256(access_token)`; the default identity is `<product>.<device>`.
- **Plain CoAP is a deliberate choice.** In this mode the token is sent in `Uri-Query` (`?token=...`); the mode is intended only for debugging or trusted networks and is not enabled automatically.
- **TLS for MQTT.** `proto::mqtt::Client` works over any `hal::Stream`; as the stream one can pass a `hal::TlsStream` with CA/SNI or PSK verification without changing the transport and the session.
- **Two trust stores.** `hal::TlsConfig::trust` selects the verification store: `Pinned` (the `ca_pem` the application supplies, the only option that works on every port) or `Bundle` (the platform trust store — on ESP32 the esp-idf `esp_crt_bundle`, so a public-CA endpoint needs no certificate in the project). `Bundle` requires an empty `ca_pem`, because esp-tls silently ignores `cacert_*` once `crt_bundle_attach` is set, and reports `Unsupported` when `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE` is off. A private root and the public roots can share one connection only inside the bundle itself: `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE` plus `CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE_PATH` appends the project's PEM file to the generated bundle. `MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_NONE` leaves the bundle empty and every `Bundle` handshake then fails.
- **TLS for HTTP.** `http::Client` and `http::Server` do not implement TLS themselves and work over a passed `hal::Stream`; HTTPS uses `hal::TlsStream` (CA/SNI or PSK). The server handles an already established connection, so socket acceptance, authentication and TLS termination remain with the application and the platform port.
- **OTA integrity and trust boundaries.** `ota::Updater` verifies the SHA-256 of the whole image before calling `finish()`, and `parse_manifest()`/`parse_url()` strictly validate the fields and reject non-URL schemes (including `mqtt`), userinfo, fragments and invalid characters. The downloader accepts only `200 OK`, does not follow redirects and does not pass the bodies of unsuccessful responses to the target. HTTPS uses `hal::TlsStream`; the downloader itself does not implement TLS. The SDK verifies integrity, but not the signature and not version rollback protection: the manifest source must be authenticated by the session, while `max_image_bytes`, the `BlockDeviceTarget` region and the `size` check limit the amount of written data. `BlockDeviceTarget` does not erase data on `abort()`; the decision to apply and to switch banks remains with the platform/bootloader. `EspOtaTarget` delegates all of it to ESP-IDF: `abort()` before `finish()` leaves the boot partition untouched (the target slot keeps garbage from the image), and signature and rollback protection are enforced by the bootloader (Secure Boot v2, anti-rollback) rather than by `Updater` — with `CONFIG_APP_ROLLBACK_ENABLE` off, the first boot of the new image already counts as success.
- **Strict HTTP framing.** Duplicate or conflicting `Content-Length`/`Transfer-Encoding`, unknown transfer coding, obs-fold and non-strict line breaks are rejected; the `Content-Length`, `Transfer-Encoding` and `Connection` headers belong to the client/server only. The `max_body_bytes`, header-size and route limits bound the memory spend on untrusted input. This reduces the attack surface of request smuggling class attacks, but does not replace authentication and TLS at the boundary.
- **WebSocket handshake and frames.** The client verifies `Sec-WebSocket-Accept` as `Base64(SHA1(key + GUID))`, the uniqueness of `Upgrade`/`Sec-WebSocket-Accept`, HTTP/1.1 and the absence of extensions; the server accepts only GET/HTTP/1.1 with a correct `Host`, `Connection: upgrade`, `Upgrade: websocket`, version `13` and a canonical key. Masking violations by role, RSV bits, canonical lengths, control frames and UTF-8 end with a protocol close (`1002`/`1007`/`1009`), and message assembly is limited by `COGITOR_WS_MAX_MESSAGE`. Extensions (including compression) are not supported; TLS for `wss://` is provided by passing a `hal::TlsStream`. The application is responsible for authenticating and authorizing the upgrade in the handler/route.
- **SSE input and output.** The parser and the client bound the line, event, data and id lengths with fixed capacities and enter a sticky error on overflow; `Writer` rejects CR/LF/NUL before writing, preventing field injection. `sse::Client` accepts only `200 OK` with the `text/event-stream` media type; HTTPS uses `hal::TlsStream`. Event content remains untrusted data and must be validated by the application.
- **LED garland and display.** The garland RPCs check the presence and ranges of `gpio`/`offset`/`length`/size, and `parse_config` bounds lengths, intervals and buffers with fixed capacities; unknown and malformed fields do not expand the state. Arbitrary effect strings, `tz` values and RPC calls remain untrusted input: the application is responsible for RPC authentication/authorization and for limiting the frame change rate so as not to occupy `Loop`. The display driver and the RMT strip implementation capture the passed SPI/GPIO lines; correct pin assignment remains the responsibility of the board integrator.
- **Secret storage.** `hal::Storage` (NVS on ESP32, file/memory storage on other ports) is used for configuration and credentials; keys are not printed to logs and must not end up in examples or the repository.
- **Flashing an already locked ESP32 board.** Secure Boot is not mandatory for the SDK: regular boards are built with `examples/netbridge/esp32/sdkconfig.defaults` and flashed with the standard `idf.py flash`. For an ESP32 board already moved to Secure Boot v2 + Flash Encryption and Secure Download Mode, the optional profile `examples/netbridge/esp32/sdkconfig.defaults.secure` and the compatible partition table `partitions_secure.csv` (16 MB flash, `ota_0` at `0x20000`, partition table at `0x10000`) are provided. The profile is written for a plain ESP32 and sets `CONFIG_ESP32_REV_MIN_3=y`: RSA Secure Boot v2 exists on that silicon only from revision v3.0 (ECO3), while on ESP32-S3 (`examples/cogitor-iot-garland/sdkconfig.defaults.secure`) the line is neither needed nor a valid symbol there. The profile enables `CONFIG_SECURE_BOOT` and `CONFIG_SECURE_FLASH_ENC_ENABLED`, but contains no keys and builds an unsigned app.
- **The `tools/cogitor_flash_secure.py` tool.** It resolves the OTA slot, `otadata` and `nvs` from the partition CSV (or accepts an explicit `--addr`), checks the app size, with `--key-digest` compares the key digest via `espsecure.py digest_rsa_public_key`, signs the image with RSA-PSS via `sign_data --version 2`, verifies the signature with `verify_signature` and writes the image to the slot via `esptool.py --no-stub --encrypt` (baud `115200` by default). `--erase-otadata` optionally erases `otadata` before the write so that the bootloader selects `ota_0`; `--erase-nvs` optionally erases the `nvs` partition (for example when moving away from firmware that used NVS encryption). The tool does not touch the bootloader or the partition table, has `--sign-only` and `--dry-run` modes and does not accept private keys from the repository.
- **Irreversibility of Secure Boot.** The Secure Boot, Flash Encryption and Secure Download Mode eFuse bits cannot be reset back to normal mode; without the corresponding key the board will not accept a new image, and losing both keys rules out UART update. In Secure Download Mode `idf.py flash`, the stub and JTAG are unavailable; writing is possible only with a signed image using `--encrypt`. Updating the bootloader or the partition table requires a separate signed procedure and an understanding of the SDM limitations.
- **Time synchronization.** The NTP offset is applied only when `epoch_clock` is configured and only if the measured RTT does not exceed 30 seconds; otherwise the response is ignored.
- **Network events.** `IotService` stops the session on `NetDown`, resets NTP/metrics and resumes connecting with backoff after the network recovers.

```mermaid
flowchart LR
    Cfg["sdkconfig.defaults.secure<br/>partitions_secure.csv"] --> Build["idf.py build"]
    Build --> App["unsigned app.bin"]
    Key["RSA private key<br/>outside the repository"] --> Check["cogitor_flash_secure.py<br/>digest check"]
    Digest["key digest"] --> Check
    Check --> Sign["espsecure sign_data -v 2"]
    App --> Sign
    Sign --> Signed["signed app.bin"]
    Signed --> Verify["espsecure verify_signature"]
    Verify --> Flash["esptool --no-stub --encrypt<br/>ota_0"]
    Flash --> Board["ESP32-S3 Secure Download Mode"]
```

## 17. Testing and Build Matrix

Host tests require no hardware: the HAL ports are represented by fakes, and the MQTT/CoAP interaction goes through the deterministic `FakeStream` and controlled clocks. The MQTT, AliCloud and ThingsBoard integration tests bring up real `Session`, `IotService`, transports and `MqttTransport`/`AlinkTransport`/`ThingsBoardTransport` over `FakeStream`, checking topics, packet formats, RPC, attributes, NTP, logs, metrics, connection loss, reconnection and shutdown. The HTTP tests work over the deterministic `TestStream` with controlled reads, breaks and write errors and check both the exact wire format and the client-server scenarios. The OTA tests use `FakeDownloader`, `FakeTarget`, `ScriptedBlockDevice`, `MemoryBlockDevice` and the same `TestStream`: they cover manifest/URL parsing, the geometry and errors of the block target, all updater outcomes, the download failure cause classes (`HTTP 404`/`503`, `host not found`, `connection refused`, `network unreachable`, `connect timeout`, `TLS certificate not trusted`, `TLS handshake failed`, `socket unavailable`, a bare `Status`) driven through `OtaTestStream::open_failure()` and a fake `ReasonDownloader` without hardware or a real stack, cancellation and reuse, and with `COGITOR_OTA_HAVE_HTTP` the HTTP downloader and the end-to-end `Updater + HttpDownloader + BlockDeviceTarget` scenario; `app::OtaService` is checked against a real `Session` with a fake transport and downloader: callback ownership and restoration, deferred install, progress and version messages, version skip versus `force`, cancellation before the install and mid-download through the pumped `Session::poll(0)`, busy refusal for a competing manifest, and a full post queue. The WebSocket/SSE tests work over the same `TestStream`: they check the exact format of upgrade requests/responses, frames of all lengths and roles, fragmentation, protocol/close codes, timeouts, client and server handshake errors, the SSE parser at chunk boundaries and all body-framing modes of the SSE client. The garland and display tests use deterministic `FakeLedStrip`/`TestStorage`/controlled time and fake `Gpio`/`Spi` with recording of wire commands and error injection; they are built only when the corresponding extra is enabled. The memory tests cover `MemArena` (initialization, base alignment, block splitting and coalescing, exact header accounting, exhaustion, `owns`, double/foreign free) and host placement over `fake_psram_*` (no PSRAM, `cap_without_psram`, opt-in override and reset, `PreferPsram`/`Internal`/`Psram` routing, fallback on exhaustion, `calloc_place` zeroing and overflow, `MemBuf`, `construct_place`/`destroy_place`). The Python test `tests/test_cogitor_flash_secure.py` substitutes `espsecure.py`/`esptool.py` and checks the secure-flash tool without hardware and without ESP-IDF (partition CSV parsing, slot selection, size boundaries, digest, sign/verify/`--no-stub --encrypt` commands, `erase_region`, dry-run and child-process errors).

| Test | What it verifies |
| --- | --- |
| `test_core`, `test_json`, `test_state_machine`, `test_loop` | Basic containers, JSON, `Result`, `StateMachine`, timers/subscriptions/`post` |
| `test_host`, `test_bus` | Host port and HAL GPIO/UART/SPI/I2C/PWM/Encoder interfaces |
| `test_mem` | `MemArena`: invalid init, aligned and unaligned base, exact capacity, `owns`, split/merge/coalesce with header accounting, absorbing the remainder without a split header, exhaustion, double and foreign free, idempotent `deinit`; host PSRAM: no-PSRAM behavior and `cap_without_psram`, `fake_psram_enable`/`disable`/`prefer`/`prefer_reset`, default matching `COGITOR_PREFER_PSRAM`, `PreferPsram`/`Internal`/`Psram` routing, deallocation by region ownership, fallback on exhaustion, `calloc_place` (zeroing reused memory, argument overflow), `MemBuf` (move/reset/size), `construct_place`/`destroy_place` |
| `test_coap` | CoAP codec and client, Observe, Block1/Block2, retransmissions |
| `test_mqtt` | MQTT 5 client, keepalive, QoS, subscriptions and the integration scenario with `IotService` |
| `test_session`, `test_iot_service` | Session, RPC, the built-in `rpc-list` catalog (empty, saturated, alias, app shadowing), attributes, NTP, firmware version report, logs, the `iot` card (manifest, `logs` and `level`, the momentary `sync`, rejected writes, a sync refused while the link is down, the gate re-read over a restart), the `reboot` method (ack before reset, `delayMs` default/negative/cap, owed over a dropped link, cancelled by `stop`, `500` while stopped, name left free when unset), metrics, reconnection |
| `test_metrics` | `MetricsService`: frame shape and source order, a silent source, buffer overflow (`NoMem` without sending), offline (`Closed`), send error, source-table overflow, lifecycle and the timer, manual mode, the default `hal::uptime_s()` |
| `test_netlink` | `hal::NetLink` and `hal::wait_link` over `FakeNetLink`: link up immediately, up after N polls, timeout, zero timeout, `poll_ms` clamping, the status of `start()` and `stop()` |
| `test_motor` | PID, `VelocityRamp`, DC/Stepper/Servo, `MotorService` and motor RPCs |
| `test_fs` | `MemoryBlockDevice`, the SD driver (SDHC/SDSC, command sequence, RMW, erase, timeouts, bus errors), LittleFS and SPIFFS (common set of operations, persistence, formatting, overflow, corrupted/empty medium, error injection, geometry validation, SD integration) |
| `test_http` | `Headers`, message parsing/serialization, `BodyReader`; `http::Client` (Host/framing/keep-alive/validation/1xx/gzipped and chunked responses, errors, body limits); `http::Server` (routes, 404/405/501/431/417/413/408, `Expect: 100-continue`, pipelining, reading/discarding the body, fixed/chunked/close-delimited responses, HEAD/204/304, limits and malformed API calls, roundtrip with the client) |
| `test_ota` | `parse_manifest`/`parse_url` (all fields, types, overflows, IPv6, ports, schemes, invalid characters), SHA-256 helpers; `BlockDeviceTarget` (geometry, region boundaries, erase/program/`sync`, errors, `abort`/retry); `Updater` (success, `progress_step`, unknown size, `max_image_bytes`, size and SHA mismatches, target/downloader errors, cancellation at all points, `Busy`/reentrancy, reuse); `HttpDownloader` (Host/port/IPv6, 200/chunked/close-delimited/1xx, non-200 and redirects, stream and sink errors, keep-alive) and the end-to-end OTA scenario over `MemoryBlockDevice`; `app::OtaService` (callback ownership, deferred install, progress/version reports, version skip and `force`, cancel before install and mid-download, busy refusal, full post queue) |
| `test_ws` | HTTP upgrade (client/server, request and response validation, preserving bytes after 101, repeated `request()` → `Busy`); WS helpers (RFC accept vector, keys, close codes); `ws::Connection` (all frame lengths, masking by role, fragmentation, control frames between fragments, ping/pong, close handshake and echo, UTF-8, protocol codes `1002`/`1007`/`1009`, timeouts, stream break); `WebSocketClient` and `WebSocketServer` (successful handshake, subprotocol, all 400/405/426 rejections and 101 response errors); `sse::Parser` (BOM, CR/LF/CRLF across chunk boundaries, comments, multi-line data, id/retry, limits, sticky errors); `sse::Writer` (exact format, injections, sink errors); `sse::Client` (chunked, Content-Length, close-delimited, trailers, idle timeout with continuation, framing and open errors, state reset) |
| `test_extensions` | `extensions::ExtensionService`: list/info/status, manifests, `config-get`/`config-set`, `start`/`stop`/`restart` with the `canStart`/`canStop` flags they report, `transport.set`, dependencies and refs, `501` for the dynamic-extension actions, desired attributes (apply, partial update, rejected and oversize writes reported as drift, unknown/null keys, offline apply), the `iot` card over `IotService` (list/info/config-get/config-set through the RPC, a refused `stop`, and `reported.apps`), errors and missing configuration |
| `test_garland` | `hal::LedStrip` and `LedStripService` (attach/replace/detach/capacities/HAL errors, the `gpio_is_flash_bound` tables for ESP32/S3+C3, the `led_attach`/`led_detach`/`led_list`/`set_led` RPCs, boundaries and the `400`/`404`/`503` codes); all 19 effects and `normalize_effect`/`effect_needs_tick`/`paint_frame` (strips, lengths, command limit, HSV/frame formulas); JSON configuration `write_config`/`parse_config` (full roundtrip, partial updates, clamping, `HH:MM` windows, duplicates, errors without changing the state); `GarlandService` (load/save, `quiet`/`active` windows with a midnight crossing, auto mode, timer rescheduling, restart, the `garland.get`/`garland.set` RPCs, all drawing branches); the `led` and `garland` cards through `extension_def()` (the panel manifest `gpio`/`count`/`brightness`/`color`/`action`, reading back the real strip, a verb without a strip returning `Unsupported`, a rejected write moving neither the cursor nor the strip, `start`/`stop`/`running` as the service lifecycle) |
| `test_display` | `display/types` (RGB565, `swap565`, Bayer, dithering) and the 8×8 font (glyph rows, ASCII 32..127, replacements); `Lcd::begin` validation and rollback on SPI errors at each step; the exact ST7789 and GC9A01 sequences (reset, MADCTL, COLMOD, the GC9A01 table of 42 commands, RAMCTRL, inversion, CASET/RASET, RAMWR, DISPON); `fill_rect`/`draw_bitmap`/`draw_text` clipping, negative origin, chunking and the `COGITOR_DISPLAY_CHUNK_PIXELS` limits, display/inversion/backlight control, the `Esp32Lcd` defaults from `COGITOR_DISPLAY_*` |
| `test_cogitor_flash_secure.py` | `tools/cogitor_flash_secure.py`: dry-run, sign-only/verify, `ota_0`/`ota_1` selection from CSV and explicit `--addr`, size checks of the app and of the signed image, key digest (match/mismatch/format), `erase_region` for `otadata`/`nvs` before `write_flash`, the `COGITOR_SECURE_BOOT_KEY`/`COGITOR_FLASH_PORT`/`IDF_PATH`/`IDF_PYTHON_ENV_PATH` environments, argument, file and child-process errors |
| `test_alicloud` | Alink codec, topics, property/service/desired/NTP/OTA mapping and the integration scenario |
| `test_thingsboard` | Standard/Short topics, telemetry, attributes, RPC and the integration scenario |
| `test_linux` | Linux port: sockets, storage, GPIO/UART/SPI/I2C/PWM/Encoder |
| Header checks | Each public header (including `mem`, `mem_arena`, `http`, `ota`, `ws`, `sse`, `garland`, `display`) and the port headers compile independently |

Typical build configurations:

| Configuration | Key parameters |
| --- | --- |
| Host | `COGITOR_PORT_HOST=ON`, `COGITOR_BUILD_TESTS=ON`, optionally the adapters, HTTP and WebSocket/SSE (`COGITOR_EXTRA_HTTP=ON`, `COGITOR_EXTRA_WS=ON` by default); OTA is no longer an extra — `cogitor_ota` and `app::OtaService` are always built; the verified combinations are OTA without HTTP (`COGITOR_EXTRA_HTTP=OFF`), a build without WebSocket/SSE (`COGITOR_EXTRA_WS=OFF`), a build without HTTP and WebSocket/SSE (`COGITOR_EXTRA_HTTP=OFF`, `COGITOR_EXTRA_WS=OFF`) and the fatal configuration error at `COGITOR_EXTRA_HTTP=OFF`, `COGITOR_EXTRA_WS=ON` |
| Host with file systems | Additionally `COGITOR_FS_LITTLEFS=ON` + `COGITOR_LITTLEFS_DIR=<path>`, `COGITOR_FS_SPIFFS=ON` + `COGITOR_SPIFFS_DIR=<path>` |
| Host with garland and display | `COGITOR_EXTRA_GARLAND=ON`, `COGITOR_EXTRA_DISPLAY=ON`; the combinations with the extras disabled (`OFF`/`OFF`) are verified, the GC9A01 and ST7789 selection through the CMake cache and the `host-garland` preset, different `COGITOR_DISPLAY_CHUNK_PIXELS`/panel sizes |
| Host/Linux/STM32 via presets and ccmake | `CMakePresets.json`: `host`, `host-garland`, `stm32-h743`, `stm32-f407` (Windows/MinGW); on Linux — `ccmake`/`cmake-gui` or `cmake -G Ninja`; interactive editing of `COGITOR_*` |
| Linux | `CMAKE_SYSTEM_NAME=Linux`, `COGITOR_BUILD_TESTS=ON`; when needed `COGITOR_ENABLE_DTLS=ON` and `COGITOR_MBEDTLS_*` |
| STM32 bare-metal/FreeRTOS | `COGITOR_PORT_STM32=ON`, the `arm-none-eabi.cmake` toolchain, MCU selection H743/F407, optionally FreeRTOS and lwIP sockets; PSRAM options `COGITOR_PREFER_PSRAM` and `COGITOR_STM32_PSRAM_BSS` (`.psram` section) |
| STM32 netbridge | Additionally `COGITOR_NETBRIDGE_STM32=ON`, `COGITOR_NETBRIDGE_DIR=<path>`, `NETLINK_TRANSPORT=uart|spi` |
| ESP32 | The ESP-IDF project pulls `components/cogitor-*` as managed components (`git:` + `path:` in `idf_component.yml`) or points `EXTRA_COMPONENT_DIRS` at a local checkout; `idf.py menuconfig` uses `components/cogitor-core/Kconfig.projbuild`; the `examples/cogitor-iot-garland` and `examples/netbridge/esp32` examples |
| ESP32-S3 PSRAM | The `sdkconfig.defaults.psram` profile (heap placement and DRAM/PSRAM metrics) in `examples/cogitor-iot-garland`; verified on an ESP32-S3 board with octal PSRAM: telemetry `freePsram`/`minFreePsram` is about 8 MB, the example's static objects stay in internal RAM, and a runtime NVS write (garland config via the `extension` RPC) survives the PSRAM cache being disabled for the flash write without a reboot. The static-placement capability (`CONFIG_COGITOR_PSRAM_BSS` → `EXT_RAM_BSS_ATTR`, the `.ext_ram.bss` section) remains in the SDK — on the measured build it moved 24 KB of statics into PSRAM (`0x3c0f0000`) and added 37.9 KB to the internal DRAM heap (`totalDram` 306,124 → 344,052); the example does not use it, and there is no `sdkconfig.defaults.psram-bss` profile in the example anymore |
| ESP32 / ESP32-S3 secure | The `sdkconfig.defaults.secure` profile + `partitions_secure.csv` in both examples: an ESP-IDF 5.5.1 build for `esp32s3` in the garland example and for a plain `esp32` (with `CONFIG_ESP32_REV_MIN_3`) in netbridge — 16MB flash, table offset `0x10000`, `ota_0` `0x20000`, signing and flashing via `tools/cogitor_flash_secure.py` |
| ESP32-S3 OTA without Secure Boot | The base `sdkconfig.defaults` profile + `partitions_ota.csv` in `examples/cogitor-iot-garland`: an ESP-IDF 5.5.1 build for `esp32s3` (4MB flash, `ota_0` at `0x20000` and `ota_1` at `0x1A0000`, 1.5MB each) produces 980,192 bytes in the base profile (0xEF4E0) and 1,051,168 with `.ota-bundle` layered on (0x100A20), leaving 38% and 33% of each slot free, whereas IDF's stock dual-OTA table gives each slot 1MB and the bundle adds about 64KB of `.rodata` |

### 17.1 CI

`.github/workflows/ci.yml` replays the matrix above for the ports that need no hardware: the host variants over every documented option combination (default; OTA without HTTP and WebSocket/SSE; no WebSocket/SSE; garland+display; adapters; `COGITOR_PREFER_PSRAM`) with `ctest`, the Linux port (`CMAKE_SYSTEM_NAME=Linux`, the `cogitor_tests_linux` target), a host build with littlefs/SPIFFS (sources arrive through `tools/ci/deps.sh ensure fs` from `deps.lock`: littlefs by its own tag, SPIFFS from `pellepl/spiffs` at the commit Espressif vendors as the `components/spiffs/spiffs` submodule — exactly the code `CONFIG_COGITOR_FS_SPIFFS` points at by default; the old `spiffs/spiffs` path returns 404), and negative configuration checks — `COGITOR_EXTRA_WS` without HTTP and `COGITOR_FS_LITTLEFS` without `COGITOR_LITTLEFS_DIR` must fail at configure rather than silently build without the requested extra. A separate matrix job cross-compiles `ports/stm32` for H743 and F407 with PSRAM disabled and enabled (`COGITOR_PREFER_PSRAM` plus `COGITOR_STM32_PSRAM_BSS`) against the ST CMSIS headers: there are no on-target tests there, so the gate is a clean compile of the core and the port. The port has to build against both CMSIS shapes the projects use: the ST packages (`cmsis_core/CMSIS/Core/Include`, with `STM32F407xx` required for F4) and the vendored appcore headers (family-level `STM32F4XX`, BSRR split into `BSRRL`/`BSRRH`); the GPIO code picks the register shape from the header itself rather than from the family, so switching CMSIS supplier does not break the build. The `stm32-netbridge-example` job additionally builds `examples/netbridge/stm32` against pristine upstream FreeRTOS, lwIP, mbedTLS, CMSIS and netbridge trees - not the trimmed appcore copies, which is what hides defects like the vendor `mbedtls_config.h` shadowing the board config. The gate there is not only the link but two assertions on the image: TLS really is in it (`arm-none-eabi-nm` finds `mbedtls_ssl_handshake` and `mbedtls_x509_crt_parse`, the link map finds `mbedtls_tls.cpp.obj`), and the `readelf -lW` LOAD segments keep the image top below the `0x081E0000` sector. The CA for that build is generated on the fly (`openssl req -x509`, tied to nothing): with an empty `COGITOR_EXAMPLE_CA_FILE` the compiler can see that `app_task` returns before it touches the stream and dead-code eliminates the whole TLS stack, so without a CA the "TLS is compiled in" assertion would be trivially green.

`.github/workflows/esp32.yml` builds the examples inside the `espressif/idf:release-v5.5` container: `examples/cogitor-iot-garland` with the base, ota-bundle, secure, secure-bundle and psram profiles. OTA is always built, so the two-slot partition table is already carried by the base profile `sdkconfig.defaults` — `partitions_ota.csv` (4 MB, `ota_0` at `0x20000` and `ota_1` at `0x1A0000`, 1.5 MB each, no Secure Boot); `sdkconfig.defaults.secure` swaps in `partitions_secure.csv` (16 MB, `ota_0`/`ota_1`, `nvs_key`) for a locked board, `.ota-bundle` switches the firmware download stream to the system CA bundle, and `.psram` enables external RAM and layers on top of `.secure`. IDF's stock tables do not qualify: the 2 MB one has a single factory slot, and the template dual-OTA one gives each slot 1 MB, which the image with the CA bundle overflows. The steps assert the outcome, not that the build merely ran: base and ota-bundle — `CONFIG_ESPTOOLPY_FLASHSIZE="4MB"`, `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_ota.csv"` and `# CONFIG_SECURE_BOOT is not set`; the bundle profiles — `CONFIG_COGITOR_GARLAND_OTA_CA_BUNDLE=y`, `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y` and a generated `build/esp-idf/mbedtls/x509_crt_bundle` (which is what keeps the `Trust::Bundle` branch compiling); secure, secure-bundle and psram — `CONFIG_SECURE_BOOT=y`, `CONFIG_SECURE_FLASH_ENC_ENABLED=y` and `partitions_secure.csv`; plus `idf.py size` (the image must fit the slot) and `CONFIG_IDF_TARGET="esp32s3"`. Secure Boot in CI is configuration only: the signing key never enters CI, so the images stay unsigned. The `netbridge` job builds for a plain `esp32` (the garland matrix is `esp32s3`) with the `sdkconfig.defaults.secure` profile and greps the resolved `sdkconfig`: `CONFIG_ESP32_REV_MIN=3`, `CONFIG_SECURE_BOOT=y`, `CONFIG_SECURE_BOOT_V2_ENABLED=y`, `CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME=y`, `# CONFIG_SECURE_BOOT_V1_ENABLED is not set`, `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_secure.csv"`. The assertion is on the outcome, not on the build succeeding: without the revision floor Kconfig cannot select RSA v2, drops `CONFIG_SECURE_BOOT_V2_ENABLED` silently and resolves to v1, which then needs a public verification key at configure time — so CI fails loudly instead of quietly switching scheme. Signing keys, device tokens and Wi-Fi passwords are not part of CI — they are not in the repository — so the ESP32 gate is compile, link and partition fit, while on-board behaviour is verified locally through `tools/cogitor_flash_secure.py`. The build step of the `netbridge` job passes `-DSDKCONFIG`: without it `idf.py -B <dir>` writes the configuration to the repository-root `./sdkconfig`, values already stored there take precedence over `SDKCONFIG_DEFAULTS`, and a profile is silently overridden by the configuration of the previous matrix entry.

External versions — the IDF image, Arm GCC, CMSIS, littlefs, SPIFFS, FreeRTOS, lwIP, mbedTLS and netbridge — are pinned in `deps.lock` rather than in the workflow files: one section per dependency with `kind` (git | archive | toolchain | container), `url`, an optional `mirror`, `ref`, a 40-character `rev`, `sha256` for archives, `probe` files, `sets`, `host` and `policy`. Only `tools/ci/deps.sh` reads the lock; CMake still takes dependencies by path (`COGITOR_*_DIR`, `ARM_GNU_TOOLCHAIN_PATH`), so acquiring a tree stays an explicit act — a person's or a workflow's, never a configure step's. Commands: `check` (offline lock validation), `ensure` / `update` / `verify <id|set|all>`, `path <id>[/<sub>]`, `env <toolchain-id>` (those lines are quoted for `eval`; a runner env file stores a line verbatim, so the workflows write the `path` value into `$GITHUB_ENV`/`$GITHUB_PATH` instead), `image <container-id>`, `list`; the environment knobs are `COGITOR_DEPS_DIR`, `COGITOR_DEPS_LOCK`, `DEPS_OFFLINE`, `DEPS_SKIP_MIRROR`, `DEPS_DIR_<ID>` and `GIT_DEPTH`. `policy = freeze` (the default) demands `HEAD == rev`: a retagged release, or a mirror that diverged from the origin, is an error instead of a quiet substitution; `policy = head` is allowed exactly where this repository follows a branch (CMSIS `master`, the project's own netbridge `master`) and reports drift as a warning. The `probe` files in the lock are the ones CMake looks for, so a satisfied `ensure` cannot leave a tree that fails to configure, and `DEPS_DIR_<ID>` uses a caller's checkout as given and never rewrites it — `update` included. A toolchain is reused only when its version matches (`arm-none-eabi-g++ -dumpversion` against the lock's `version`), because the apt compiler is present on runner images and is not the code generator that produced the published sizes. An entry for another host is stood down by `ensure` and by `verify` alike: the two toolchain entries share one directory, so without the gate the Windows install would answer for the linux entry (and the other way round) with a version that host never ran. The first CI job, `deps`, runs `check` and `test_deps.sh` — 100 offline checks of the provisioner against local fixtures (a moved tag, a mirror with a different commit and declining the mirror, a wrong sha256, a missing `probe`, an unreachable origin, override protection, the host gate on both commands and quote-free `path` answers, a container version mismatch, an annotated-tag pin, and both unpacking branches — tar.gz and zip); the ESP32 jobs open with `deps.sh verify idf`, which reads the version from the running container itself: `$IDF_PATH/version.txt`, and in the Espressif image, where that file does not exist, `components/esp_common/include/esp_idf_version.h`. `.github/workflows/*` set `DEPS_SKIP_MIRROR=1` so a hosted runner never reaches for the self-hosted netbridge mirror, while on the LAN runner of the Gitea instance the mirror wins instead. Windows runners are intentionally absent: `CMakePresets.json` targets MinGW and the host suite does not build under MSVC.
