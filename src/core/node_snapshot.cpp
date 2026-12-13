#include "registry.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace meshmon {
namespace {
constexpr size_t lat_at = 32, lon_at = 36, time_at = 40, role_at = 44, length_at = 45, name_at = 46;
constexpr uint8_t magic[] = {'M', 'N', 'R', '1'};
uint16_t le16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t le32(const uint8_t* p) { return uint32_t(le16(p)) | (uint32_t(le16(p + 2)) << 16); }
void put16(uint8_t* p, uint16_t value) { p[0] = value; p[1] = value >> 8; }
void put32(uint8_t* p, uint32_t value) { put16(p, value); put16(p + 2, value >> 16); }
int nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool decode(std::string_view input, NodeKey& key) {
    for (size_t i = 0; i < input.size() / 2; ++i) {
        const auto a = nibble(input[i * 2]), b = nibble(input[i * 2 + 1]);
        if (a < 0 || b < 0) return false;
        key[i] = uint8_t(a * 16 + b);
    }
    return true;
}
bool read_row(FILE* file, NodeId id, void* output, size_t length) {
    return std::fseek(file, node_header_size + (id - 1) * sizeof(NodeRecord), SEEK_SET) == 0 &&
           std::fread(output, 1, length, file) == length;
}
bool relay_candidate(const uint8_t* row) {
    const auto role = Role(row[role_at]);
    return role == Role::Unknown || role == Role::Repeater || role == Role::Room;
}
} // namespace

bool decode_node_key(std::string_view input, NodeKey& key) { return input.size() == 64 && decode(input, key); }

