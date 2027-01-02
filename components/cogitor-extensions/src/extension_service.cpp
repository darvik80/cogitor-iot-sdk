#include "cogitor/extensions/extension_service.hpp"

#include <cstring>

namespace cogitor::extensions {

namespace {

constexpr const char* kDefaultFeatures[] = {"extensions", "rpc", nullptr};

bool valid_name(std::string_view name) noexcept
{
    if (name.empty() || name.size() > 15u) {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool read_string(JsonReader& rd, std::string_view key,
                 std::span<char> scratch, std::string_view& out) noexcept
{
    std::string_view raw;
    if (!rd.find(key, raw)) {
        return false;
    }
    return JsonReader::as_string(raw, scratch, out);
}

const char* state_name(bool running) noexcept
{
    return running ? "running" : "stopped";
}

} // namespace

ExtensionService::ExtensionService(iot::Session& session,
                                   const ExtensionServiceOptions& opts) noexcept
    : session_(session), opts_(opts)
{
}

ExtensionService::~ExtensionService()
{
    (void)started_;
}

Status ExtensionService::add(const ExtensionDef& def) noexcept
{
    if (count_ >= kMaxExtensions || def.name == nullptr) {
        return Status::NoMem;
    }
    const std::string_view name(def.name);
    if (!valid_name(name)) {
        return Status::InvalidArg;
    }
    if (find(name) != nullptr) {
        return Status::AlreadyExists;
    }
    entries_[count_].def = def;
    ++count_;
    return Status::Ok;
}

bool ExtensionService::start() noexcept
{
    if (started_) {
        return true;
    }
    if (session_.register_rpc("extension",
                              bind<&ExtensionService::rpc_handler>(this)) !=
        Status::Ok) {
        return false;
    }
    started_ = true;
    return true;
}

ExtensionService::Entry* ExtensionService::find(std::string_view name) noexcept
{
    for (uint8_t i = 0; i < count_; ++i) {
        if (std::string_view(entries_[i].def.name) == name) {
            return &entries_[i];
        }
    }
    return nullptr;
}

const ExtensionService::Entry* ExtensionService::find(std::string_view name) const noexcept
{
    for (uint8_t i = 0; i < count_; ++i) {
        if (std::string_view(entries_[i].def.name) == name) {
            return &entries_[i];
        }
    }
    return nullptr;
}

uint8_t ExtensionService::refs_of(const Entry& entry) const noexcept
{
    uint8_t refs = 0;
    for (uint8_t i = 0; i < count_; ++i) {
        const ExtensionDef& other = entries_[i].def;
        if (&entries_[i] == &entry || other.depends_on == nullptr) {
            continue;
        }
        if (std::strcmp(other.depends_on, entry.def.name) == 0) {
            ++refs;
        }
    }
    return refs;
}

bool ExtensionService::is_running(const Entry& entry) const noexcept
{
    return entry.def.ops.running != nullptr
               ? entry.def.ops.running(entry.def.ops.ctx)
               : true;
}

void ExtensionService::write_list_item(JsonWriter& w, const Entry& entry) const noexcept
{
    const ExtensionDef& d = entry.def;
    (void)w.begin_object();
    (void)w.key("name");
    (void)w.string(d.name);
    (void)w.key("kind");
    (void)w.string(d.kind != nullptr ? d.kind : "builtin");
    (void)w.key("role");
    (void)w.string(d.role != nullptr ? d.role : "normal");
    (void)w.key("state");
    (void)w.string(state_name(is_running(entry)));
    (void)w.key("ram");
    (void)w.u64(d.ram);
    (void)w.key("refs");
    (void)w.u64(refs_of(entry));
    (void)w.key("version");
    (void)w.string(d.version != nullptr ? d.version : "1.0.0");
    if (d.depends_on != nullptr && d.depends_on[0] != '\0') {
        (void)w.key("dependsOn");
        (void)w.string(d.depends_on);
    }
    if (d.soft_depends != nullptr) {
        (void)w.key("softDepends");
        (void)w.begin_array();
        for (const char* const* p = d.soft_depends; *p != nullptr; ++p) {
            (void)w.string(*p);
        }
        (void)w.end_array();
    }
    (void)w.end_object();
}

bool ExtensionService::write_config(const Entry& entry, JsonWriter& w) const noexcept
{
    if (entry.def.ops.write_config == nullptr) {
        return w.begin_object() && w.end_object();
    }
    return entry.def.ops.write_config(entry.def.ops.ctx, w);
}

int ExtensionService::rpc_handler(std::string_view params, JsonWriter& resp) noexcept
{
    JsonReader rd(params);
    char action_buf[16] = {};
    char name_buf[16] = {};
    char transport_buf[16] = {};
    std::string_view action;
    if (!read_string(rd, "action", std::span<char>(action_buf, sizeof(action_buf)),
                     action)) {
        return 400;
    }

    if (action == "list") {
        (void)resp.begin_object();
        (void)resp.key("extensions");
        (void)resp.begin_array();
        for (uint8_t i = 0; i < count_; ++i) {
            write_list_item(resp, entries_[i]);
        }
        (void)resp.end_array();
        (void)resp.end_object();
        return 0;
    }

    if (action == "status") {
        (void)resp.begin_object();
        (void)resp.key("apps");
        (void)resp.begin_object();
        for (uint8_t i = 0; i < count_; ++i) {
            (void)resp.key(entries_[i].def.name);
            (void)resp.string(state_name(is_running(entries_[i])));
        }
        (void)resp.end_object();
        (void)resp.end_object();
        return 0;
    }

    if (action == "transport.set") {
        std::string_view transport;
        if (!read_string(rd, "transport",
                         std::span<char>(transport_buf, sizeof(transport_buf)),
                         transport) ||
            transport.empty()) {
            return 400;
        }
        if (opts_.active_transport == nullptr || opts_.active_transport[0] == '\0' ||
            transport != opts_.active_transport) {
            return 400;
        }
        return 0;
    }

    /* The platform's dynamic-extension actions: a package store, a chunk sink and an ABI loader.
     * A builtin image has none of them, so say "cannot" rather than "no such extension" and let
     * the console report an unsupported device instead of a mistyped name. */
    if (action == "create" || action == "remove" || action.starts_with("install") ||
        action.starts_with("source")) {
        return 501;
    }

    std::string_view name;
    if (!read_string(rd, "name", std::span<char>(name_buf, sizeof(name_buf)), name)) {
        return 400;
    }
    Entry* entry = find(name);
    if (entry == nullptr) {
        return 404;
    }

    if (action == "info") {
        const ExtensionDef& d = entry->def;
        (void)resp.begin_object();
        (void)resp.key("name");
        (void)resp.string(d.name);
        (void)resp.key("kind");
        (void)resp.string(d.kind != nullptr ? d.kind : "builtin");
        (void)resp.key("role");
        (void)resp.string(d.role != nullptr ? d.role : "normal");
        (void)resp.key("state");
        (void)resp.string(state_name(is_running(*entry)));
        (void)resp.key("ram");
        (void)resp.u64(d.ram);
        (void)resp.key("refs");
        (void)resp.u64(refs_of(*entry));
        (void)resp.key("version");
        (void)resp.string(d.version != nullptr ? d.version : "1.0.0");
        if (d.depends_on != nullptr && d.depends_on[0] != '\0') {
            (void)resp.key("dependsOn");
            (void)resp.string(d.depends_on);
        }
        if (d.soft_depends != nullptr) {
            (void)resp.key("softDepends");
            (void)resp.begin_array();
            for (const char* const* p = d.soft_depends; *p != nullptr; ++p) {
                (void)resp.string(*p);
            }
            (void)resp.end_array();
        }
        (void)resp.key("manifest");
        const char* manifest = d.ops.manifest_json != nullptr
                                   ? d.ops.manifest_json(d.ops.ctx)
                                   : nullptr;
        if (!resp.raw(manifest != nullptr && manifest[0] != '\0' ? manifest : "{}")) {
            return 500;
        }
        (void)resp.key("config");
        if (!write_config(*entry, resp)) {
            return 500;
        }
        (void)resp.end_object();
        return 0;
    }

    if (action == "config-get") {
        return write_config(*entry, resp) ? 0 : 500;
    }

    if (action == "config-set") {
        std::string_view raw;
        if (!rd.find("config", raw) || JsonReader::is_null(raw)) {
            return 400;
        }
        if (raw.size() > kMaxConfigBytes) {
            return 400;
        }
        if (entry->def.ops.set_config == nullptr) {
            return 400;
        }
        const Status st = entry->def.ops.set_config(entry->def.ops.ctx, raw);
        if (st == Status::Ok) {
            return 0;
        }
        return (st == Status::InvalidArg || st == Status::ParseError ||
                st == Status::Unsupported)
                   ? 400
                   : 500;
    }

    if (action == "start") {
        if (is_running(*entry)) {
            return 0;
        }
        if (entry->def.ops.start == nullptr ||
            !entry->def.ops.start(entry->def.ops.ctx)) {
            return 500;
        }
        return 0;
    }

    if (action == "stop") {
        if (!is_running(*entry)) {
            return 0;
        }
        if (entry->def.ops.stop == nullptr ||
            !entry->def.ops.stop(entry->def.ops.ctx)) {
            return 500;
        }
        return 0;
    }

    if (action == "restart") {
        if (entry->def.ops.stop != nullptr &&
            !entry->def.ops.stop(entry->def.ops.ctx)) {
            return 500;
        }
        if (entry->def.ops.start == nullptr ||
            !entry->def.ops.start(entry->def.ops.ctx)) {
            return 500;
        }
        return 0;
    }

    return 404;
}

bool ExtensionService::report_attributes() noexcept
{
    JsonWriter w(std::span<char>(report_buf_, sizeof(report_buf_)));
    const char* const* features =
        opts_.features != nullptr ? opts_.features : kDefaultFeatures;
    bool ok = w.begin_object() &&
              w.key("features") && w.begin_array();
    for (const char* const* f = features; ok && *f != nullptr; ++f) {
        ok = w.string(*f);
    }
    ok = ok && w.end_array() &&
         w.key("transport") && w.begin_object() &&
         w.key("active") &&
         w.string(opts_.active_transport != nullptr ? opts_.active_transport : "") &&
         w.key("available") && w.begin_array();
    if (ok && opts_.available_transports != nullptr) {
        for (const char* const* t = opts_.available_transports; ok && *t != nullptr; ++t) {
            ok = w.string(*t);
        }
    } else if (ok && opts_.active_transport != nullptr && opts_.active_transport[0] != '\0') {
        ok = w.string(opts_.active_transport);
    }
    ok = ok && w.end_array() && w.end_object() &&
         w.key("apps") && w.begin_object();
    for (uint8_t i = 0; ok && i < count_; ++i) {
        const ExtensionDef& d = entries_[i].def;
        ok = w.key(d.name) && w.begin_object() &&
             w.key("kind") && w.string(d.kind != nullptr ? d.kind : "builtin") &&
             w.key("state") && w.string(state_name(is_running(entries_[i]))) &&
             w.key("version") && w.string(d.version != nullptr ? d.version : "1.0.0") &&
             w.key("ram") && w.u64(d.ram) &&
             w.end_object();
    }
    ok = ok && w.end_object() && w.end_object();
    const Result<size_t> finished = w.finish();
    if (!ok || !finished) {
        return false;
    }
    return session_.attribute_report(
               std::string_view(report_buf_, finished.value())) == Status::Ok;
}

void ExtensionService::on_online() noexcept
{
    if (session_.online()) {
        (void)report_attributes();
    }
}

void ExtensionService::on_attribute_update(std::string_view desired_json) noexcept
{
    const JsonReader rd(desired_json);
    bool matched = false;
    for (uint8_t i = 0; i < count_; ++i) {
        const ExtensionDef& d = entries_[i].def;
        std::string_view raw;
        if (d.ops.set_config == nullptr || !rd.find(d.name, raw) ||
            JsonReader::is_null(raw)) {
            continue;
        }
        matched = true;
        if (raw.size() <= kMaxConfigBytes) {
            (void)d.ops.set_config(d.ops.ctx, raw);
        }
    }
    if (!matched || !session_.online()) {
        return;
    }
    // Report every extension the desired payload touched, accepted or not: the
    // platform compares desired against reported, so a rejected write has to
    // show up as drift instead of looking converged.
    JsonWriter w(std::span<char>(report_buf_, sizeof(report_buf_)));
    bool ok = w.begin_object();
    for (uint8_t i = 0; ok && i < count_; ++i) {
        const Entry& entry = entries_[i];
        std::string_view raw;
        if (entry.def.ops.set_config == nullptr ||
            !rd.find(entry.def.name, raw) || JsonReader::is_null(raw)) {
            continue;
        }
        ok = w.key(entry.def.name) && write_config(entry, w);
    }
    ok = ok && w.end_object();
    const Result<size_t> finished = w.finish();
    if (ok && finished) {
        (void)session_.attribute_report(
            std::string_view(report_buf_, finished.value()));
    }
}

} // namespace cogitor::extensions
