#include "sd_maintenance.hpp"
#include "core/json_fields.hpp"
#include "memory.hpp"

#include "esp_http_server.h"
#include "esp_timer.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <dirent.h>
#include <fstream>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace sd_maintenance {
namespace {
constexpr char root[] = "/sdcard";
constexpr char maps[] = "/sdcard/maps";
constexpr size_t path_capacity = 88;
constexpr size_t block_size = 1024;
constexpr size_t map_limit = 512 * 1024;
constexpr size_t manifest_limit = 16 * 1024;
constexpr size_t license_limit = 32 * 1024;

httpd_handle_t server = nullptr;
std::atomic<bool> accepting{false}, replaced_map{false};

enum class File { Denied, Map, Manifest, License };

File file_type(std::string_view path) {
    const bool in_maps = path.substr(0, 5) == "maps/";
    const auto name = in_maps ? path.substr(5) : path;
    if (name == "manifest.json") return File::Manifest;
    if (name == "MAP-LICENSE.txt" || name == "LICENSE.txt" || name == "ATTRIBUTION.txt") return File::License;
    if (name == "lpi.lpm") return File::Map;
    if (!in_maps || name.size() < 5 || name.size() > 56 || name.substr(name.size() - 4) != ".lpm") {
        return File::Denied;
    }
    const auto stem = name.substr(0, name.size() - 4);
    return std::all_of(stem.begin(), stem.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_' || c == '-';
    }) ? File::Map : File::Denied;
}

bool active_map(std::string_view path) { return path == regional_map || path == maps_regional_map; }

esp_err_t fail(httpd_req_t* request, const char* status, const char* message) {
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "text/plain");
    httpd_resp_sendstr(request, message);
    return ESP_FAIL; // Close the socket, including any unread upload bytes.
}

bool recover_file(const char* path, const char* backup) {
    struct stat info{};
    if (stat(path, &info) == 0) return S_ISREG(info.st_mode);
    if (errno != ENOENT) return false;
    if (stat(backup, &info) == 0) return S_ISREG(info.st_mode) && std::rename(backup, path) == 0;
    return errno == ENOENT;
}

bool replace(const char* path, const char* temp, const char* backup) {
    if (!recover_file(path, backup)) return false;
    if (std::remove(backup) != 0 && errno != ENOENT) return false;
    const bool backed_up = std::rename(path, backup) == 0;
    if (!backed_up && errno != ENOENT) return false;
    if (std::rename(temp, path) != 0) {
        if (backed_up && std::rename(backup, path) != 0) {
            ESP_LOGE(tag, "SD rollback failed; original kept at %s", backup);
        }
        return false;
    }
    if (backed_up && std::remove(backup) != 0) ESP_LOGW(tag, "SD backup remains at %s", backup);
    return true;
}

bool valid_file(File type, const char* path, const char* temp) {
    if (type == File::License) return true;
    std::ifstream file(temp, std::ios::binary);
    if (!file) return false;
    if (type == File::Manifest) return meshmon::Json::accept(file);
    meshmon::MapData::Size size{};
    return meshmon::MapData::validate(file, size) && (!active_map(path) || map_fits(size));
}

constexpr char page_start[] = R"HTML(<!doctype html><html lang="sv"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MeshCore SD</title>
<style>body{font:16px system-ui;max-width:38em;margin:2em auto;padding:0 1em}li{margin:.25em 0}</style>
<h1>SD-kort</h1><p>Välj en LPM2-karta, manifest.json eller en kartlicens.</p>
<form id="upload"><label>Plats <select id="dir"><option value="">SD-roten</option>
<option value="maps/">maps/</option></select></label>
<input id="file" type="file" required><button>Ladda upp</button></form>
<p id="status" role="status"></p><h2>Kartfiler</h2><ul>)HTML";

constexpr char page_end[] = R"HTML(</ul><script>
const form = document.querySelector('#upload');
const status = document.querySelector('#status');
form.addEventListener('submit', async event => {
  event.preventDefault();
  const file = document.querySelector('#file').files[0];
  const dir = document.querySelector('#dir').value;
  const button = form.querySelector('button');
  button.disabled = true;
  status.textContent = 'Laddar upp…';
  try {
    const response = await fetch('/upload?path=' + dir + encodeURIComponent(file.name),
      {method:'POST', headers:{'X-Map-Upload':'1'}, body:file});
    status.textContent = await response.text();
    if (response.ok) setTimeout(() => location.reload(), 700);
  } catch {
    status.textContent = 'Överföringen avbröts.';
  } finally {
    button.disabled = false;
  }
});
</script></html>)HTML";

esp_err_t list_files(httpd_req_t* request, const char* directory, const char* prefix) {
    auto* dir = opendir(directory);
    if (!dir) return ESP_OK;
    esp_err_t result = ESP_OK;
    while (accepting && result == ESP_OK) {
        const auto* entry = readdir(dir);
        if (!entry) break;
        char relative[64];
        const int length = std::snprintf(relative, sizeof relative, "%s%s", prefix, entry->d_name);
        if (length < 0 || size_t(length) >= sizeof relative || file_type(relative) == File::Denied) continue;
        char path[path_capacity];
        std::snprintf(path, sizeof path, "%s/%s", root, relative);
        struct stat info{};
        if (stat(path, &info) != 0 || !S_ISREG(info.st_mode)) continue;
        char line[128];
        std::snprintf(line, sizeof line, "<li>%s (%ld B)</li>", relative, static_cast<long>(info.st_size));
        result = httpd_resp_sendstr_chunk(request, line);
    }
    closedir(dir);
    return result;
}

