#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/json.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/iot/session.hpp"

namespace cogitor::extensions {

struct ExtensionOps {
    void* ctx = nullptr;
    const char* (*manifest_json)(void* ctx) noexcept = nullptr;
    bool (*write_config)(void* ctx, JsonWriter& out) noexcept = nullptr;
    Status (*set_config)(void* ctx, std::string_view config_json) noexcept = nullptr;
    bool (*start)(void* ctx) noexcept = nullptr;
    bool (*stop)(void* ctx) noexcept = nullptr;
    bool (*running)(void* ctx) noexcept = nullptr;
};

struct ExtensionDef {
    const char* name = nullptr;
    const char* kind = "builtin";
    const char* role = "normal";
    const char* version = "1.0.0";
    const char* depends_on = nullptr;
    const char* const* soft_depends = nullptr;
    uint32_t ram = 0;
    ExtensionOps ops{};
};

struct ExtensionServiceOptions {
    const char* active_transport = "";
    const char* const* available_transports = nullptr;
    const char* const* features = nullptr;
};

/// Platform "extensions" (former applets) RPC contract over an IoT session.
class ExtensionService {
public:
    static constexpr size_t kMaxExtensions = 8;
    static constexpr size_t kMaxConfigBytes = 2048;
    /// A truncated attribute report is dropped whole, which reads as "no extensions on this
    /// device", so the buffer is sized for kMaxExtensions full cards, not for the usual two.
    static constexpr size_t kReportBufSize = 2048;

    explicit ExtensionService(iot::Session& session,
                              const ExtensionServiceOptions& opts = {}) noexcept;
    ~ExtensionService();

    ExtensionService(const ExtensionService&) = delete;
    ExtensionService& operator=(const ExtensionService&) = delete;

    Status add(const ExtensionDef& def) noexcept;
    bool start() noexcept;
    bool started() const noexcept { return started_; }
    size_t count() const noexcept { return count_; }

    /// Reports features/transport/apps attributes; wire to Session::on_online.
    bool report_attributes() noexcept;
    void on_online() noexcept;

    /// Applies the desired attributes whose keys name an extension that accepts
    /// a configuration, using the same path as the `config-set` RPC, then
    /// reports the resulting configurations back. Other keys are left to their
    /// owners; wire to Session::on_attribute_update.
    void on_attribute_update(std::string_view desired_json) noexcept;

private:
    struct Entry {
        ExtensionDef def{};
    };

    Entry* find(std::string_view name) noexcept;
    const Entry* find(std::string_view name) const noexcept;
    uint8_t refs_of(const Entry& entry) const noexcept;
    bool is_running(const Entry& entry) const noexcept;
    void write_card_fields(JsonWriter& w, const Entry& entry) const noexcept;
    void write_list_item(JsonWriter& w, const Entry& entry) const noexcept;
    bool write_config(const Entry& entry, JsonWriter& w) const noexcept;

    int rpc_handler(std::string_view params, JsonWriter& resp) noexcept;

    iot::Session& session_;
    ExtensionServiceOptions opts_{};
    Entry entries_[kMaxExtensions]{};
    uint8_t count_ = 0;
    bool started_ = false;
    char report_buf_[kReportBufSize]{};
};

} // namespace cogitor::extensions
