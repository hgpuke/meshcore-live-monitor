#include "node_refresh.hpp"
#include "core/registry_json.hpp"
#include "memory.hpp"
#include "sd_maintenance.hpp"

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_timer.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <type_traits>
#include <unistd.h>

namespace node_refresh {
namespace {
using namespace meshmon;
constexpr char download[] = "/sdcard/nodes-lpi.http", staged[] = "/sdcard/nodes-lpi.json.part";
constexpr size_t max_body = 256 * 1024, max_token = 1024, max_page_count = 8;
constexpr size_t supported_nodes = 144;
constexpr int64_t request_budget_us = 15'000'000;

// Bound the lexer as well as the response. A bad string or number must not
// make the JSON parser allocate an entire response as a single token.
bool bounded_tokens(FILE* file) {
    char block[512];
    size_t size = 0, token = 0;
    bool quoted = false, escaped = false;
    while (const size_t read = std::fread(block, 1, sizeof block, file)) {
        if ((size += read) > max_body) return false;
        for (size_t i = 0; i < read; ++i) {
            const char c = block[i];
            if (quoted) {
                if (++token > max_token) return false;
                if (!escaped && c == '"') { quoted = false; token = 0; }
                escaped = c == '\\' && !escaped;
            } else if (c == '"') {
                quoted = true;
                escaped = false;
                token = 0;
            } else if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == ',' ||
                       c == ':' || c == '[' || c == ']' || c == '{' || c == '}') {
                token = 0;
            } else if (++token > max_token) return false;
        }
    }
    return !std::ferror(file) && std::fseek(file, 0, SEEK_SET) == 0;
}

struct Page {
    size_t rows = 0;
    bool more = false, has_more_field = false, overflow = false;
};

// Keep only the recognised fields of the current member of the nodes array.
// This also validates the envelope, including the pagination field when used.
template<class Sink>
class Rows {
public:
    Rows(Sink& sink, size_t limit) : sink_(sink), limit_(limit) {}
    Page page;
    bool nodes = false;