esp_err_t list_page(httpd_req_t* request) {
    if (!accepting) return ESP_FAIL;
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Frame-Options", "DENY");
    if (httpd_resp_sendstr_chunk(request, page_start) != ESP_OK ||
        list_files(request, root, "") != ESP_OK || list_files(request, maps, "maps/") != ESP_OK ||
        httpd_resp_sendstr_chunk(request, page_end) != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(request, nullptr, 0);
}

esp_err_t upload(httpd_req_t* request) {
    if (!accepting) return ESP_FAIL;
    char header[4];
    // Browsers require a CORS preflight to send this header from another origin.
    if (httpd_req_get_hdr_value_str(request, "X-Map-Upload", header, sizeof header) != ESP_OK ||
        std::string_view(header) != "1") {
        return fail(request, "403 Forbidden", "Anvand underhallssidan.");
    }
    char query[72];
    if (httpd_req_get_url_query_str(request, query, sizeof query) != ESP_OK ||
        std::string_view(query).substr(0, 5) != "path=") {
        return fail(request, "400 Bad Request", "Ogiltig filsokvag.");
    }
    const std::string_view relative(query + 5);
    const auto type = file_type(relative);
    if (type == File::Denied) return fail(request, "403 Forbidden", "Filtypen eller filsokvagen ar inte tillaten.");
    const auto limit = type == File::Map ? map_limit : type == File::Manifest ? manifest_limit : license_limit;
    if (!request->content_len || request->content_len > limit) {
        return fail(request, "413 Payload Too Large", "Ogiltig filstorlek.");
    }
    if (relative.substr(0, 5) == "maps/" && mkdir(maps, 0755) != 0 && errno != EEXIST) {
        return fail(request, "500 Internal Server Error", "Kunde inte skapa maps/.");
    }

    char path[path_capacity], temp[path_capacity + 5], backup[path_capacity + 5];
    std::snprintf(path, sizeof path, "%s/%s", root, query + 5);
    std::snprintf(temp, sizeof temp, "%s.part", path);
    std::snprintf(backup, sizeof backup, "%s.bak", path);
    FILE* file = std::fopen(temp, "wb");
    if (!file) return fail(request, "500 Internal Server Error", "Kunde inte skriva till SD-kortet.");

    static char block[block_size]; // esp_http_server dispatches URI handlers serially.
    size_t left = request->content_len;
    bool stored = true;
    const auto deadline = esp_timer_get_time() + 120'000'000;
    while (left && accepting && esp_timer_get_time() < deadline) {
        const int got = httpd_req_recv(request, block, std::min(left, sizeof block));
        if (got <= 0) break;
        if (std::fwrite(block, 1, static_cast<size_t>(got), file) != static_cast<size_t>(got)) {
            stored = false;
            break;
        }
        left -= got;
    }
    if (!left && (std::fflush(file) != 0 || fsync(fileno(file)) != 0)) stored = false;
    if (std::fclose(file) != 0) stored = false;
    if (left || !stored || !accepting) {
        std::remove(temp);
        return stored ? fail(request, "408 Request Timeout", "Ofullstandig overforing.")
                      : fail(request, "500 Internal Server Error", "Fel vid skrivning till SD-kortet.");
    }

    if (!valid_file(type, path, temp)) {
        std::remove(temp);
        return fail(request, "400 Bad Request", "Filen ar ogiltig eller kartan ryms inte i minnet.");
    }
    if (!accepting || !replace(path, temp, backup)) {
        std::remove(temp);
        return fail(request, "500 Internal Server Error", "Kunde inte ersatta filen.");
    }
    if (type == File::Map || type == File::Manifest) replaced_map = true;
    ESP_LOGI(tag, "SD uploaded %s (%zu B)", path, request->content_len);
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(request, "Filen sparades.");
}
} // namespace

bool map_fits(const meshmon::MapData::Size& size) {
    constexpr auto caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    // Worst case for the input geometry, the index build and unique projected vertices.
    const size_t total = size.point_refs * 18 + size.places * 128 + 12 * 1024;
    const size_t largest = size.point_refs * 8 + 512;
    return heap_caps_get_free_size(caps) >= total && heap_caps_get_largest_free_block(caps) >= largest;
}

void recover_map(const char* path) {
    char backup[path_capacity + 5];
    std::snprintf(backup, sizeof backup, "%s.bak", path);
    recover_file(path, backup);
}

bool start() {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 6144;
    config.max_open_sockets = 2;
    config.recv_wait_timeout = 2;
    config.send_wait_timeout = 2;
    config.lru_purge_enable = true;
    if (httpd_start(&server, &config) != ESP_OK) return false;
    httpd_uri_t page{};
    page.uri = "/";
    page.method = HTTP_GET;
    page.handler = list_page;
    httpd_uri_t form{};
    form.uri = "/upload";
    form.method = HTTP_POST;
    form.handler = upload;
    if (httpd_register_uri_handler(server, &page) != ESP_OK ||
        httpd_register_uri_handler(server, &form) != ESP_OK) {
        if (httpd_stop(server) == ESP_OK) server = nullptr;
        return false;
    }
    replaced_map = false;
    accepting = true;
    return true;
}

bool stop(bool& map_changed) {
    accepting = false;
    if (server) {
        // Join the request task before the app reads the SD card again.
        const auto result = httpd_stop(server);
        if (result != ESP_OK) {
            ESP_LOGE(tag, "SD HTTP stop: %s", esp_err_to_name(result));
            return false;
        }
        server = nullptr;
    }
    map_changed = replaced_map.exchange(false);
    return true;
}

} // namespace sd_maintenance
