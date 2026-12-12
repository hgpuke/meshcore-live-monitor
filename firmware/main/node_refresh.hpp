#pragma once

namespace meshmon { class Registry; }
namespace node_refresh {
inline constexpr char cache[] = "/sdcard/nodes-lpi.json";
bool load_cache(meshmon::Registry& registry);
bool refresh(meshmon::Registry& registry);
}