uint32_t node_crc(uint32_t crc, const void* data, size_t size) {
    // Reflected CRC-32, used incrementally for both files and journal entries.
    constexpr uint32_t table[] = {0, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4,
        0x4db26158, 0x5005713c, 0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0,
        0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
    const auto* p = static_cast<const uint8_t*>(data);
    crc = ~crc;
    while (size--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ table[crc & 15];
        crc = (crc >> 4) ^ table[crc & 15];
    }
    return ~crc;
}

NodeRecord merge_node(const uint8_t* old, const NodeKey& key, const Node& incoming, bool fill_missing) {
    NodeRecord result{};
    if (old) std::copy_n(old, result.size(), result.begin());
    else std::copy(key.begin(), key.end(), result.begin());
    const auto previous_time = le32(result.data() + time_at);
    if (incoming.advert_time && incoming.advert_time <= previous_time) return result;
    fill_missing |= !incoming.advert_time && previous_time;
    if (incoming.advert_time) put32(result.data() + time_at, incoming.advert_time);
    if (!incoming.name.empty() && (!fill_missing || !result[length_at])) {
        size_t length = std::min(result.size() - name_at, incoming.name.size());
        while (length < incoming.name.size() && length && (uint8_t(incoming.name[length]) & 0xc0) == 0x80) --length;
        std::fill(result.begin() + name_at, result.end(), 0);
        std::copy_n(incoming.name.begin(), length, result.begin() + name_at);
        result[length_at] = length;
    }
    if (incoming.role != Role::Unknown && (!fill_missing || !result[role_at])) result[role_at] = uint8_t(incoming.role);
    if (incoming.location && position(incoming.location->lat, incoming.location->lon) &&
        (!fill_missing || (!le32(result.data() + lat_at) && !le32(result.data() + lon_at)))) {
        put32(result.data() + lat_at, int32_t(std::llround(incoming.location->lat * 1e7)));
        put32(result.data() + lon_at, int32_t(std::llround(incoming.location->lon * 1e7)));
    }
    return result;
}

const uint8_t* NodeSnapshot::row(NodeId id) const {
    return bytes + node_header_size + (id - 1) * sizeof(NodeRecord);
}

NodeId NodeSnapshot::sorted(size_t index) const {
    return le16(bytes + node_header_size + count * sizeof(NodeRecord) + index * sizeof(NodeId));
}

std::optional<NodeSnapshot> NodeSnapshot::header(const uint8_t* bytes, size_t available) {
    if (!bytes || available < node_header_size || std::memcmp(bytes, magic, sizeof magic) ||
        le32(bytes + 60) != node_crc(0, bytes, 60)) return {};
    NodeSnapshot result{bytes, le16(bytes + 4), le32(bytes + 8), {}};
    std::copy_n(bytes + 12, result.uncertain.size(), result.uncertain.begin());
    if (result.size() > available) return {};
    return result;
}

std::optional<NodeSnapshot> NodeSnapshot::open(const uint8_t* bytes, size_t available) {
    const auto snap = header(bytes, available);
    if (!snap || node_crc(0, bytes + node_header_size, snap->size() - node_header_size) != snap->crc) return {};
    NodeId previous = 0;
    for (size_t i = 0; i < snap->count; ++i) {
        const auto id = snap->sorted(i);
        if (!id || id > snap->count) return {};
        const auto& row = snap->row(id);
        if (row[length_at] > NodeRecord{}.size() - name_at || row[role_at] > uint8_t(Role::Sensor) ||
            (previous && std::memcmp(snap->row(previous), row, NodeKey{}.size()) >= 0)) return {};
        previous = id;
    }
    return snap;
}

bool finish_node_file(FILE* file, size_t count, const std::array<uint8_t, 32>& uncertain) {
    struct Entry { uint16_t prefix; NodeId id; };
    if (count > UINT16_MAX) return false;
    auto index = std::unique_ptr<Entry[]>(new (std::nothrow) Entry[count]);
    if (!index) return false;
    if (std::fseek(file, node_header_size, SEEK_SET)) return false;
    for (size_t i = 0; i < count; ++i) {
        NodeRecord row;
        if (std::fread(row.data(), 1, row.size(), file) != row.size()) return false;
        index[i] = {uint16_t((uint16_t(row[0]) << 8) | row[1]), NodeId(i + 1)};
    }
    struct ReadFailed {};
    try {
        std::sort(index.get(), index.get() + count, [&](const Entry& a, const Entry& b) {
            if (a.prefix != b.prefix) return a.prefix < b.prefix;
            // Exact comparison is needed only within the same two-byte bucket.
            NodeKey ka, kb;
            if (!read_row(file, a.id, ka.data(), ka.size()) || !read_row(file, b.id, kb.data(), kb.size())) throw ReadFailed{};
            return ka == kb ? a.id < b.id : ka < kb;
        });
    } catch (ReadFailed&) {
        return false;
    }
    for (size_t i = 1; i < count; ++i) {
        if (index[i - 1].prefix != index[i].prefix) continue;
        NodeKey a, b;
        if (!read_row(file, index[i - 1].id, a.data(), a.size()) ||
            !read_row(file, index[i].id, b.data(), b.size()) || a == b) return false;
    }
    if (std::fseek(file, node_header_size + count * sizeof(NodeRecord), SEEK_SET)) return false;
    for (size_t i = 0; i < count; ++i) {
        uint8_t bytes[2];
        put16(bytes, index[i].id);
        if (std::fwrite(bytes, 1, sizeof bytes, file) != sizeof bytes) return false;
    }
    index.reset();
    if (std::fseek(file, node_header_size, SEEK_SET)) return false;
    uint8_t buffer[512];
    uint32_t crc = 0;
    for (size_t left = node_file_size(count) - node_header_size; left;) {
        const auto read = std::min(left, sizeof buffer);
        if (std::fread(buffer, 1, read, file) != read) return false;
        crc = node_crc(crc, buffer, read);
        left -= read;
    }
    std::array<uint8_t, node_header_size> header{};
    std::copy(std::begin(magic), std::end(magic), header.begin());
    put16(header.data() + 4, count);
    put32(header.data() + 8, crc);
    std::copy(uncertain.begin(), uncertain.end(), header.begin() + 12);
    put32(header.data() + 60, node_crc(0, header.data(), 60));
    return !std::fseek(file, 0, SEEK_SET) && std::fwrite(header.data(), 1, header.size(), file) == header.size() &&
           !std::fflush(file);
}

bool Registry::prepare(size_t count) {
    if (!fits(count)) return false;
    const auto blocks = (count + activity_block - 1) / activity_block;
    if (blocks <= activity_.size()) return true;
    const size_t growth = (blocks - activity_.size()) * activity_block * sizeof(NodeActivity);
    if (budget_ && !budget_(growth + blocks * sizeof(activity_.front()))) return false;
    const auto before = activity_.size();
    try {
        activity_.reserve(blocks);
        while (activity_.size() < blocks) {
            activity_.push_back(std::make_unique<NodeActivity[]>(activity_block));
        }
    } catch (const std::bad_alloc&) {
        activity_.resize(before);
        return false;
    }
    return true;
}

void Registry::release_unused_activity() {
    activity_.resize((count_ + activity_block - 1) / activity_block);
}

void Registry::attach(NodeSnapshot snapshot) {
    snapshot_ = snapshot;
    suspended_ = reads_blocked_ = false;
    count_ = snapshot.count;
    uncertain_ = snapshot.uncertain;
    edits_.clear();
    ++revision_;
}

bool Registry::import_binary(std::vector<uint8_t> bytes) {
    const auto incoming = NodeSnapshot::open(bytes.data(), bytes.size());
    if (!incoming || incoming->size() != bytes.size()) return false;
    if (size()) {
        // Linux combines a seed and an updated cache by full key.
        for (size_t i = 1; i <= incoming->count; ++i) {
            const auto* record = incoming->row(NodeId(i));
            NodeKey binary;
            std::copy_n(record, binary.size(), binary.begin());
            const auto id = get(binary);
            const auto* old = row(id);
            const auto time = le32(record + time_at);
            const auto old_time = advert_time(id);
            if (old_time > time) continue;
            const Node node{{}, std::string(reinterpret_cast<const char*>(record + name_at), record[length_at]),
                Role(record[role_at]), position(int32_t(le32(record + lat_at)) / 1e7, int32_t(le32(record + lon_at)) / 1e7),
                time == old_time ? 0 : time};
            const auto merged = merge_node(old, binary, node, false);
            if ((!old || !std::equal(merged.begin(), merged.end(), old)) &&
                (!fits(id ? id : count_ + 1) || !store(id ? id : NodeId(count_ + 1), merged))) return false;
        }
        for (size_t i = 0; i < uncertain_.size(); ++i) uncertain_[i] |= incoming->uncertain[i];
        return true;
    }
    if (!prepare(incoming->count)) return false;
    owned_snapshot_ = std::move(bytes);
    attach(*incoming);
    return true;
}

bool Registry::write_binary(FILE* file) const {
    const std::array<uint8_t, node_header_size> header{};
    if (std::fwrite(header.data(), 1, header.size(), file) != header.size()) return false;
    for (size_t i = 1; i <= size(); ++i) {
        const auto* record = row(NodeId(i));
        if (!record || std::fwrite(record, 1, sizeof(NodeRecord), file) != sizeof(NodeRecord)) return false;
    }
    return finish_node_file(file, size(), uncertain_);
}

const uint8_t* Registry::row(NodeId id) const {
    if (reads_blocked_ || !id || id > count_) return nullptr;
    const auto at = std::lower_bound(edits_.begin(), edits_.end(), id, [](const Edit& e, NodeId id) { return e.id < id; });
    if (at != edits_.end() && at->id == id) return at->row.data();
    return snapshot_.bytes && id <= snapshot_.count ? snapshot_.row(id) : nullptr;
}

size_t Registry::lower_bound(const NodeKey& key, size_t length) const {
    size_t lo = 0, hi = snapshot_.bytes ? snapshot_.count : 0;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (std::memcmp(snapshot_.row(snapshot_.sorted(mid)), key.data(), length) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

NodeId Registry::get(std::string_view key) const {
    NodeKey binary;
    return decode_node_key(key, binary) ? get(binary) : 0;
}

NodeId Registry::get(const NodeKey& key) const {
    if (reads_blocked_) return 0;
    const auto at = lower_bound(key, key.size());
    if (snapshot_.bytes && at < snapshot_.count) {
        const auto id = snapshot_.sorted(at);
        if (!std::memcmp(snapshot_.row(id), key.data(), key.size())) return id;
    }
    for (auto it = edits_.rbegin(); it != edits_.rend() && (!snapshot_.bytes || it->id > snapshot_.count); ++it) {
        if (!std::memcmp(it->row.data(), key.data(), key.size())) return it->id;
    }
    return 0;
}

Identity Registry::resolve(std::string_view prefix, bool relay) const {
    NodeKey binary{};
    if (prefix.empty() || prefix.size() > 6 || (prefix.size() % 2) || !decode(prefix, binary)) return {};
    if (reads_blocked_ || (uncertain_[binary[0] / 8] & (1 << (binary[0] % 8)))) {
        return {0, Match::Ambiguous};
    }
    const auto length = prefix.size() / 2;
    NodeId found = 0;
    for (size_t i = lower_bound(binary, length); snapshot_.bytes && i < snapshot_.count; ++i) {
        const auto id = snapshot_.sorted(i);
        const auto* record = row(id);
        if (std::memcmp(record, binary.data(), length)) break;
        if (relay && !relay_candidate(record)) continue;
        if (found) return {0, Match::Ambiguous};
        found = id;
    }
    for (auto it = edits_.rbegin(); it != edits_.rend() && it->id > snapshot_.count; ++it) {
        if (std::memcmp(it->row.data(), binary.data(), length) || (relay && !relay_candidate(it->row.data()))) continue;
        if (found) return {0, Match::Ambiguous};
        found = it->id;
    }
    return {found, found ? Match::Unique : Match::Unknown};
}

bool Registry::matches(NodeId id, std::string_view prefix) const {
    NodeKey binary;
    const auto* record = row(id);
    return record && !prefix.empty() && prefix.size() <= 64 && prefix.size() % 2 == 0 && decode(prefix, binary) &&
           !std::memcmp(record, binary.data(), prefix.size() / 2);
}

bool Registry::store(NodeId id, const NodeRecord& record) {
    if (!id || id > count_ + 1 || !fits(id)) return false;
    auto at = std::lower_bound(edits_.begin(), edits_.end(), id, [](const Edit& e, NodeId id) { return e.id < id; });
    if (at != edits_.end() && at->id == id) {
        at->row = record;
        at->pending = true;
    } else {
        if (edits_.size() >= edit_budget_) return false;
        if (edits_.size() == edits_.capacity()) {
            const auto capacity = std::min(edit_budget_, std::max<size_t>(4, edits_.capacity() * 2));
            if (budget_ && !budget_(capacity * sizeof(Edit))) return false;
            const auto offset = at - edits_.begin();
            try {
                edits_.reserve(capacity);
            } catch (const std::bad_alloc&) { return false; }
            at = edits_.begin() + offset;
        }
        if (!prepare(id)) return false;
        edits_.insert(at, {record, id, true});
    }
    count_ = std::max(count_, size_t(id));
    ++revision_;
    return true;
}

bool Registry::restore(NodeId id, const NodeRecord& record) {
    NodeKey key;
    std::copy_n(record.begin(), key.size(), key.begin());
    const auto existing = get(key);
    if ((existing && existing != id) || (!existing && id <= count_) ||
        record[length_at] > record.size() - name_at || record[role_at] > uint8_t(Role::Sensor)) return false;
    return store(id, record);
}

bool Registry::update(Node incoming, bool fill_missing) {
    NodeKey binary;
    if (!decode_node_key(incoming.key, binary)) return false;
    // Do not assign new IDs while a failed flash installation has detached the base.
    if (suspended_) { reject(binary[0]); return false; }
    const auto id = get(binary);
    const auto* old = row(id);
    const auto next = merge_node(old, binary, incoming, fill_missing);
    if (old && std::equal(next.begin(), next.end(), old)) return false;
    const auto target = id ? id : fits(count_ + 1) ? NodeId(count_ + 1) : NodeId(0);
    if (store(target, next)) return true;
    if (!id || role(id) != Role(next[role_at])) reject(binary[0]);
    else ++rejected_;
    return false;
}

void Registry::reject(uint8_t bucket) {
    ++rejected_;
    auto& byte = uncertain_[bucket / 8];
    const uint8_t mask = 1 << (bucket % 8);
    if (byte & mask) return;
    byte |= mask;
    ++revision_;
}

void Registry::mark_overflow() {
    uncertain_.fill(255);
    ++revision_;
}

void Registry::add_uncertainty(const std::array<uint8_t, 32>& buckets) {
    for (size_t i = 0; i < uncertain_.size(); ++i) uncertain_[i] |= buckets[i];
    ++revision_;
}

void Registry::persisted() { for (auto& edit : edits_) edit.pending = false; }

std::optional<Position> Registry::location(NodeId id) const {
    const auto* record = row(id);
    if (!record) return {};
    return position(int32_t(le32(record + lat_at)) / 1e7, int32_t(le32(record + lon_at)) / 1e7);
}

Role Registry::role(NodeId id) const {
    const auto* record = row(id);
    return record ? Role(record[role_at]) : Role::Unknown;
}

std::string_view Registry::name(NodeId id) const {
    const auto* record = row(id);
    return record ? std::string_view(reinterpret_cast<const char*>(record + name_at), record[length_at])
                  : std::string_view{};
}

uint32_t Registry::advert_time(NodeId id) const {
    const auto* record = row(id);
    return record ? le32(record + time_at) : 0;
}

std::string Registry::key(NodeId id) const {
    const auto* record = row(id);
    if (!record) return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string key(64, '0');
    for (size_t i = 0; i < 32; ++i) {
        key[i * 2] = hex[record[i] >> 4];
        key[i * 2 + 1] = hex[record[i] & 15];
    }
    return key;
}

const NodeActivity& Registry::activity(NodeId id) const {
    static const NodeActivity empty;
    if (!id || id > count_) return empty;
    return activity_[(id - 1) / activity_block][(id - 1) % activity_block];
}

void Registry::record_activity(NodeId id, uint32_t time_s, const int16_t* rssi, const int16_t* snr) {
    if (!id || id > count_) return;
    auto& state = activity_at(id);
    state.activity_s = time_s;
    if (rssi && snr && (*rssi != INT16_MIN || *snr != INT16_MIN)) {
        state.rssi = *rssi;
        state.snr = *snr;
        state.signal_s = time_s;
    }
}

void Registry::count_report(std::string_view observer) {
    const auto id = get(observer);
    if (id && activity_at(id).reports != UINT32_MAX) ++activity_at(id).reports;
}

} // namespace meshmon
