#include "node_refresh.hpp"
#include "core/registry_json.hpp"
#include "core/node_flash.hpp"
#include "memory.hpp"
#include "sd_maintenance.hpp"

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstring>
#include <new>
#include <cmath>
#include <cstdio>
#include <type_traits>
#include <unistd.h>

namespace node_refresh {
namespace {
using namespace meshmon;
constexpr auto download = board::flash_storage ? "/state/nodes-lpi.http" : "/sdcard/nodes-lpi.http";
constexpr auto staged = board::flash_storage ? "/state/nodes-lpi.mnr.part" : "/sdcard/nodes-lpi.mnr.part";
constexpr auto journal = board::flash_storage ? "/state/nodes-lpi.changes" : "/sdcard/nodes-lpi.changes";
constexpr char legacy[] = "/sdcard/nodes-lpi.json";

bool commit_snapshot() {
    if (board::flash_storage) return std::rename(staged, cache) == 0;
    return sd_maintenance::commit_staged_file(cache);
}
constexpr size_t max_body = 1024 * 1024, max_token = 1024;
constexpr int64_t request_budget_us = 90'000'000;
constexpr size_t heap_reserve = 36 * 1024, tls_block = 16 * 1024;
using File = std::unique_ptr<FILE, decltype(&std::fclose)>;
const esp_partition_t* partition;
const uint8_t* mapped;
bool install_pending = false, journal_blocked = false;
constexpr long journal_budget = 64 * 1024;
long journal_size = 0;
std::array<uint8_t, 32> persisted_uncertain{};
int64_t last_checkpoint_try = -30'000'000;

FILE* open_node_file(const char* path, const char* mode) {
    FILE* file = std::fopen(path, mode);
    if (file && std::setvbuf(file, nullptr, _IOFBF, 512)) {
        std::fclose(file);
        return nullptr;
    }
    return file;
}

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
    FILE* file = open_node_file(path, "rb");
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
    FILE* file = ok ? open_node_file(download, "wb") : nullptr;
    ok = file != nullptr;
    char block[512];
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

bool row_at(FILE* file, size_t id, const NodeRecord& row) {
    return !std::fseek(file, node_header_size + (id - 1) * row.size(), SEEK_SET) &&
           std::fwrite(row.data(), 1, row.size(), file) == row.size();
}

bool save_header(FILE* file, size_t count, const std::array<uint8_t, 32>& uncertain) {
    if (!can_grow(4 * count)) return false;
    const auto before = heap_caps_get_free_size(internal);
    const auto start = esp_timer_get_time();
    const auto ok = finish_node_file(file, count, uncertain) && fsync(fileno(file)) == 0;
    DIAG_LOG("Node index: %zu nodes, scratch=%zu B, free_before=%zu B, time=%lld ms",
             count, 4 * count, before, (esp_timer_get_time() - start) / 1000);
    return ok;
}

bool next_file(File& file, size_t count, const std::array<uint8_t, 32>& uncertain) {
    const bool ready = save_header(file.get(), count, uncertain);
    const bool closed = std::fclose(file.release()) == 0;
    return ready && closed && commit_snapshot();
}

void put32(uint8_t* out, uint32_t n) {
    for (size_t i = 0; i < 4; ++i) out[i] = n >> (8 * i);
}
uint32_t get32(const uint8_t* in) {
    uint32_t n = 0;
    for (size_t i = 0; i < 4; ++i) n |= uint32_t(in[i]) << (8 * i);
    return n;
}
using ChangeRecord = std::array<uint8_t, sizeof(NodeRecord) + 2 + 4>;
constexpr size_t change_payload = ChangeRecord{}.size() - 4;

bool append(FILE* file, NodeId id, const NodeRecord& row) {
    ChangeRecord entry;
    entry[0] = id;
    entry[1] = id >> 8;
    std::copy(row.begin(), row.end(), entry.begin() + 2);
    put32(entry.data() + change_payload, node_crc(0, entry.data(), change_payload));
    return std::fwrite(entry.data(), 1, entry.size(), file) == entry.size();
}

void restore_changes(Registry& registry) {
    journal_blocked = false;
    journal_size = 0;
    File file(open_node_file(journal, "r+b"), std::fclose);
    if (!file) return;
    uint8_t header[8];
    if (std::fread(header, 1, sizeof header, file.get()) != sizeof header ||
        std::memcmp(header, "MNC1", 4) || get32(header + 4) != registry.snapshot().crc) return;
    ChangeRecord entry;
    size_t read = 0;
    size_t valid_end = sizeof header;
    while (valid_end + entry.size() <= size_t(journal_budget) &&
           (read = std::fread(entry.data(), 1, entry.size(), file.get())) == entry.size()) {
        if (get32(entry.data() + change_payload) != node_crc(0, entry.data(), change_payload)) break;
        const NodeId id = uint16_t(entry[0]) | (uint16_t(entry[1]) << 8);
        if (!id) {
            std::array<uint8_t, 32> uncertain;
            std::copy_n(entry.begin() + 2, uncertain.size(), uncertain.begin());
            registry.add_uncertainty(uncertain);
        } else {
            NodeRecord row;
            std::copy_n(entry.begin() + 2, row.size(), row.begin());
            // During replay the journal is the source. Never compact a partial replay.
            if (!registry.restore(id, row)) {
                ESP_LOGW(tag, "Node journal needs more memory; keeping journal for retry");
                journal_blocked = true;
                registry.mark_overflow();
                return;
            }
        }
        valid_end += entry.size();
    }
    if (valid_end + entry.size() > size_t(journal_budget)) read = std::fgetc(file.get()) != EOF;
    if (read) {
        ESP_LOGW(tag, "Ignoring incomplete, oversized or damaged node journal tail");
        if (ftruncate(fileno(file.get()), valid_end) || fsync(fileno(file.get()))) {
            journal_blocked = true;
            return;
        }
    }
    journal_size = valid_end;
    registry.persisted();
    persisted_uncertain = registry.uncertain();
}

bool persist_changes(Registry& registry) {
    if (journal_blocked) return false;
    const auto& edits = registry.edits();
    const bool uncertainty_changed = persisted_uncertain != registry.uncertain();
    if (!uncertainty_changed && std::none_of(edits.begin(), edits.end(), [](const auto& e) { return e.pending; })) return true;
    File file(open_node_file(journal, "r+b"), std::fclose);
    uint8_t header[8];
    std::memcpy(header, "MNC1", 4);
    put32(header + 4, registry.snapshot().crc);
    uint8_t previous[8];
    if (!file || std::fread(previous, 1, sizeof previous, file.get()) != sizeof previous ||
        std::memcmp(previous, header, sizeof header)) {
        file.reset();
        file.reset(open_node_file(journal, "w+b"));
        if (!file || std::fwrite(header, 1, sizeof header, file.get()) != sizeof header) return false;
    }
    if (std::fseek(file.get(), 0, SEEK_END)) return false;
    const auto start = std::ftell(file.get());
    if (start < 0) return false;
    const auto pending = std::count_if(edits.begin(), edits.end(), [](const auto& e) { return e.pending; });
    if (start + long((pending + uncertainty_changed) * ChangeRecord{}.size()) > journal_budget) {
        journal_size = journal_budget;
        return false;
    }
    bool ok = true;
    for (const auto& edit : edits) {
        if (ok && edit.pending) ok = append(file.get(), edit.id, edit.row);
    }
    if (ok && uncertainty_changed) {
        NodeRecord record{};
        std::copy(registry.uncertain().begin(), registry.uncertain().end(), record.begin());
        ok = append(file.get(), 0, record);
    }
    if (std::fflush(file.get()) || fsync(fileno(file.get()))) ok = false;
    if (!ok) {
        ftruncate(fileno(file.get()), start);
        fsync(fileno(file.get()));
        return false;
    }
    const auto end = std::ftell(file.get());
    if (std::fclose(file.release())) return false;
    journal_size = end;
    registry.persisted();
    persisted_uncertain = registry.uncertain();
    return true;
}

bool map_partition() {
    partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, esp_partition_subtype_t(0x40), "nodes");
    if (!partition || partition->size != partition_bytes) {
        ESP_LOGE(tag, "Missing node flash partition; flash partition-table.bin as well as firmware");
        return false;
    }
    const void* address = nullptr;
    esp_partition_mmap_handle_t handle;
    if (esp_partition_mmap(partition, 0, partition->size, ESP_PARTITION_MMAP_DATA, &address, &handle) != ESP_OK) {
        ESP_LOGE(tag, "Could not map node flash partition");
        return false;
    }
    mapped = static_cast<const uint8_t*>(address);
    return true;
}

bool install(Registry& registry, FILE* file, const NodeSnapshot& source) {
    if (!partition || !mapped || !registry.prepare(source.count)) return false;
    const auto current = NodeSnapshot::open(mapped, partition->size);
    if (current && current->crc == source.crc && current->count == source.count &&
        current->uncertain == source.uncertain) {
        registry.attach(*current);
        return true;
    }
    const auto block = partition->erase_size;
    if (!can_grow(block)) return false;
    const auto started = esp_timer_get_time();
    auto buffer = std::unique_ptr<uint8_t[]>(new (std::nothrow) uint8_t[block]);
    if (!buffer) return false;
    const NodeFlash flash{block, partition->size, mapped, nullptr,
        [](void*, size_t offset, size_t size) {
            auto result = esp_partition_erase_range(partition, offset, size);
            vTaskDelay(1);
            return result == ESP_OK;
        },
        [](void*, size_t offset, const void* bytes, size_t size) {
            return esp_partition_write(partition, offset, bytes, size) == ESP_OK;
        }};
    registry.unmap();
    if (!install_node_flash(file, source, flash, buffer.get())) {
        ESP_LOGE(tag, "Node flash update incomplete; retrying from committed snapshot");
        return false;
    }
    const auto saved = NodeSnapshot::open(mapped, partition->size);
    if (!saved || saved->count != source.count || saved->crc != source.crc || saved->uncertain != source.uncertain) {
        ESP_LOGE(tag, "Node flash validation failed");
        return false;
    }
    registry.attach(*saved);
    ESP_LOGI(tag, "Node flash refreshed: %zu nodes, %zu B, %lld ms",
             saved->count, saved->size(), (esp_timer_get_time() - started) / 1000);
    return true;
}

bool install_committed(Registry& registry) {
    File file(open_node_file(cache, "rb"), std::fclose);
    const auto source = file ? check_node_file(file.get(), partition_bytes) : std::nullopt;
    if (!source || !install(registry, file.get(), *source)) {
        install_pending = true;
        registry.pause_updates();
        registry.release_unused_activity();
        return false;
    }
    install_pending = false;
    return true;
}

bool migrate(Registry& registry) {
    sd_maintenance::recover_map(legacy);
    File file(open_node_file(staged, "w+b"), std::fclose);
    if (!file) return false;
    Page page;
    if (std::fseek(file.get(), node_header_size, SEEK_SET)) return false;
    size_t count = 0;
    const auto rows = [&](Node node) {
        NodeKey key;
        if (!decode_node_key(node.key, key) || !registry.fits(count + 1)) return false;
        const auto record = merge_node(nullptr, key, node, false);
        ++count;
        return std::fwrite(record.data(), 1, record.size(), file.get()) == record.size();
    };
    const bool imported = scan(legacy, UINT16_MAX, page, rows);
    std::array<uint8_t, 32> uncertain{};
    // Legacy overflow did not identify affected prefixes.
    if (page.overflow) uncertain.fill(255);
    if (!imported || !next_file(file, count, uncertain)) {
        file.reset();
        std::remove(staged);
        return false;
    }
    ESP_LOGI(tag, "Migrated %zu nodes from %s", count, legacy);
    return true;
}
} // namespace

