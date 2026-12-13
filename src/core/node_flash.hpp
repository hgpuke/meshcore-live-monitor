#pragma once

#include "registry.hpp"

namespace meshmon {

std::optional<NodeSnapshot> check_node_file(FILE* file, size_t capacity);

struct NodeFlash {
    size_t sector_size;
    size_t capacity;
    const uint8_t* existing;
    void* device;
    bool (*erase)(void*, size_t offset, size_t size);
    bool (*write)(void*, size_t offset, const void* data, size_t size);
};

// Caller provides an aligned sector buffer. The SD file must already be durable.
bool install_node_flash(FILE* file, const NodeSnapshot& source, const NodeFlash& flash, uint8_t* sector);

} // namespace meshmon
