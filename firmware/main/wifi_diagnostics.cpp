#include "wifi_diagnostics.hpp"

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_wifi.h"

#include <cinttypes>
#include <cstdio>

namespace live::netdiag {
namespace {
const char* reason_name(uint8_t reason) {
    switch (reason) {
#define REASON(value) case WIFI_REASON_##value: return #value
    REASON(UNSPECIFIED);
    case WIFI_REASON_AUTH_EXPIRE: return "AUTH_EXPIRE: authentication expired";
    REASON(AUTH_LEAVE);
    case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY: return "DISASSOC_DUE_TO_INACTIVITY: disassociated due to inactivity";
    REASON(ASSOC_TOOMANY);
    REASON(CLASS2_FRAME_FROM_NONAUTH_STA);
    REASON(CLASS3_FRAME_FROM_NONASSOC_STA);
    REASON(ASSOC_LEAVE);
    REASON(ASSOC_NOT_AUTHED);
    REASON(DISASSOC_PWRCAP_BAD);
    REASON(DISASSOC_SUPCHAN_BAD);
    REASON(BSS_TRANSITION_DISASSOC);
    REASON(IE_INVALID);
    REASON(MIC_FAILURE);
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: return "4WAY_HANDSHAKE_TIMEOUT: 4-way handshake timed out";
    REASON(GROUP_KEY_UPDATE_TIMEOUT);
    REASON(IE_IN_4WAY_DIFFERS);
    REASON(GROUP_CIPHER_INVALID);
    REASON(PAIRWISE_CIPHER_INVALID);
    REASON(AKMP_INVALID);
    REASON(UNSUPP_RSN_IE_VERSION);
    REASON(INVALID_RSN_IE_CAP);
    REASON(802_1X_AUTH_FAILED);
    REASON(CIPHER_SUITE_REJECTED);
    REASON(TDLS_PEER_UNREACHABLE);
    REASON(TDLS_UNSPECIFIED);
    REASON(SSP_REQUESTED_DISASSOC);
    REASON(NO_SSP_ROAMING_AGREEMENT);
    REASON(BAD_CIPHER_OR_AKM);
    REASON(NOT_AUTHORIZED_THIS_LOCATION);
    REASON(SERVICE_CHANGE_PERCLUDES_TS);
    REASON(UNSPECIFIED_QOS);
    REASON(NOT_ENOUGH_BANDWIDTH);
    REASON(MISSING_ACKS);
    REASON(EXCEEDED_TXOP);
    REASON(STA_LEAVING);
    REASON(END_BA);
    REASON(UNKNOWN_BA);
    REASON(TIMEOUT);
    REASON(PEER_INITIATED);
    REASON(AP_INITIATED);
    REASON(INVALID_FT_ACTION_FRAME_COUNT);
    REASON(INVALID_PMKID);
    REASON(INVALID_MDE);
    REASON(INVALID_FTE);
    REASON(TRANSMISSION_LINK_ESTABLISH_FAILED);
    REASON(ALTERATIVE_CHANNEL_OCCUPIED);
    case WIFI_REASON_BEACON_TIMEOUT: return "BEACON_TIMEOUT: no beacon received in time";
    case WIFI_REASON_NO_AP_FOUND: return "NO_AP_FOUND: no access point found";
    case WIFI_REASON_AUTH_FAIL: return "AUTH_FAIL: authentication failed";
    case WIFI_REASON_ASSOC_FAIL: return "ASSOC_FAIL: association failed";
    case WIFI_REASON_HANDSHAKE_TIMEOUT: return "HANDSHAKE_TIMEOUT: handshake timed out";
    REASON(CONNECTION_FAIL);
    REASON(AP_TSF_RESET);
    REASON(ROAMING);
    REASON(ASSOC_COMEBACK_TIME_TOO_LONG);
    REASON(SA_QUERY_TIMEOUT);
    REASON(NO_AP_FOUND_W_COMPATIBLE_SECURITY);
    REASON(NO_AP_FOUND_IN_AUTHMODE_THRESHOLD);
    REASON(NO_AP_FOUND_IN_RSSI_THRESHOLD);
#undef REASON
    default: return "UNKNOWN";
    }
}

const char* auth_name(wifi_auth_mode_t mode) {
    switch (mode) {
    case WIFI_AUTH_OPEN: return "OPEN";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA-PSK";
    case WIFI_AUTH_WPA2_PSK: return "WPA2-PSK";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2-PSK";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Enterprise";
    case WIFI_AUTH_WPA3_PSK: return "WPA3-PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3-PSK";
    case WIFI_AUTH_WAPI_PSK: return "WAPI-PSK";
    case WIFI_AUTH_OWE: return "OWE";
    case WIFI_AUTH_WPA3_ENT_192: return "WPA3-Enterprise-192";
    case WIFI_AUTH_DPP: return "DPP";
    case WIFI_AUTH_WPA3_ENTERPRISE: return "WPA3-Enterprise";
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE: return "WPA2/WPA3-Enterprise";
    case WIFI_AUTH_WPA_ENTERPRISE: return "WPA-Enterprise";
    default: return "UNKNOWN";
    }
}

const char* ps_name(wifi_ps_type_t mode) {
    switch (mode) {
    case WIFI_PS_NONE: return "NONE";
    case WIFI_PS_MIN_MODEM: return "MIN_MODEM";
    case WIFI_PS_MAX_MODEM: return "MAX_MODEM";
    default: return "UNKNOWN";
    }
}

void wifi_event(int32_t id, const void* data, uint32_t attempt) {
    switch (id) {
    case WIFI_EVENT_STA_START:
        ESP_LOGI(tag, "WiFi STA_START");
        break;
    case WIFI_EVENT_STA_STOP:
        ESP_LOGI(tag, "WiFi STA_STOP");
        break;
    case WIFI_EVENT_STA_CONNECTED: {
        const auto& ap = *static_cast<const wifi_event_sta_connected_t*>(data);
        ESP_LOGI(tag, "WiFi STA_CONNECTED attempt=%" PRIu32 " bssid=" MACSTR " channel=%u auth=%s(%d)",
                 attempt, MAC2STR(ap.bssid), ap.channel, auth_name(ap.authmode), ap.authmode);
        break;
    }
    case WIFI_EVENT_STA_DISCONNECTED: {
        const auto& lost = *static_cast<const wifi_event_sta_disconnected_t*>(data);
        ESP_LOGI(tag, "WiFi STA_DISCONNECTED attempt=%" PRIu32 " reason=%u(%s) bssid=" MACSTR " rssi=%d dBm",
                 attempt, lost.reason, reason_name(lost.reason), MAC2STR(lost.bssid), lost.rssi);
        break;
    }
    case WIFI_EVENT_STA_AUTHMODE_CHANGE: {
        const auto& auth = *static_cast<const wifi_event_sta_authmode_change_t*>(data);
        ESP_LOGI(tag, "WiFi STA_AUTHMODE_CHANGE %s(%d) -> %s(%d)",
                 auth_name(auth.old_mode), auth.old_mode, auth_name(auth.new_mode), auth.new_mode);
        break;
    }
    case WIFI_EVENT_STA_BSS_RSSI_LOW:
        ESP_LOGI(tag, "WiFi STA_BSS_RSSI_LOW rssi=%" PRId32 " dBm",
                 static_cast<const wifi_event_bss_rssi_low_t*>(data)->rssi);
        break;
    case WIFI_EVENT_STA_BEACON_TIMEOUT:
        ESP_LOGI(tag, "WiFi STA_BEACON_TIMEOUT attempt=%" PRIu32, attempt);
        break;
    case WIFI_EVENT_STA_BEACON_OFFSET_UNSTABLE:
        ESP_LOGI(tag, "WiFi STA_BEACON_OFFSET_UNSTABLE attempt=%" PRIu32, attempt);
        break;
    case WIFI_EVENT_HOME_CHANNEL_CHANGE: {
        const auto& channel = *static_cast<const wifi_event_home_channel_change_t*>(data);
        ESP_LOGI(tag, "WiFi HOME_CHANNEL_CHANGE primary=%u -> %u secondary=%d -> %d",
                 channel.old_chan, channel.new_chan, channel.old_snd, channel.new_snd);
        break;
    }
    default: break;
    }
}
} // namespace

void event(esp_netif_t* station, esp_event_base_t base, int32_t id, const void* data, uint32_t attempt) {
    if (base == WIFI_EVENT) { wifi_event(id, data, attempt); return; }
    switch (id) {
    case IP_EVENT_STA_GOT_IP: {
        const auto& got = *static_cast<const ip_event_got_ip_t*>(data);
        if (got.esp_netif != station) break;
        const auto& ip = got.ip_info;
        ESP_LOGI(tag, "IP STA_GOT_IP attempt=%" PRIu32 " changed=%d ip=" IPSTR " mask=" IPSTR " gw=" IPSTR,
                 attempt, got.ip_changed, IP2STR(&ip.ip), IP2STR(&ip.netmask), IP2STR(&ip.gw));
        break;
    }
    case IP_EVENT_STA_LOST_IP:
        ESP_LOGI(tag, "IP STA_LOST_IP attempt=%" PRIu32, attempt);
        break;
    case IP_EVENT_NETIF_UP:
    case IP_EVENT_NETIF_DOWN:
        if (static_cast<const ip_event_netif_status_t*>(data)->esp_netif == station)
            ESP_LOGI(tag, "IP %s attempt=%" PRIu32,
                     id == IP_EVENT_NETIF_UP ? "NETIF_UP" : "NETIF_DOWN", attempt);
        break;
#if CONFIG_LWIP_IPV6
    case IP_EVENT_GOT_IP6: {
        const auto& got = *static_cast<const ip_event_got_ip6_t*>(data);
        if (got.esp_netif != station) break;
        ESP_LOGI(tag, "IP GOT_IP6 attempt=%" PRIu32 " ip=" IPV6STR, attempt, IPV62STR(got.ip6_info.ip));
        break;
    }
#endif
    default: break;
    }
}

void sample(esp_netif_t* station, const char* cause, uint32_t attempt) {
    wifi_ap_record_t ap;
    wifi_ps_type_t ps;
    esp_netif_ip_info_t ip{};
    const auto ap_result = esp_wifi_sta_get_ap_info(&ap);
    const auto ps_result = esp_wifi_get_ps(&ps);
    const auto ip_result = esp_netif_get_ip_info(station, &ip);
    ESP_LOGI(tag, "%s attempt=%" PRIu32 " netif_up=%d ip_result=%s ip=" IPSTR " mask=" IPSTR " gw=" IPSTR
             " ps=%s ap_info=%s", cause, attempt, esp_netif_is_netif_up(station), esp_err_to_name(ip_result),
             IP2STR(&ip.ip), IP2STR(&ip.netmask), IP2STR(&ip.gw),
             ps_result == ESP_OK ? ps_name(ps) : esp_err_to_name(ps_result), esp_err_to_name(ap_result));
    if (ap_result == ESP_OK)
        ESP_LOGI(tag, "%s attempt=%" PRIu32 " bssid=" MACSTR " channel=%u rssi=%d dBm auth=%s(%d)",
                 cause, attempt, MAC2STR(ap.bssid), ap.primary, ap.rssi, auth_name(ap.authmode), ap.authmode);
}

void dns(esp_netif_t* station) {
    char addresses[ESP_NETIF_DNS_MAX][48]{};
    for (int i = 0; i < ESP_NETIF_DNS_MAX; ++i) {
        esp_netif_dns_info_t dns{};
        const auto result = esp_netif_get_dns_info(station, static_cast<esp_netif_dns_type_t>(i), &dns);
        if (result != ESP_OK) std::snprintf(addresses[i], sizeof addresses[i], "%s", esp_err_to_name(result));
        else if (dns.ip.type == ESP_IPADDR_TYPE_V6)
            std::snprintf(addresses[i], sizeof addresses[i], IPV6STR, IPV62STR(dns.ip.u_addr.ip6));
        else
            std::snprintf(addresses[i], sizeof addresses[i], IPSTR, IP2STR(&dns.ip.u_addr.ip4));
    }
    ESP_LOGI(tag, "DNS main=%s backup=%s fallback=%s",
             addresses[ESP_NETIF_DNS_MAIN], addresses[ESP_NETIF_DNS_BACKUP], addresses[ESP_NETIF_DNS_FALLBACK]);
}
} // namespace live::netdiag
