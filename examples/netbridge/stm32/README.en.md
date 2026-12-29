# STM32H743 example: netbridge + MQTTS + built-in HTTP server

A node on STM32H743VIT6: it reaches the cogitor-go platform over **MQTTS** (TLS 1.2,
pinned platform CA) through an ESP32 netbridge, and it serves its own status page over
HTTP on port 80 through that same netlink. This is a standalone CMake project — like a
product firmware it pulls the SDK in with `add_subdirectory()` and decides for itself
which third-party sources to compile.

[Русский](README.md) | English

## Layout

- `main.cpp` — example configuration, two FreeRTOS tasks (`app`, `web`), the
  `TcpStream → TlsStream → mqtt::Client → iot::MqttTransport` stack, the service
  startup (`NetbridgeStm32` → `IotService` → `MetricsService`),
  and the status source behind the page.
- `CMakeLists.txt` — the whole project: dependency paths, FreeRTOS/lwIP/mbedTLS
  libraries, the firmware, `.bin`/`.hex`, and the `flash` target.
- `board/board.{h,cpp}` — 400 MHz clock tree (HSE 25 MHz → PLL1), two LEDs, USART1
  console, newlib glue (`_sbrk`), the FreeRTOS failure hooks, and `LWIP_RAND`/
  `LWIP_ASSERT`/`mbedtls_hardware_poll` on the H7 RNG. Register-level, no ST HAL — the
  same way `ports/stm32` is written.
- `board/FreeRTOSConfig.h` — preemptive scheduling, 1 kHz tick, `configUSE_TIMERS 0`
  (this kernel copy has no `timers.c`), ISR names bound through `#define` (they are
  naked in `port.c`).
- `board/lwipopts.h`, `board/arch/cc.h` — lwIP 2.2 as `NO_SYS=0` with sockets: tcpip
  task shape, pools, `MEMP_NUM_TCP_PCB_LISTEN`, type and byte-order glue.