    bool start_object(std::size_t) {
        if (depth_ == 0) { ++depth_; return true; }
        if (in_nodes_ && depth_ == 2) row_ = Json::object();
        else if (!ignored()) return false;
        return ++depth_ <= 16;
    }
    bool end_object() {
        if (in_nodes_ && depth_ == 3) {
            auto node = node_from_json(row_);
            for (const auto* key : {"lat", "lon"}) {
                const auto& value = field(row_, key);
                if (value.is_null()) continue;
                const auto coordinate = number_field(row_, key);
                if (!std::isfinite(coordinate) || std::abs(coordinate) > (std::string_view(key) == "lat" ? 90 : 180)) return false;
            }
            if (node.key.empty() || ++page.rows > limit_ || !sink_(std::move(node))) return false;
            row_ = nullptr;
        }
        --depth_;
        return true;
    }
    bool start_array(std::size_t) {
        if (depth_ == 1 && key_ && std::string_view(key_) == "nodes" && !nodes) {
            nodes = in_nodes_ = true;
        } else if (!ignored()) return false;
        return ++depth_ <= 16;
    }
    bool end_array() {
        if (in_nodes_ && depth_ == 2) in_nodes_ = false;
        --depth_;
        return true;
    }
    bool key(Json::string_t& text) {
        if (depth_ == 1) {
            key_ = nullptr;
            for (const auto* key : {"nodes", "has_more", "overflow"}) if (text == key) key_ = key;
        } else if (in_nodes_ && depth_ == 3) {
            key_ = nullptr;
            for (const auto* key : {"public_key", "name", "role", "lat", "lon", "advert_time"}) {
                if (text == key) key_ = key;
            }
            if (key_ && row_.contains(key_)) return false;
        }
        return true;
    }
    bool null() { return scalar(nullptr); }
    bool boolean(bool value) { return scalar(value); }
    bool number_integer(Json::number_integer_t n) { return scalar(n); }
    bool number_unsigned(Json::number_unsigned_t n) { return scalar(n); }
    bool number_float(Json::number_float_t n, const Json::string_t&) { return scalar(n); }
    bool string(Json::string_t& text) { return scalar(text); }
    bool binary(Json::binary_t&) { return false; }
    bool parse_error(std::size_t, const std::string&, const Json::exception&) { return false; }

private:
    bool ignored() const {
        if (!depth_ || (in_nodes_ && depth_ == 2)) return false;
        return !(depth_ == 1 || (in_nodes_ && depth_ == 3)) || !key_;
    }
    template<class Value>
    bool scalar(const Value& value) {
        if (ignored()) return true;
        if (depth_ == 1 && key_) {
            if constexpr (!std::is_same_v<Value, bool>) return false;
            else {
                const std::string_view key(key_);
                if (key == "has_more" && !page.has_more_field) {
                    page.more = value;
                    page.has_more_field = true;
                    return true;
                }
                if (key == "overflow" && !overflow_seen_) {
                    page.overflow = value;
                    overflow_seen_ = true;
                    return true;
                }
            }
        } else if (depth_ == 3 && in_nodes_ && key_) {
            Json item = value;
            const std::string_view key(key_);
            if (key == "public_key") {
                if (!item.is_string()) return false;
            } else if (!item.is_null()) {
                if (key == "name" || key == "role") {
                    if (!item.is_string()) return false;
                } else if (!item.is_number() && !item.is_string()) return false;
            }
            row_[key_] = std::move(item);
            return true;
        }
        return false;
    }
    Sink& sink_;
    size_t limit_, depth_ = 0;
    const char* key_ = nullptr;
    bool in_nodes_ = false, overflow_seen_ = false;
    Json row_;
};

template<class Sink>
bool scan(const char* path, size_t limit, Page& page, Sink sink) {
    FILE* file = std::fopen(path, "rb");
    if (!file) return false;
    Rows rows(sink, limit);
    const bool ok = bounded_tokens(file) && Json::sax_parse(file, &rows) && rows.nodes &&
                    rows.page.rows > 0 && !std::ferror(file);
    page = rows.page;
    std::fclose(file);
    return ok;
}

bool fetch(size_t offset, int64_t deadline) {
    char url[96];
    std::snprintf(url, sizeof url, "https://meshcore.meshat.se/api/nodes?region=LPI&limit=500&offset=%zu", offset);
    esp_http_client_config_t config{};
    config.url = url;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.disable_auto_redirect = true;
    config.timeout_ms = 3500;
    config.buffer_size = config.buffer_size_tx = 1024;
    auto client = esp_http_client_init(&config);
    if (!client) return false;
    const auto opened = esp_http_client_open(client, 0);
    const auto length = opened == ESP_OK ? esp_http_client_fetch_headers(client) : -1;
    const int status = esp_http_client_get_status_code(client);
    bool ok = length >= 0 && length <= int64_t(max_body) && status == 200;
    FILE* file = ok ? std::fopen(download, "wb") : nullptr;
    ok = file != nullptr;
    char block[1024];
    size_t bytes = 0;
    while (ok && esp_timer_get_time() < deadline) {
        const int received = esp_http_client_read(client, block, sizeof block);
        if (received == 0) break;
        ok = received > 0 && (bytes += received) <= max_body &&
             std::fwrite(block, 1, received, file) == size_t(received);
    }
    ok = ok && bytes && esp_http_client_is_complete_data_received(client);
    esp_http_client_cleanup(client);
    if (file && std::fclose(file) != 0) ok = false;
    if (!ok) ESP_LOGW(tag, "CoreScope download failed: open=%s HTTP=%d bytes=%zu", esp_err_to_name(opened), status, bytes);
    return ok;
}

bool write_row(FILE* file, const Node& node, bool first) {
    const auto row = encode_node(node);
    return (first || std::fputc(',', file) != EOF) && std::fwrite(row.data(), 1, row.size(), file) == row.size();
}

void apply(Registry& registry, Node node) {
    const auto* old = registry.get(node.key);
    if (old && old->advert_time == node.advert_time) node.advert_time = 0;
    registry.update(std::move(node));
}
} // namespace