bool can_grow(size_t bytes) {
    const auto free = heap_caps_get_free_size(internal);
    const auto largest = heap_caps_get_largest_free_block(internal);
    // Keep this admission limit specific to register growth. Other subsystems retain their own budgets.
    return free >= heap_reserve + bytes && largest >= bytes &&
           (largest < tls_block || largest >= tls_block + bytes || free - bytes >= heap_reserve + tls_block);
}

bool load_cache(Registry& registry) try {
    if (!map_partition()) return false;
    if (!board::flash_storage) sd_maintenance::recover_map(cache);
    File file(open_node_file(cache, "rb"), std::fclose);
    const auto source = file ? check_node_file(file.get(), partition_bytes) : std::nullopt;
    if (source) {
        if (!install(registry, file.get(), *source)) {
            install_pending = true;
            registry.pause_updates();
            registry.release_unused_activity();
            return false;
        }
    } else {
        file.reset();
        const auto old = NodeSnapshot::open(mapped, partition->size);
        if (old && registry.prepare(old->count)) {
            registry.attach(*old);
            File output(open_node_file(staged, "w+b"), std::fclose);
            bool saved = output && std::fwrite(mapped, 1, old->size(), output.get()) == old->size() &&
                         !std::fflush(output.get()) && !fsync(fileno(output.get()));
            if (output) saved = !std::fclose(output.release()) && saved;
            if (saved && commit_snapshot()) {
                ESP_LOGW(tag, "Recovered missing or invalid node snapshot from flash");
            } else {
                std::remove(staged);
                ESP_LOGW(tag, "Node snapshot file unavailable; using validated flash copy");
            }
        } else if (migrate(registry)) {
            if (!install_committed(registry)) return false;
        } else {
            restore_changes(registry);
            return registry.size() != 0;
        }
    }
    file.reset();
    restore_changes(registry);
    return true;
} catch (const std::bad_alloc&) {
    ESP_LOGW(tag, "Node register loading failed: memory allocation");
    return false;
}