- `board/cogitor_mbedtls_config.h`, `board/mbedtls_port.cpp` — minimal legacy (non-PSA)
  mbedTLS 3.6: TLS 1.2, ECDHE-ECDSA + AES-GCM, X.509/PEM, ECP P-256, a 24 KiB static
  memory pool in DTCM, entropy from the hardware RNG. The pool sits in tightly-coupled
  memory the way stm32-appcore puts its TLS buffers: only the core touches it, and the EC
  math walks it thousands of times per handshake, so the shared AXI bus would only make
  that slower. No date validation — the board's RTC is
  not used, and the node gets wall time from the platform (`IotService`'s NTP offset).
- `board/platform_ca.hpp` — the platform root PEM. Empty by default, which is the right
  repository default.
- `board/startup_h743.c`, `board/STM32H743VI.ld` — vector table, `.data`/`.bss`/`.ccmram`,
  constructor loop. `FLASH` is capped at 1920 KiB, so the linker **cannot** place code over
  the `0x081E0000` sector (DeviceSecrets/FlashConfig).
- `iot/telemetry.{hpp,cpp}` — the `hal::MetricsSource` handed to `app::MetricsService`:
  the part's RAM and flash, netlink and Wi-Fi. The source reads a snapshot from a plain struct through a
  function pointer, so it needs neither the services nor a board, which is why the
  frame is checked on the host.
- `iot/identity.{hpp,cpp}` — the device attributes (`mcu`, `netlink`, `coreHz`,
  `httpPort`, `tls`). Overflow returns `NoMem` rather than a shortened document: that
  would replace the node's whole reported attribute set with garbage.
- `net/tcp_listener.{hpp,cpp}` — `bind`/`accept` for lwIP sockets. The SDK has no listening
  socket abstraction (`hal::Stream` is client-only) and `hal::stm32::TcpStream` cannot adopt
  an already accepted connection, so accepting lives here.
- `web/status_page.{hpp,cpp}`, `web/web_routes.{hpp,cpp}` — status JSON renderer and the HTTP
  routes. These layers deliberately know nothing about the board: a struct plus
  `hal::Stream`, which is what makes the whole interface testable on a desktop (see
  "Tests").

## Build

Needs arm-none-eabi-gcc (built and verified against GCC 15.2.1), CMake 3.21+, ninja or
MinGW Makefiles, and five source trees that are **not** downloaded automatically:

| Variable | Points at |
| --- | --- |
| `COGITOR_SDK_DIR` | the `cogitor-iot-sdk` root (default: `../../..`) |
| `COGITOR_FREERTOS_DIR` | FreeRTOS-Kernel V11 (`tasks.c`, `portable/GCC/ARM_CM4F`) |
| `COGITOR_LWIP_DIR` | lwIP 2.2 (`src/include/lwip`, `contrib/ports/freertos`) |
| `COGITOR_MBEDTLS_DIR` | mbedTLS 3.6 (`include/mbedtls`, `library`) |
| `COGITOR_STM32_CMSIS_INCLUDE_DIRS` | directories providing `core_cm7.h` and `stm32h743xx.h` |
| `COGITOR_NETBRIDGE_DIR` | the netbridge repository (`hosts/stm32/net/net_link.cpp`) |

The block below is the "fetch it yourself" path; the SDK keeps the pins in `deps.lock` and
the fetcher in `tools/ci/deps.sh` (run from the repository root), which is what CI does:

```bash
sh tools/ci/deps.sh ensure example               # FreeRTOS, lwIP, mbedTLS, CMSIS, netbridge
eval "$(sh tools/ci/deps.sh env arm-gnu-linux)"  # ARM_GNU_TOOLCHAIN_PATH; Windows: arm-gnu-windows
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
  -DCOGITOR_EXAMPLE_CA_FILE=<ca.pem>
cmake --build build/stm32-netbridge
```

Your own trees (working copies, patches, another version) are passed through the same
variables directly; `DEPS_DIR_<ID>` tells the provisioner to use them as given and never
rewrite them.

Outputs: `netbridge_stm32.elf`, `.bin`, `.hex`, `netbridge_stm32.map` and the section
sizes. Current build for reference: 243 KiB flash, 224 KiB AXI SRAM, 65 KiB DTCM (the
lwIP `memp` pools and the crypto pool).

The netlink defaults to USART3 (`NETLINK_TRANSPORT=uart`); for an SPI2 bridge pass
`-DNETLINK_TRANSPORT=spi` (rate: `NETLINK_SPI_CLOCK_HZ`, which must match the bridge).

## Connecting to the platform

**TLS is mandatory.** Port 1883 is rejected at compile time (`static_assert` in
`main.cpp`): a silent downgrade to plaintext is the failure mode nobody notices until the
credentials are replayed. With no CA configured the node does not connect at all — it
logs `no platform CA`.

1. The CA is public, no credentials needed:

   ```bash
   curl -fsS -k https://<host>/api/v1/mqtt/ca.pem -o ca.pem
   ```

   `-k` is justified exactly once, on a network you control: downloading a certificate
   cannot authenticate itself. From then on that PEM is pinned in the firmware and checked
   on every handshake.

2. Register the device in a product (`product_id`, `device_id`, `access_token`) — the same
   way as in the ESP32 example.

3. Secrets (`COGITOR_EXAMPLE_ACCESS_TOKEN`, `COGITOR_EXAMPLE_WIFI_PASSWORD`) come either
   from environment variables — that is what CI does — or from `-D...` in the build
   directory. They are not in the repository: `build/` is not tracked. An empty token is
   not a broker rejection: the transport never opens a socket, and `last_error` on the
   status page reads `InvalidArg` — reconfiguring without the environment variable is the
   usual way to get it.

4. `COGITOR_EXAMPLE_WIFI_SSID`/`_PASSWORD` are the Wi-Fi the ESP32 bridge joins; they are
   handed to the bridge over the netlink after the services start.

The configuration strings reach the binary as compiler macros (`COGITOR_EXAMPLE_*`), so one
built image corresponds to one platform installation. That is deliberate: a fallback of
"read it from flash if unset" would let a firmware silently talk to a different stand.

### What reaches the platform

`app::MetricsService` builds one telemetry frame every 30 s: `uptimeSeconds` plus
whatever `iot/telemetry.cpp` contributes.

| Group | Keys |
| --- | --- |
| Node RAM | `totalDram`, `freeDram`, `minFreeDram`, `ccmTotalBytes`, `ccmUsedBytes` |
| Heap | `freeHeap`, `minFreeHeap` |
| Flash | `storageTotalBytes`, `storageUsedBytes` |
| Netlink | `linkReady`, `linkBaud`, `linkRxFrames`, `linkTxFrames`, `linkCrcErrors`, `linkOversize` |
| Wi-Fi (after association) | `wifiConnected`, `wifiRssi`, `wifiChannel`, `wifiSsid`, `wifiIp` |

The key names are the ones `hal::esp32::HeapMetrics` publishes in the ESP32 example (and
the `totalDram`/`storage*` ones stm32-appcore publishes for this same board); the values
come from this board's real memory map:

- `totalDram` is the part's SRAM, not a pool size: 512 KiB AXI + 288 KiB of D2
  (SRAM1/2/3) + 64 KiB of D3 (SRAM4) = 864 KiB. DTCM stays out of that sum and has its
  own `ccm*` pair, because DMA cannot reach it and its pressure is a separate fact;
  ITCM is not data memory at all. DTCM holds the lwIP `memp` pools — the linker pulls them
  in by name through `memp_memory_*`/`memp_tab_*` — and the mbedTLS pool, while the `mem.c`
  heap (32 KiB), the `heap_4` pool (64 KiB), the task stacks and the log ring stay in AXI,
  because the DMA controllers cannot reach DTCM. So `ccmUsedBytes` counts the crypto pool as
  stm32-appcore does, not lwIP alone.
- `freeDram`/`minFreeDram` are measured, not declared: the AXI span nothing owns between
  `__spare_base` and the current MSP, the tail of the newlib reservation between the
  break and `__heap_end`, the free blocks of `heap_4`, and the banks the image does not
  map. Those D2/D3 banks are clock-gated after reset and absent from `.ld`, so they are
  "spare", not "allocatable" - the README keeps that difference in prose rather than
  inventing a key name for it.
- `freeHeap`/`minFreeHeap` remain the `pvPortMalloc()` ceiling: on a megabyte part this
  is visibly the smaller number, and it should be, because the pool size is a build
  choice (`configTOTAL_HEAP_SIZE`), not a property of the silicon.
- `storageTotalBytes` is the whole flash array (1920 KiB for the image + 128 KiB of
  CONFIG holding DeviceSecrets), `storageUsedBytes` is what the built image occupies of
  it (text, rodata, the `.data` initializers) from linker symbols. `.bss` costs RAM, not
  flash.

The reservations come from `board/STM32H743VI.ld` (`__ram_size`, `__ccmram_size`,
`__flash_size`, `_config_flash_size`, `__spare_base`) instead of a second copy of "128K"
in C++ — otherwise a metric could drift away from the memory map silently.

The session counters (`connects`, `reconnects`, `connectFailures`, `disconnects`, `ntp*`,
`uptimeMs`) are published by `app::IotService` in their own frame.

Three things are missing on purpose: `largestFreeBlock`/`largestFreeDramBlock`, because
`heap_4` has no way to ask for the largest free block (ESP32's `heap_caps` does);
`freePsram`/`minFreePsram`, because this board has no PSRAM (appcore's external SPI flash
is storage, not RAM); and `bridgeHeapFree`/`bridgeHeapMin`, because querying the bridge
blocks until it answers while `NetLink` belongs to the netlink task.

`iot/identity.cpp` publishes the attributes — once per transition into `online` (the
callback is installed before the services start and `app::IotService` chains it after its own
`ota_version`/NTP work): `mcu`, `netlink` (`spi2` or `usart3`, read back from
`NETLINK_TRANSPORT` instead of a second switch), `coreHz`, `httpPort`, `tls`. The session
adds `firmwareVersion` and `otaModule`. `apps`, `features` and `transport` will not appear
here: `ExtensionService` publishes those, and this node has no applets — a key set is a
contract, not decoration on a device card.

## Flashing

```bash
cmake --build build/stm32-netbridge --target flash   # openocd on PATH, or -DOPENOCD_PATH=...
```

`flash` runs `flash write_image erase` on the built `.bin`, so it erases only the sectors
the image covers, and it connects with `adapter speed 240`, `transport select swd` and
`reset_config none separate` — without those the access port is lost mid-programming on
H743 + ST-Link V2. `find_program` looks for `openocd` on PATH; guessing a version-bearing
install directory in CMakeLists buys nothing except a break the first time xPack is
upgraded. **There is deliberately no full-chip erase target**: the `0x081E0000` sector holds
DeviceSecrets and FlashConfig, and losing them means re-provisioning the stand and
re-registering the device. To flash by hand instead:

```bash
openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
  -c "adapter speed 240" -c "transport select swd" -c "reset_config none separate" \
  -c "init; reset halt; flash write_image erase build/stm32-netbridge/netbridge_stm32.bin 0x08000000; reset run; shutdown"
```

Expected linker warnings: `_close/_write/... is not implemented` (from
`-specs=nosys.specs`; stdio is not used here) and "LOAD segment with RWX permissions"
(`.init_array` carries the W flag per the ELF spec; H7 flash cannot be written in place
anyway).

## SWD debugging with no UART on the bench

The only console here is the RAM ring `g_log_ring` in `board/log_ring.hpp` (8 KiB). It is
readable from a debug session, so it needs neither a USB-UART nor a working stack. The
layout is fixed on purpose: `char data[8192]`, then `len`, `written`, `trimmed` (on ARM32
`size_t` is 4 bytes, so the counters sit at `cap`, `cap+4`, `cap+8`). `written` counts every
byte the firmware ever appended and `trimmed` how many appends evicted the oldest bytes, so
`written - (len - 15)` answers "how much of what it said is already gone". The ring also answers "why is there no
session": `connect failed: <Status> tries=N` appears whenever the failed-attempt status changes (the same value the
page reports as `last_error`), and no such line while `online:false` means `IotService` is not attempting a connect.

```bash
NM=arm-none-eabi-nm
$NM -S build/stm32-netbridge/netbridge_stm32.elf | grep g_log_ring   # address and size
openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
  -c "adapter speed 240" -c "transport select swd" -c "reset_config none separate" \
  -c "init; halt; dump_image D:/tmp/ring.bin 0x24016c00 8204; reset run; shutdown"
```

Verified for H743VIT6 + ST-Link V2 (V2J37S7):

- `reset_config none separate` is required: with the default `srst_only` the chip reaches a
  state where OpenOCD reliably loses the AP (`Fail reading CTRL/STAT register`,
  `Examination failed`) and every memory read comes back as zeros.
- `program <elf>` is unusable on this pair — use
  `flash write_image erase <bin> 0x08000000`.
- `mdd` is rejected (`Error: Size 8 not supported`), and `mdw`/`reg` output never reaches
  stdout in `-f script.tcl` mode. Dump with `dump_image` and decode on the host.
- Paths inside Tcl are Windows-style with forward slashes (`D:/tmp/ring.bin`); `cygpath -w`
  gives backslashes, which Tcl refuses.
- One OpenOCD owns the ST-Link: a second copy reports "Debug adapter doesn't support any
  transports?". Either kill the first or work through the running server's GDB port `:3333`.

`arm-none-eabi-gdb` driven from a script file (`-x probe.gdb`) resolves C++ symbols and reads
function-local statics, so the netlink counters are visible without a single log line. Two
things cost me time:

- `could not convert '...' from the host encoding (CP1252) to UTF-32` is harmless; the
  expression still evaluates.
- Names containing `()` (`NetbridgeStm32::shared()::instance`) cannot be parsed, and a type
  that `ptype 'net::NetLink'` finds is still rejected inside a cast. GDB prints
  `<cogitor::app::NetbridgeStm32::shared()::instance+20>` on its own — take the numeric
  address from there, and read the struct as raw words at offsets from `ptype /o`.

**`detach` does not resume the target.** After `print` or `dump memory` the core stays
halted: the MQTT session dies on keepalive, the platform shows `offline`, and it looks
exactly like "the firmware never reconnects". End the script with:

```gdb
monitor reset run
detach
```

## Status page

The node listens on `COGITOR_EXAMPLE_HTTP_PORT` (80 by default) at the address the bridge
obtained:

| Route | Answer |
| --- | --- |
| `GET /` | self-contained HTML page that polls `/api/status` every 2 s |
| `GET /api/status` | JSON: firmware, host/product/device, online/tls/ntp, netlink, Wi-Fi (SSID, RSSI, channel), IP, session and metric counters, uptime, free heap, LED |
| `POST /api/led` | toggles LED PE1; `409` when the node cannot drive it |

`http::Server` already answers 404 for an unknown path and 405 with an `Allow` list for a
wrong method, so the routes do not duplicate them. The `web` task accepts one connection at
a time and only reads counter snapshots — there is no mutex anywhere in the example, and a
hung browser tab cannot stall the MQTT session.

## Tests

The page and the renderer are board-free, so they run in the SDK's ordinary host test:

```bash
cmake -S . -B build/host -G Ninja && cmake --build build/host --target cogitor_tests
ctest --test-dir build/host --output-on-failure
```

`tests/test_stm32_web.cpp` covers the full and the empty snapshot, JSON escaping (`"`, `\`,
newlines, control bytes), the scratch-fit boundary (exact, one byte short, empty),
`200/404/405/HEAD`, the LED toggle, `503` with no status source installed, and the
`500` plus rejection counter when the status does not fit.

`tests/test_stm32_telemetry.cpp` and `tests/test_stm32_identity.cpp` cover what the
platform sees. The frame is built exactly the way `app::MetricsService` builds it (open
object, `uptimeSeconds`, then the source), and the cases are: memory and netlink with Wi-Fi
off, the counters while `linkReady` is false — the case where they are the whole story —
absent Wi-Fi keys before association, empty `wifiSsid`/`wifiIp` left out, SSID escaping, a
provider that refuses, a source with no provider, the exact frame-overflow boundary, and a
worst-case frame (32-byte SSID, widest counters) against `MetricsService::kJsonBytes`. The
attributes get the exact document, `tls:false`, empty strings, escaping, and the same
fit boundary.

## CI

`ci.yml` builds this example in its own job (`stm32-netbridge-example`) against pristine
upstream trees - not the trimmed copy `stm32-appcore` carries, which is exactly what hides
portability problems in an example meant to be copied out. Two assertions run on the image:

- TLS really is in it: `arm-none-eabi-nm` looks for `mbedtls_ssl_handshake` and
  `mbedtls_x509_crt_parse`, and the link map for `mbedtls_tls.cpp.obj`. For that to mean
  anything the job generates a throwaway CA (`openssl req -x509`; public, tied to nothing)
  and passes it as `COGITOR_EXAMPLE_CA_FILE`: with an empty CA the compiler can see that
  `app_task` returns before it touches the stream, so the whole TLS stack is dead-code
  eliminated and the image links as cleanly as it would with `COGITOR_STM32_TLS=OFF`.
- the image stays clear of the `0x081E0000` sector: `readelf -lW` over the LOAD segments
  gives the image top, compared against that address, where `DeviceSecrets` and
  `FlashConfig` live. The linker script caps `FLASH` already, so this guards the cap
  against an accidental edit.
