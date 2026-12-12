#pragma once

#include "core/monitor_stats.hpp"
#include "core/traffic.hpp"
#include "live.hpp"
#include <lvgl.h>

namespace monitor_ui {
enum class View { Map, Chat, Packets, Stats, Config };
using Select = void (*)(View);
void navigation(lv_obj_t* parent, View active, Select select);
void open(lv_obj_t* parent, View active);
void close();
void refresh_latest_chat();
void update(int64_t now_ms, const meshmon::Registry& registry, meshmon::MonitorStats& summary,
            const meshmon::TrafficStats& traffic, live::Status status, uint32_t presentation_drops);
}
