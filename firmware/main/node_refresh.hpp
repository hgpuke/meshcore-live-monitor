#pragma once
#include "board.h"
#include <cstddef>

namespace meshmon { class Registry; }
namespace node_refresh {
inline constexpr const char* cache = board::flash_storage ? "/state/nodes-lpi.mnr" : "/sdcard/nodes-lpi.mnr";
inline constexpr size_t partition_bytes = board::node_partition_bytes;
bool can_grow(size_t bytes);
bool load_cache(meshmon::Registry& registry);
bool refresh(meshmon::Registry& registry);
void maintain(meshmon::Registry& registry, bool idle);
}