static bool checkpoint(Registry& registry) {
    if (!mapped) return false;
    if (install_pending || journal_blocked) return false;
    const auto now = esp_timer_get_time();
    if (now - last_checkpoint_try < 10'000'000) return false;
    last_checkpoint_try = now;
    File file(open_node_file(staged, "w+b"), std::fclose);
    if (!file || !can_grow(std::max(4 * registry.size(), size_t(partition->erase_size)))) {
        file.reset();
        std::remove(staged);
        return false;
    }
    const auto ok = registry.write_binary(file.get()) && fsync(fileno(file.get())) == 0;
    const auto closed = std::fclose(file.release()) == 0;
    if (!ok || !closed || !commit_snapshot()) {
        std::remove(staged);
        ESP_LOGW(tag, "Could not checkpoint node registry");
        return false;
    }
    if (!install_committed(registry)) return false;
    std::remove(journal);
    journal_size = 0;
    persisted_uncertain = registry.uncertain();
    return true;
}

void maintain(Registry& registry, bool idle) {
    static int64_t next_try = 0;
    static uint32_t rejected = 0;
    const auto now = esp_timer_get_time();
    if (idle && !install_pending && !journal_blocked &&
        (journal_size >= journal_budget || registry.edits().size() >= registry.edit_budget() * 3 / 4)) {
        if (checkpoint(registry)) return;
    }
    if (now < next_try) return;
    if (install_pending && !idle) return;
    next_try = now + 30'000'000;
    if (registry.rejected() != rejected) {
        rejected = registry.rejected();
        ESP_LOGW(tag, "Node registry admissions rejected=%" PRIu32 " nodes=%zu changes=%zu", rejected, registry.size(),
                 registry.edits().size());
    }
    if (install_pending) {
        const auto uncertain = registry.uncertain();
        if (install_committed(registry)) {
            restore_changes(registry);
            registry.add_uncertainty(uncertain);
        }
        return;
    }
    if (journal_blocked) {
        restore_changes(registry);
        return;
    }
    if (!persist_changes(registry)) ESP_LOGW(tag, "Could not persist node journal");
}

