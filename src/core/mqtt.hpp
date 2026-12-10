#pragma once

#include <string_view>

namespace meshmon {

inline constexpr char mqtt_host[] = "mqtt.meshat.se";
inline constexpr int mqtt_port = 8883;
inline constexpr char mqtt_user[] = "msh";
inline constexpr char mqtt_password[] = "msh";
inline constexpr char mqtt_topic[] = "meshcore/LPI/#";
inline constexpr int max_mqtt_payload = 32768;

enum class Topic { Other, Packets, Status, Neighbors };

inline Topic topic_type(std::string_view topic) {
    constexpr std::string_view prefix = "meshcore/LPI/";
    if (topic.substr(0, prefix.size()) != prefix) return Topic::Other;
    const auto suffix = topic.substr(topic.rfind('/'));
    if (suffix == "/packets") return Topic::Packets;
    if (suffix == "/status") return Topic::Status;
    if (suffix == "/neighbors") return Topic::Neighbors;
    return Topic::Other;
}

} // namespace meshmon
