#include "flash_maps.hpp"
#include "board.h"

#if CONFIG_IDF_TARGET_ESP32S3
#include "flash_map_image.hpp"
#include "map_library.hpp"
#include "memory.hpp"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "esp_vfs.h"
#include "esp_vfs_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cinttypes>
#include <fcntl.h>
#include <mutex>

namespace flash_maps {
namespace {
struct File {
    Bytes source;
    size_t cursor = 0;
};
Image image;
std::array<File, 6> files;
std::mutex files_lock;

int fail(int error) { errno = error; return -1; }

File* open_file(int fd) {
    if (fd >= 0 && size_t(fd) < files.size() && files[fd].source.data) return &files[fd];
    fail(EBADF);
    return nullptr;
}

int vfs_open(void*, const char* path, int flags, int) {
    if ((flags & (O_ACCMODE | O_CREAT | O_TRUNC)) != O_RDONLY) return fail(EROFS);
    const auto source = image.find(path[0] == '/' ? path + 1 : path);
    if (!source.data) return fail(ENOENT);
    const std::lock_guard lock(files_lock);
    for (size_t i = 0; i < files.size(); ++i) {
        if (files[i].source.data) continue;
        files[i] = {source, 0};
        return static_cast<int>(i);
    }
    return fail(EMFILE);
}

int vfs_close(void*, int fd) {
    const std::lock_guard lock(files_lock);
    auto* opened = open_file(fd);
    if (!opened) return -1;
    *opened = {};
    return 0;
}

ssize_t vfs_read(void*, int fd, void* dest, size_t length) {
    const std::lock_guard lock(files_lock);
    auto* opened = open_file(fd);
    if (!opened) return -1;
    if (opened->cursor >= opened->source.size) return 0;
    const auto count = std::min(length, opened->source.size - opened->cursor);
    std::memcpy(dest, opened->source.data + opened->cursor, count);
    opened->cursor += count;
    return count;
}

off_t vfs_seek(void*, int fd, off_t offset, int mode) {
    const std::lock_guard lock(files_lock);
    auto* opened = open_file(fd);
    if (!opened) return -1;
    int64_t next = offset;
    switch (mode) {
        case SEEK_SET: break;
        case SEEK_CUR: next += opened->cursor; break;
        case SEEK_END: next += opened->source.size; break;
        default: return fail(EINVAL);
    }
    if (next < 0 || next > INT32_MAX) return fail(EINVAL);
    opened->cursor = next;
    return next;
}

int file_stat(Bytes source, struct stat* st) {
    *st = {};
    st->st_mode = S_IFREG | 0444;
    st->st_size = source.size;
    return 0;
}

int vfs_fstat(void*, int fd, struct stat* st) {
    const std::lock_guard lock(files_lock);
    auto* opened = open_file(fd);
    return opened ? file_stat(opened->source, st) : -1;
}

int vfs_stat(void*, const char* path, struct stat* st) {
    const auto source = image.find(path[0] == '/' ? path + 1 : path);
    return source.data ? file_stat(source, st) : fail(ENOENT);
}

const esp_vfs_dir_ops_t directory{
    .stat_p = vfs_stat, .link_p = nullptr, .unlink_p = nullptr, .rename_p = nullptr,
    .opendir_p = nullptr, .readdir_p = nullptr, .readdir_r_p = nullptr, .telldir_p = nullptr,
    .seekdir_p = nullptr, .closedir_p = nullptr, .mkdir_p = nullptr, .rmdir_p = nullptr,
    .access_p = nullptr, .truncate_p = nullptr, .ftruncate_p = nullptr, .utime_p = nullptr,
};
const esp_vfs_fs_ops_t fs{
    .write_p = nullptr, .lseek_p = vfs_seek, .read_p = vfs_read,
    .pread_p = nullptr, .pwrite_p = nullptr, .open_p = vfs_open,
    .close_p = vfs_close, .fstat_p = vfs_fstat, .fcntl_p = nullptr,
    .ioctl_p = nullptr, .fsync_p = nullptr, .dir = &directory,
#ifdef CONFIG_VFS_SUPPORT_TERMIOS
    .termios = nullptr,
#endif
#ifdef CONFIG_VFS_SUPPORT_SELECT
    .select = nullptr,
#endif
};

bool valid_library() {
    map_library::Reader reader(manifest);
    if (!reader.valid() || image.find(map_library::regional).size != reader.regional_info().size ||
        image.find(map_library::license).size != reader.license_info().size) return false;
    map_library::Sheet sheet;
    while (reader.next(sheet)) {
        if (image.find(sheet.name).size != sheet.file.size) return false;
    }
    return reader.complete();
}

uint32_t crc32(uint32_t crc, const uint8_t* data, size_t size) {
    while (size) {
        const auto chunk = std::min<size_t>(size, 512 * 1024);
        crc = esp_rom_crc32_le(crc, data, chunk);
        size -= chunk;
        data += chunk;
        if (size) vTaskDelay(1);
    }
    return crc;
}
} // namespace

bool mount() {
    const auto started = esp_timer_get_time();
    const auto* partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, esp_partition_subtype_t(0x41), "maps");
    uint8_t header[header_size];
    size_t size = 0;
    if (partition && esp_partition_read(partition, 0, header, sizeof header) == ESP_OK) {
        size = image_size(header, partition->size);
    }
    if (!size) {
        ESP_LOGW(tag, "Flash map package missing or unsupported");
        return false;
    }
    const void* address;
    esp_partition_mmap_handle_t handle;
    if (esp_partition_mmap(partition, 0, size, ESP_PARTITION_MMAP_DATA, &address, &handle) != ESP_OK) {
        ESP_LOGE(tag, "Could not map flash map package");
        return false;
    }
    if (!image.open(static_cast<const uint8_t*>(address), size, crc32) ||
        !image.find(map_library::manifest).data || !image.find(map_library::regional).data ||
        !image.find(map_library::license).data ||
        esp_vfs_register_fs(root, &fs, ESP_VFS_FLAG_STATIC | ESP_VFS_FLAG_CONTEXT_PTR, nullptr) != ESP_OK) {
        image = {};
        esp_partition_munmap(handle);
        ESP_LOGE(tag, "Flash map package failed integrity check or mount");
        return false;
    }
    if (!valid_library()) {
        esp_vfs_unregister(root);
        image = {};
        esp_partition_munmap(handle);
        ESP_LOGE(tag, "Flash map manifest is invalid or incomplete");
        return false;
    }
    ESP_LOGI(tag, "Flash maps %s: %zu B, checked and mapped in %" PRId64 " ms",
             reinterpret_cast<const char*>(header) + release_offset, size, (esp_timer_get_time() - started) / 1000);
    return true;
}
} // namespace flash_maps
#else
bool flash_maps::mount() { return false; }
#endif