bool refresh(Registry& registry) {
    if (!mapped || journal_blocked) return false;
    if (install_pending) {
        const auto uncertain = registry.uncertain();
        if (!install_committed(registry)) return false;
        restore_changes(registry);
        registry.add_uncertainty(uncertain);
    }
    if (!persist_changes(registry) && journal_size < journal_budget) return false;
    try {
        const auto deadline = esp_timer_get_time() + request_budget_us;
        File output(open_node_file(staged, "w+b"), std::fclose);
        if (!output) return false;
        const auto existing = registry.size();
        bool ok = !std::fseek(output.get(), node_header_size, SEEK_SET);
        for (size_t i = 1; ok && i <= existing; ++i) {
            const auto* record = registry.row(NodeId(i));
            ok = record && std::fwrite(record, 1, sizeof(NodeRecord), output.get()) == sizeof(NodeRecord);
        }
        auto seen = std::make_unique<uint8_t[]>((existing + 7) / 8);
        size_t count = existing, received = 0;
        const auto stage = [&](Node incoming) {
            NodeKey key;
            if (!decode_node_key(incoming.key, key)) return false;
            const auto old_id = registry.get(key);
            if (old_id) {
                auto& byte = seen[(old_id - 1) / 8];
                const uint8_t bit = 1 << ((old_id - 1) % 8);
                if (byte & bit) return false;
                byte |= bit;
                if (incoming.advert_time <= registry.advert_time(old_id)) incoming.advert_time = 0;
            } else if (!registry.fits(count + 1)) {
                ESP_LOGW(tag, "CoreScope union does not fit %zu B node partition", partition_bytes);
                return false;
            }
            const auto id = old_id ? size_t(old_id) : ++count;
            ++received;
            return row_at(output.get(), id, merge_node(registry.row(old_id), key, incoming, false));
        };
        Page page;
        while (ok) {
            ok = esp_timer_get_time() < deadline && fetch(received, deadline) &&
                scan(download, 500, page, stage) && page.has_more_field;
            if (!ok || !page.more) break;
        }
        std::remove(download);
        seen.reset();
        // Allocate only after HTTPS is closed. Keep live IDs and activity across the new generation.
        ok = ok && received && registry.prepare(count) && can_grow(partition->erase_size) &&
             next_file(output, count, registry.uncertain());
        if (!ok) {
            output.reset();
            std::remove(staged);
            ESP_LOGW(tag, "CoreScope refresh rejected (HTTP, invalid list, capacity, heap or storage); keeping cache");
            registry.release_unused_activity();
            return false;
        }
        if (!install_committed(registry)) return false;
        std::remove(journal);
        journal_size = 0;
        persisted_uncertain = registry.uncertain();
        ESP_LOGI(tag, "CoreScope updated: %zu server nodes, %zu cached", received, registry.size());
        return true;
    } catch (const std::bad_alloc&) {
        std::remove(download);
        std::remove(staged);
        ESP_LOGW(tag, "CoreScope refresh allocation failed; keeping cache");
        registry.release_unused_activity();
        return false;
    }
}
} // namespace node_refresh
