#include "cogitor/app/netbridge_stm32.hpp"

#include <cstdio>
#include <cstring>
#include <string_view>

#include "FreeRTOS.h"
#include "cogitor/hal/system.hpp"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
#include "net/net_link.h"
#include "semphr.h"
#include "task.h"

namespace cogitor::app {

namespace {

constexpr size_t kFrameMax = 1520;
constexpr uint8_t kTxSlots = 8;
constexpr uint32_t kStopTimeoutMs = 2000;

void derive_mac(uint8_t out[6]) noexcept
{
#if defined(STM32H743xx)
    const volatile uint32_t* uid =
        reinterpret_cast<const volatile uint32_t*>(0x1FF1E800u);
#else
    const volatile uint32_t* uid =
        reinterpret_cast<const volatile uint32_t*>(0x1FFF7A10u);
#endif
    out[0] = 0x02;
    out[1] = static_cast<uint8_t>(uid[0] >> 8);
    out[2] = static_cast<uint8_t>(uid[0]);
    out[3] = static_cast<uint8_t>(uid[1] >> 16);
    out[4] = static_cast<uint8_t>(uid[1] >> 8);
    out[5] = static_cast<uint8_t>(uid[1]);
}

} // namespace

struct NetbridgeStm32::Impl {
    struct TxSlot {
        uint16_t len = 0;
        uint8_t data[kFrameMax] = {};
    };

    NetbridgeStm32Options opts{};
    net::NetLink link{};
    struct netif nif{};
    TaskHandle_t task = nullptr;
    SemaphoreHandle_t exit_sem = nullptr;

    volatile bool claimed = false;
    volatile bool started = false;
    volatile bool stop_req = false;
    volatile bool netif_added = false;
    volatile bool ready = false;
    volatile bool associated = false;
    volatile uint32_t baud = 0;
    volatile uint32_t rx_frames = 0;
    volatile uint32_t tx_frames = 0;
    volatile uint32_t crc_errors = 0;
    volatile uint32_t oversize = 0;

    bool dhcp_started = false;
    bool lease_logged = false;
    struct netif* previous_default = nullptr;

    char cred_ssid[33] = {};
    char cred_pass[65] = {};
    bool cred_pending = false;
    bool cred_save = false;
    uint32_t wifi_retry_at = 0;

    NetbridgeWifiStatus wifi{};

    TxSlot tx_slots[kTxSlots]{};
    volatile uint8_t tx_head = 0;
    volatile uint8_t tx_tail = 0;
    volatile uint8_t tx_used = 0;
    volatile uint8_t tx_ready = 0;

    static err_t init_netif(struct netif* nif) noexcept;
    static err_t init_netif_full(struct netif* nif) noexcept;
    static err_t linkoutput(struct netif* nif, struct pbuf* p) noexcept;
    static void data_sink(const uint8_t* frame, uint32_t len, void* ctx) noexcept;
    static void pump_noop(void* ctx) noexcept;
    static void wifi_cb(bool up, void* ctx) noexcept;
    static void wifi_state_cb(void* ctx) noexcept;
    static void add_netif_cb(void* ctx) noexcept;
    static void remove_netif_cb(void* ctx) noexcept;
    static void task_entry(void* arg) noexcept;

