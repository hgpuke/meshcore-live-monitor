#pragma once
#include <cstddef>

namespace meshmon { class Registry; }
namespace node_refresh {
inline constexpr char cache[] = "/sdcard/nodes-lpi.mnr";
inline constexpr size_t partition_bytes = 320 * 1024;
bool can_grow(size_t bytes);
bool load_cache(meshmon::Registry& registry);
bool refresh(meshmon::Registry& registry);
void maintain(meshmon::Registry& registry, bool idle);
}
