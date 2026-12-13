#pragma once

#include "core/map.hpp"

namespace view_settings {
void load();
const meshmon::Viewport& home();
bool dark();
bool save_home(const meshmon::Viewport& view);
bool reset_home();
bool save_theme(bool dark);
}