    void run() noexcept;
    void push_wifi(uint32_t now) noexcept;
    void drain_tx() noexcept;
    void pump_peer_logs() noexcept;
};

err_t NetbridgeStm32::Impl::init_netif(struct netif* nif) noexcept
{
    nif->name[0] = 'w';
    nif->name[1] = 'l';
    /* netif::name is two characters in lwIP; the instance digit is netif::num,
     * assigned by netif_add() and printed by lwIP as "wl0". */
    nif->output = &etharp_output;
    nif->linkoutput = nullptr;
    nif->mtu = 1500;
    nif->hwaddr_len = 6;
    nif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;
    derive_mac(nif->hwaddr);
    return ERR_OK;
}

err_t NetbridgeStm32::Impl::init_netif_full(struct netif* nif) noexcept
{
    const err_t err = init_netif(nif);
    nif->linkoutput = &linkoutput;
    return err;
}

err_t NetbridgeStm32::Impl::linkoutput(struct netif* nif, struct pbuf* p) noexcept
{
    auto* self = static_cast<Impl*>(nif != nullptr ? nif->state : nullptr);
    if (self == nullptr || p == nullptr || p->tot_len == 0u || p->tot_len > kFrameMax) {
        return ERR_BUF;
    }

    uint8_t idx = 0;
    taskENTER_CRITICAL();
    if (self->tx_used >= kTxSlots) {
        taskEXIT_CRITICAL();
        return ERR_MEM;
    }
    idx = self->tx_head;
    self->tx_head = static_cast<uint8_t>((idx + 1u) % kTxSlots);
    self->tx_used = static_cast<uint8_t>(self->tx_used + 1u);
    taskEXIT_CRITICAL();

    const u16_t copied = pbuf_copy_partial(p, self->tx_slots[idx].data, p->tot_len, 0);
    if (copied != p->tot_len) {
        taskENTER_CRITICAL();
        self->tx_head = idx;
        self->tx_used = static_cast<uint8_t>(self->tx_used - 1u);
        taskEXIT_CRITICAL();
        return ERR_BUF;
    }
    self->tx_slots[idx].len = p->tot_len;

    taskENTER_CRITICAL();
    self->tx_ready = static_cast<uint8_t>(self->tx_ready + 1u);
    taskEXIT_CRITICAL();
    return ERR_OK;
}

void NetbridgeStm32::Impl::data_sink(const uint8_t* frame, uint32_t len, void* ctx) noexcept
{
    auto* self = static_cast<Impl*>(ctx);
    if (self == nullptr || !self->netif_added || frame == nullptr || len == 0u ||
        len > kFrameMax) {
        return;
    }
    struct pbuf* const p = pbuf_alloc(PBUF_RAW, static_cast<u16_t>(len), PBUF_POOL);
    if (p == nullptr) {
        return;
    }
    if (pbuf_take(p, frame, static_cast<u16_t>(len)) != ERR_OK) {
        pbuf_free(p);
        return;
    }
    if (self->nif.input == nullptr || self->nif.input(p, &self->nif) != ERR_OK) {
        pbuf_free(p);
    }
}

void NetbridgeStm32::Impl::pump_noop(void*) noexcept {}

/* The bridge forwards its own console lines over the link. Without this drain they
 * sit in NetLink's ring, so a bench with no USB-UART on the C3 side sees a silent
 * peer: the reason the bridge stopped answering is usually on the bridge. */
void NetbridgeStm32::Impl::pump_peer_logs() noexcept
{
    char text[net::NetLink::kPeerLogTextMax + 1];
    uint8_t level = 0;
    uint32_t len = 0;
    while (link.pop_peer_log(level, text, net::NetLink::kPeerLogTextMax, len)) {
        text[len] = '\0';
        const auto lvl = level <= 1u ? hal::LogLevel::Debug
                       : level == 2u ? hal::LogLevel::Info
                       : level == 3u ? hal::LogLevel::Warn
                                     : hal::LogLevel::Error;
        hal::log_write(lvl, "c3", std::string_view{text, len});
    }
}

void NetbridgeStm32::Impl::wifi_cb(bool up, void* ctx) noexcept
{
    auto* self = static_cast<Impl*>(ctx);
    if (self == nullptr) {
        return;
    }
    if (up != self->associated) {
        hal::log_write(hal::LogLevel::Info, "net",
                       up ? "bridge associated" : "bridge association lost");
    }
    taskENTER_CRITICAL();
    self->associated = up;
    self->wifi.associated = up;
    if (up) {
        const net::NetLink::WifiUp& w = self->link.wifi_up();
        self->wifi.rssi = w.rssi;
        self->wifi.channel = w.channel;
        std::memcpy(self->wifi.bssid, w.bssid, sizeof(self->wifi.bssid));
        std::memcpy(self->wifi.sta_mac, w.sta_mac, sizeof(self->wifi.sta_mac));
        size_t i = 0;
        for (; i + 1u < sizeof(self->wifi.ssid) && w.ssid[i] != '\0'; ++i) {
            self->wifi.ssid[i] = w.ssid[i];
        }
        self->wifi.ssid[i] = '\0';
    }
    taskEXIT_CRITICAL();
    (void)tcpip_callback_wait(&wifi_state_cb, self);
}

void NetbridgeStm32::Impl::wifi_state_cb(void* ctx) noexcept
{
    auto* self = static_cast<Impl*>(ctx);
    if (self == nullptr || !self->netif_added) {
        return;
    }
    bool up = false;
    uint8_t mac[6] = {};
    taskENTER_CRITICAL();
    up = self->associated != 0;
    std::memcpy(mac, self->wifi.sta_mac, sizeof(mac));
    taskEXIT_CRITICAL();

    if (up) {
        self->lease_logged = false;
        const uint8_t or_all = static_cast<uint8_t>(mac[0] | mac[1] | mac[2] |
                                                    mac[3] | mac[4] | mac[5]);
        if (or_all != 0u && (mac[0] & 0x01u) == 0u) {
            std::memcpy(self->nif.hwaddr, mac, sizeof(mac));
        }
        netif_set_link_up(&self->nif);
        if (self->opts.start_dhcp) {
            if (self->dhcp_started) {
                dhcp_release_and_stop(&self->nif);
                self->dhcp_started = false;
            }
            self->dhcp_started = dhcp_start(&self->nif) == ERR_OK;
        }
    } else {
        if (self->dhcp_started) {
            dhcp_release_and_stop(&self->nif);
            self->dhcp_started = false;
        }
        netif_set_link_down(&self->nif);
    }
}

void NetbridgeStm32::Impl::add_netif_cb(void* ctx) noexcept
{
    auto* self = static_cast<Impl*>(ctx);
    if (self == nullptr || self->netif_added) {
        return;
    }
    ip4_addr_t any;
    IP4_ADDR(&any, 0, 0, 0, 0);
    self->previous_default = netif_default;
    if (netif_add(&self->nif, &any, &any, &any, self, &init_netif_full,
                  &tcpip_input) == nullptr) {
        return;
    }
    netif_set_up(&self->nif);
    netif_set_link_down(&self->nif);
    if (self->opts.set_default_netif) {
        netif_set_default(&self->nif);
    }
    self->netif_added = true;
}

void NetbridgeStm32::Impl::remove_netif_cb(void* ctx) noexcept
{
    auto* self = static_cast<Impl*>(ctx);
    if (self == nullptr || !self->netif_added) {
        return;
    }
    if (self->dhcp_started) {
        dhcp_release_and_stop(&self->nif);
        self->dhcp_started = false;
    }
    struct netif* const prev = self->previous_default;
    self->previous_default = nullptr;
    netif_remove(&self->nif);
    self->netif_added = false;
    if (self->opts.set_default_netif && prev != nullptr && prev != &self->nif) {
        for (struct netif* n = netif_list; n != nullptr; n = n->next) {
            if (n == prev) {
                netif_set_default(prev);
                break;
            }
        }
    }
}

void NetbridgeStm32::Impl::task_entry(void* arg) noexcept
{
    static_cast<Impl*>(arg)->run();
}

void NetbridgeStm32::Impl::drain_tx() noexcept
{
    for (;;) {
        uint8_t idx = 0;
        taskENTER_CRITICAL();
        if (tx_ready == 0u) {
            taskEXIT_CRITICAL();
            return;
        }
        idx = tx_tail;
        tx_tail = static_cast<uint8_t>((idx + 1u) % kTxSlots);
        tx_ready = static_cast<uint8_t>(tx_ready - 1u);
        tx_used = static_cast<uint8_t>(tx_used - 1u);
        taskEXIT_CRITICAL();

        const uint16_t len = tx_slots[idx].len;
        if (len > 0u && len <= kFrameMax) {
            (void)link.send_data(tx_slots[idx].data, len);
        }
        if (stop_req) {
            return;
        }
    }
}

void NetbridgeStm32::Impl::push_wifi(uint32_t now) noexcept
{
    if (!link.ready() || !cred_pending) {
        return;
    }
    char ssid[sizeof(cred_ssid)] = {};
    char pass[sizeof(cred_pass)] = {};
    bool save = false;
    bool has_creds = false;
    taskENTER_CRITICAL();
    if (cred_pending) {
        if (associated) {
            cred_pending = false;
        } else if (static_cast<int32_t>(now - wifi_retry_at) >= 0) {
            std::memcpy(ssid, cred_ssid, sizeof(ssid));
            std::memcpy(pass, cred_pass, sizeof(pass));
            save = cred_save;
            cred_pending = false;
            has_creds = true;
        }
    }
    taskEXIT_CRITICAL();
    if (!has_creds) {
        return;
    }

    const uint32_t started_at = now;
    const netlink::Status st = link.wifi_config(ssid, pass, save);
    {
        /* The call blocks this task until the peer answers, so its outcome and
         * duration are what separates "the bridge refused" from "the bridge is
         * not reading the wire at all". */
        char msg[48] = {};
        std::snprintf(msg, sizeof(msg), "wifi config -> %u in %lu ms",
                      static_cast<unsigned>(st),
                      static_cast<unsigned long>(hal::now_ms() - started_at));
        hal::log_write(st == netlink::Status::Ok ? hal::LogLevel::Info
                                                 : hal::LogLevel::Warn,
                       "net", std::string_view{msg});
    }
    if (st != netlink::Status::Ok &&
        st != netlink::Status::Unsupported &&
        st != netlink::Status::Invalid) {
        taskENTER_CRITICAL();
        cred_pending = true;
        wifi_retry_at = now + opts.wifi_retry_ms;
        taskEXIT_CRITICAL();
    }
}

void NetbridgeStm32::Impl::run() noexcept
{
    link.init(&data_sink, this, &pump_noop, this);
    link.set_wifi_cb(&wifi_cb, this);

    TickType_t delay = pdMS_TO_TICKS(opts.poll_interval_ms);
    if (delay == 0) {
        delay = 1;
    }
    while (!stop_req) {
        link.poll();
        const uint32_t now = hal::now_ms();
        link.tick(now);
        pump_peer_logs();
        if (netif_added && !lease_logged && !ip4_addr_isany_val(nif.ip_addr)) {
            /* One line per lease: on a bench with no UART this is the moment the
             * node becomes reachable, and its absence says the uplink never got
             * past the bridge. */
            lease_logged = true;
            char addr[16] = {};
            char msg[32] = {};
            std::snprintf(msg, sizeof(msg), "dhcp lease %s",
                          ip4addr_ntoa_r(&nif.ip_addr, addr, sizeof(addr)));
            hal::log_write(hal::LogLevel::Info, "net", std::string_view{msg});
        }
        drain_tx();
        ready = link.ready();
        baud = link.baud();
        /* Counters only: NetLink is owned by this task, so anything that would
         * round-trip to the peer (stats(), wifi_status()) stays out of reach here. */
        rx_frames = link.rx_frames();
        tx_frames = link.tx_frames();
        crc_errors = link.crc_errors();
        oversize = link.oversize();
        push_wifi(now);
        vTaskDelay(delay);
    }

    ready = false;
    baud = 0;
    if (exit_sem != nullptr) {
        xSemaphoreGive(exit_sem);
    }
    vTaskDelete(nullptr);
}

NetbridgeStm32::Impl* NetbridgeStm32::shared() noexcept
{
    static Impl instance;
    return &instance;
}

NetbridgeStm32::NetbridgeStm32(const NetbridgeStm32Options& opts) noexcept
{
    Impl* const s = shared();
    if (!s->claimed) {
        s->claimed = true;
        s->opts = opts;
        impl_ = s;
    }
}

NetbridgeStm32::~NetbridgeStm32() noexcept
{
    stop();
    if (impl_ != nullptr) {
        impl_->claimed = false;
        impl_ = nullptr;
    }
}

bool NetbridgeStm32::init() noexcept
{
    return impl_ != nullptr;
}

bool NetbridgeStm32::start() noexcept
{
    if (impl_ == nullptr) {
        return false;
    }
    Impl& s = *impl_;
    if (s.started) {
        return true;
    }
    if (s.opts.poll_interval_ms == 0u) {
        s.opts.poll_interval_ms = 1u;
    }
    s.stop_req = false;
    s.ready = false;
    s.baud = 0;
    s.associated = false;
    s.wifi_retry_at = 0;
    taskENTER_CRITICAL();
    s.tx_head = 0;
    s.tx_tail = 0;
    s.tx_used = 0;
    s.tx_ready = 0;
    taskEXIT_CRITICAL();

    s.exit_sem = xSemaphoreCreateBinary();
    if (s.exit_sem == nullptr) {
        return false;
    }
    if (tcpip_callback_wait(&Impl::add_netif_cb, &s) != ERR_OK || !s.netif_added) {
        vSemaphoreDelete(s.exit_sem);
        s.exit_sem = nullptr;
        return false;
    }
    const uint32_t stack_words =
        (s.opts.task_stack_bytes + sizeof(StackType_t) - 1u) / sizeof(StackType_t);
    if (xTaskCreate(&Impl::task_entry, "netbridge", stack_words, &s,
                    s.opts.task_priority, &s.task) != pdPASS) {
        s.task = nullptr;
        (void)tcpip_callback_wait(&Impl::remove_netif_cb, &s);
        vSemaphoreDelete(s.exit_sem);
        s.exit_sem = nullptr;
        return false;
    }
    s.started = true;
    return true;
}

void NetbridgeStm32::stop() noexcept
{
    if (impl_ == nullptr) {
        return;
    }
    Impl& s = *impl_;
    if (!s.started) {
        return;
    }
    s.started = false;
    s.stop_req = true;
    if (s.task != nullptr) {
        bool exited = false;
        if (s.exit_sem != nullptr) {
            exited = xSemaphoreTake(s.exit_sem, pdMS_TO_TICKS(kStopTimeoutMs)) == pdTRUE;
        }
        if (!exited) {
            vTaskDelete(s.task);
        }
        s.task = nullptr;
    }
    if (s.netif_added) {
        (void)tcpip_callback_wait(&Impl::remove_netif_cb, &s);
    }
    if (s.exit_sem != nullptr) {
        vSemaphoreDelete(s.exit_sem);
        s.exit_sem = nullptr;
    }
    s.ready = false;
    s.associated = false;
    s.baud = 0;
}

bool NetbridgeStm32::healthy() const noexcept
{
    return impl_ != nullptr && impl_->started && impl_->netif_added;
}

bool NetbridgeStm32::ready() const noexcept
{
    return impl_ != nullptr && impl_->ready;
}

bool NetbridgeStm32::associated() const noexcept
{
    return impl_ != nullptr && impl_->associated;
}

uint32_t NetbridgeStm32::baud() const noexcept
{
    return impl_ != nullptr ? impl_->baud : 0u;
}

bool NetbridgeStm32::wifi_status(NetbridgeWifiStatus& out) const noexcept
{
    if (impl_ == nullptr) {
        return false;
    }
    taskENTER_CRITICAL();
    out = impl_->wifi;
    taskEXIT_CRITICAL();
    return out.associated;
}

NetbridgeLinkStats NetbridgeStm32::link_stats() const noexcept
{
    if (impl_ == nullptr) {
        return {};
    }
    return {impl_->rx_frames, impl_->tx_frames, impl_->crc_errors, impl_->oversize};
}

bool NetbridgeStm32::set_wifi_credentials(const char* ssid, const char* pass,
                                          bool save) noexcept
{
    if (impl_ == nullptr || ssid == nullptr) {
        return false;
    }
    const size_t ssid_len = std::strlen(ssid);
    const size_t pass_len = pass != nullptr ? std::strlen(pass) : 0u;
    if (ssid_len == 0u || ssid_len >= sizeof(impl_->cred_ssid) ||
        pass_len >= sizeof(impl_->cred_pass)) {
        return false;
    }
    taskENTER_CRITICAL();
    std::memset(impl_->cred_ssid, 0, sizeof(impl_->cred_ssid));
    std::memset(impl_->cred_pass, 0, sizeof(impl_->cred_pass));
    std::memcpy(impl_->cred_ssid, ssid, ssid_len);
    if (pass_len > 0u) {
        std::memcpy(impl_->cred_pass, pass, pass_len);
    }
    impl_->cred_save = save;
    impl_->cred_pending = true;
    impl_->wifi_retry_at = 0;
    taskEXIT_CRITICAL();
    return true;
}

void NetbridgeStm32::clear_wifi_credentials() noexcept
{
    if (impl_ == nullptr) {
        return;
    }
    taskENTER_CRITICAL();
    std::memset(impl_->cred_ssid, 0, sizeof(impl_->cred_ssid));
    std::memset(impl_->cred_pass, 0, sizeof(impl_->cred_pass));
    impl_->cred_pending = false;
    impl_->cred_save = false;
    taskEXIT_CRITICAL();
}

} // namespace cogitor::app
