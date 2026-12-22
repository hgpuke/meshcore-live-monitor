#include "history_log.hpp"

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <vector>

namespace {
struct Row { uint32_t crc, value; };
struct Platform {
    static inline unsigned errors = 0;
    static uint32_t crc32(uint32_t crc, const uint8_t* bytes, size_t size) {
        crc = ~crc;
        for (size_t i = 0; i < size; ++i) {
            crc ^= bytes[i];
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
        }
        return ~crc;
    }
    static int64_t now() { return 0; }
    static void storage_error() { ++errors; }
};
using Log = history::Log<Row, 3, Platform>;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string temporary_directory() {
    auto path = (std::filesystem::temp_directory_path() / "meshmon-history-XXXXXX").string();
    require(mkdtemp(path.data()) != nullptr, "mkdtemp failed");
    return path;
}

struct Files {
    const std::string directory = temporary_directory();
    const std::string active = directory + "/active.bin", old = directory + "/old.bin";
    ~Files() {
        std::remove(active.c_str());
        std::remove(old.c_str());
        std::remove(directory.c_str());
    }
    Log open(size_t limit = 4) const {
        Log log;
        log.start(active.c_str(), old.c_str(), limit, 3, true);
        return log;
    }
};

void expect_rows(const Log& log, const std::vector<uint32_t>& expected, bool older = false, bool valid = true) {
    std::vector<uint32_t> actual;
    auto cursor = older ? log.end() - 1 : log.begin();
    const auto ok = log.scan(cursor, older, log.end() - log.begin(), [&](uint32_t, const Row& row) {
        actual.push_back(row.value);
        return true;
    });
    require(ok == valid && actual == expected, "wrong history contents or CRC status");
}

void rotation_and_restart() {
    const Files files;
    {
        auto log = files.open();
        for (uint32_t value = 1; value <= 11; ++value) {
            require(log.push({0, value}), "could not queue row");
            if (log.batch_ready()) log.flush();
        }
        log.flush();
        require(log.rotated() && log.begin() == 5 && log.end() == 12, "rotation retained the wrong sequence range");
        require(std::filesystem::file_size(files.old) == 4 * sizeof(Row), "old segment exceeds capacity");
        require(std::filesystem::file_size(files.active) == 3 * sizeof(Row), "incorrect active segment size");
        expect_rows(log, {11, 10, 9, 8, 7, 6, 5}, true);
        require(log.push({0, 12}), "could not queue volatile row");
    }
    auto restarted = files.open();
    expect_rows(restarted, {5, 6, 7, 8, 9, 10, 11});
    require(!restarted.pending() && restarted.rotated(), "restart brought back an uncommitted row");
}

void full_queue_and_failed_rotation() {
    const Files files;
    auto log = files.open();
    for (uint32_t value = 1; value <= 3; ++value) require(log.push({0, value}), "queue filled early");
    const auto errors = Platform::errors;
    require(log.batch_ready() && !log.push({0, 4}) && Platform::errors == errors + 1, "queue accepted overflow");
    log.flush();
    require(log.push({0, 4}), "queue did not recover after flush");
    log.flush();
    std::filesystem::create_directory(files.old);
    require(log.push({0, 5}), "could not queue over segment limit");
    log.flush();
    require(log.pending() && !log.rotated() && Platform::errors == errors + 2, "failed rename lost queued data");
    require(std::filesystem::file_size(files.active) == 4 * sizeof(Row), "failed rename modified the full segment");
    std::filesystem::remove(files.old);
    log.flush();
    require(!log.pending() && log.rotated(), "rotation retry failed");
    expect_rows(log, {1, 2, 3, 4, 5});
}

// Force a short POSIX write at a known byte offset, leaving the firmware log's
// buffering, close error handling and CRC path active.
class WriteLimit {
public:
    explicit WriteLimit(rlim_t bytes) {
        require(getrlimit(RLIMIT_FSIZE, &original_) == 0, "getrlimit failed");
        struct sigaction action{};
        action.sa_handler = SIG_IGN;
        sigemptyset(&action.sa_mask);
        require(sigaction(SIGXFSZ, &action, &signal_) == 0, "sigaction failed");
        const struct rlimit limit{bytes, original_.rlim_max};
        require(setrlimit(RLIMIT_FSIZE, &limit) == 0, "setrlimit failed");
    }
    ~WriteLimit() {
        setrlimit(RLIMIT_FSIZE, &original_);
        sigaction(SIGXFSZ, &signal_, nullptr);
    }
private:
    struct rlimit original_{};
    struct sigaction signal_{};
};

void interrupted_batch(bool restart) {
    const Files files;
    auto log = files.open(8);
    require(log.push({0, 1}) && log.push({0, 2}), "could not queue initial rows");
    log.flush();
    require(log.push({0, 3}) && log.push({0, 4}), "could not queue interrupted batch");
    const auto errors = Platform::errors;
    constexpr size_t cut = 3 * sizeof(Row) + sizeof(uint32_t);
    {
        const WriteLimit limit(cut);
        log.flush();
    }
    require(log.pending() && Platform::errors == errors + 1, "short write was treated as successful");
    require(std::filesystem::file_size(files.active) == cut, "write was not interrupted at the expected offset");
    if (restart) {
        log = files.open(8);
        expect_rows(log, {1, 2, 3});
        require(log.push({0, 4}), "could not append after restart");
    }
    log.flush();
    require(!log.pending() && std::filesystem::file_size(files.active) == 4 * sizeof(Row), "retry did not replace torn row");
    expect_rows(log, {1, 2, 3, 4});
    {
        std::fstream file(files.active, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(sizeof(Row) + sizeof(uint32_t));
        file.put('\x7f');
        require(bool(file), "could not simulate CRC corruption");
    }
    expect_rows(files.open(8), {1, 3, 4}, false, false);
}
} // namespace

int main() try {
    rotation_and_restart();
    full_queue_and_failed_rotation();
    interrupted_batch(false);
    interrupted_batch(true);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