bool load_cache(Registry& registry) {
    sd_maintenance::recover_map(cache);
    Page page;
    if (!scan(cache, registry.limit(), page, [](Node) { return true; })) return false;
    if (!scan(cache, registry.limit(), page, [&](Node node) { apply(registry, std::move(node)); return true; })) return false;
    if (page.overflow) registry.mark_overflow();
    return true;
}

bool refresh(Registry& registry) {
    static_assert(Registry::capacity >= supported_nodes);
    if (registry.limit() > supported_nodes) return false;
    const auto deadline = esp_timer_get_time() + request_budget_us;
    FILE* output = std::fopen(staged, "wb");
    if (!output) return false;
    bool ok = std::fprintf(output, "{\"overflow\":%s,\"nodes\":[", registry.overflowed() ? "true" : "false") > 0;
    std::array<uint32_t, supported_nodes> keys{};
    std::bitset<supported_nodes> present;
    size_t received = 0, added = 0;
    const auto stage = [&](Node incoming) {
        uint32_t hash = 2166136261U;
        for (const unsigned char c : incoming.key) hash = (hash ^ c) * 16777619U;
        const auto end = keys.begin() + received;
        // A duplicate or fingerprint collision aborts the refresh safely.
        if (received == registry.limit() || std::find(keys.begin(), end, hash) != end) return false;
        const auto& old_nodes = registry.nodes();
        const auto old = old_nodes.find(incoming.key);
        if (old == old_nodes.end()) {
            if (old_nodes.size() + ++added > registry.limit()) return false;
        } else {
            present.set(std::distance(old_nodes.begin(), old));
            const Node* fallback = &old->second;
            Node previous;
            if (fallback->advert_time && fallback->advert_time >= incoming.advert_time) {
                previous = std::move(incoming);
                incoming = *fallback;
                fallback = &previous;
            }
            if (incoming.name.empty()) incoming.name = fallback->name;
            if (!incoming.location) incoming.location = fallback->location;
            if (incoming.role == Role::Unknown) incoming.role = fallback->role;
        }
        keys[received] = hash;
        return write_row(output, incoming, received++ == 0);
    };
    Page page;
    for (size_t i = 0; ok && i < max_page_count; ++i) {
        ok = esp_timer_get_time() < deadline && fetch(received, deadline) &&
             scan(download, registry.limit() - received, page, stage) && page.has_more_field;
        if (!ok || !page.more) break;
        if (i + 1 == max_page_count || received == registry.limit()) ok = false;
    }
    std::remove(download);
    // Leave room for reconstruction and the MQTT handshake after adding nodes.
    // The per-node estimate includes the key, map node and both prefix indices.
    if (ok && added && heap_caps_get_free_size(internal) < 32 * 1024 + added * 512) {
        ESP_LOGW(tag, "CoreScope: insufficient heap for %zu new nodes", added);
        ok = false;
    }
    size_t index = 0;
    for (const auto& entry : registry.nodes()) {
        if (!ok) break;
        if (!present.test(index++)) ok = write_row(output, entry.second, false);
    }
    ok = ok && received && std::fputs("]}\n", output) >= 0 && std::fflush(output) == 0 && fsync(fileno(output)) == 0;
    if (std::fclose(output) != 0) ok = false;
    ok = ok && scan(staged, registry.limit(), page, [](Node) { return true; }) && sd_maintenance::commit_staged_file(cache);
    if (!ok) {
        std::remove(staged);
        ESP_LOGW(tag, "CoreScope refresh failed (HTTP, invalid list, capacity or SD); keeping cache");
        return false;
    }
    if (!scan(cache, registry.limit(), page, [&](Node node) { apply(registry, std::move(node)); return true; })) {
        ESP_LOGW(tag, "CoreScope cache saved but could not be fully read back");
        return false;
    }
    ESP_LOGI(tag, "CoreScope updated: %zu server nodes, %zu cached", received, registry.nodes().size());
    return true;
}
} // namespace node_refresh
