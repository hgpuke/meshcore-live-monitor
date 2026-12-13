#pragma once

#include "registry.hpp"
#include "json_fields.hpp"

namespace meshmon {
Node node_from_json(const Json& row);
std::string encode_node(const Node& node);
}
