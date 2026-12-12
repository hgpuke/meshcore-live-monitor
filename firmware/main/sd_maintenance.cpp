#include "sd_maintenance.hpp"
#include "core/json_fields.hpp"
#include "map_library.hpp"
#include "memory.hpp"
#include "strip_map.hpp"

#include "esp_http_server.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <dirent.h>
#include <fstream>
#include <new>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace sd_maintenance {
namespace {
constexpr char root[] = "/sdcard";
constexpr char maps[] = "/sdcard/maps";
constexpr size_t path_capacity = 96;
constexpr size_t block_size = 1024;
// esp_http_server dispatches URI handlers serially.
char io_block[block_size];
constexpr size_t map_limit = 512 * 1024;
constexpr size_t manifest_limit = 16 * 1024;
constexpr size_t license_limit = 32 * 1024;

httpd_handle_t server = nullptr;
std::atomic<bool> accepting{false}, replaced_map{false};

enum class File { Denied, Map, Manifest, License, Library };

char package_slot(std::string_view path) {
    if (path.size() > 7 && path.substr(0, 5) == "maps/" && path[6] == '/' &&
        (path[5] == 'a' || path[5] == 'b')) return path[5];
    return '\0';
}

File file_type(std::string_view path) {
    if (package_slot(path)) {
        const auto name = path.substr(7);
        if (name == map_library::manifest) return File::Library;
        if (name == map_library::license) return File::License;
        if (name == map_library::regional) return File::Map;
        return map_library::map_filename(name) ? File::Map : File::Denied;
    }
    const bool in_maps = path.substr(0, 5) == "maps/";
    const auto name = in_maps ? path.substr(5) : path;
    if (name == "manifest.json") return File::Manifest;
    if (name == "MAP-LICENSE.txt" || name == "LICENSE.txt" || name == "ATTRIBUTION.txt") return File::License;
    if (name == "lpi.lpm") return File::Map;
    return in_maps && map_library::map_filename(name) ? File::Map : File::Denied;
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

bool checksum(const char* path, map_library::FileInfo expected) {
    FILE* file = std::fopen(path, "rb");
    if (!file) {
        const int error = errno;
        if (error == ENOENT) ESP_LOGW(tag, "SD map package missing file: %s", path);
        else ESP_LOGW(tag, "SD map package cannot open %s: errno=%d", path, error);
        return false;
    }
    uint32_t size = 0, crc = 0;
    while (accepting && size < expected.size) {
        const auto got = std::fread(io_block, 1, std::min<size_t>(sizeof io_block, expected.size - size), file);
        if (!got) break;
        size += got;
        crc = esp_rom_crc32_le(crc, reinterpret_cast<const uint8_t*>(io_block), got);
    }
    const bool extra = accepting && size == expected.size && std::fgetc(file) != EOF;
    const bool io_error = std::ferror(file);
    std::fclose(file);
    if (!accepting) {
        ESP_LOGW(tag, "SD map validation cancelled: %s", path);
    } else if (io_error) {
        ESP_LOGW(tag, "SD map package read error: %s", path);
    } else if (size != expected.size || extra) {
        ESP_LOGW(tag, "SD map package size mismatch for %s: read=%" PRIu32 "%s expected=%" PRIu32,
                 path, size, extra ? "+" : "", expected.size);
    } else if (crc != expected.crc) {
        ESP_LOGW(tag, "SD map package CRC mismatch for %s: actual=%08" PRIx32 " expected=%08" PRIx32,
                 path, crc, expected.crc);
    } else {
        return true;
    }
    return false;
}

bool validate_map(std::istream& file, const char* path, meshmon::MapData::Size& size) {
    if (!file) {
        const int error = errno;
        if (error == ENOENT) ESP_LOGW(tag, "SD map package missing file: %s", path);
        else ESP_LOGW(tag, "SD map cannot open %s: errno=%d", path, error);
        return false;
    }
    meshmon::MapData::Invalid failure;
    if (meshmon::MapData::validate(file, size, nullptr, &failure)) return true;
    ESP_LOGW(tag, "SD map %s: %s", path,
             failure == meshmon::MapData::Invalid::format ? "unsupported map format or extension" : "invalid map data");
    return false;
}

bool probe_region(std::istream& file, const char* path, const meshmon::MapData::Size& size) {
    meshmon::MapData candidate;
    StripMap raster;
    return raster.load_region(file, path, size, candidate);
}

bool validate_library(char slot, const char* temp) {
    meshmon::MapData::Size regional_size{};
    char path[path_capacity];
    {
        map_library::Reader library(temp);
        if (!library.valid()) {
            ESP_LOGW(tag, "SD map manifest invalid header: %s", temp);
            return false;
        }
        std::snprintf(path, sizeof path, "%s/%c/%s", maps, slot, map_library::license);
        if (!checksum(path, library.license_info())) return false;
        std::snprintf(path, sizeof path, "%s/%c/%s", maps, slot, map_library::regional);
        if (!checksum(path, library.regional_info())) return false;
        {
            std::ifstream file(path, std::ios::binary);
            if (!validate_map(file, path, regional_size)) return false;
        }
        map_library::Sheet sheet;
        size_t rows = 0;
        while (accepting && library.next(sheet)) {
            ++rows;
            std::snprintf(path, sizeof path, "%s/%c/%s", maps, slot, sheet.name);
            if (!checksum(path, sheet.file)) return false;
            std::ifstream file(path, std::ios::binary);
            meshmon::MapData::Size size{};
            if (!validate_map(file, path, size)) return false;
            const std::array<uint32_t, 4> bounds{sheet.west, sheet.north, sheet.east, sheet.south};
            if (size.bounds != bounds) {
                ESP_LOGW(tag, "SD map manifest bounds mismatch for %s: row=%zu", path, rows + 1);
                return false;
            }
        }
        if (!accepting) {
            ESP_LOGW(tag, "SD map validation cancelled: %s", temp);
            return false;
        }
        if (!library.complete()) {
            ESP_LOGW(tag, "SD map manifest invalid entries or trailing data: %s validated=%zu expected=%zu",
                     temp, rows, library.count());
            return false;
        }
    }
    // Close the manifest and all sheets before checking the actual regional
    // allocations. Leave the currently active map and its SD slot intact.
    std::snprintf(path, sizeof path, "%s/%c/%s", maps, slot, map_library::regional);
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        ESP_LOGW(tag, "SD map cannot reopen %s: errno=%d", path, errno);
        return false;
    }
    return probe_region(file, path, regional_size);
}

bool activate_library(char slot) {
    constexpr char temp[] = "/sdcard/maps/active.txt.part";
    constexpr char backup[] = "/sdcard/maps/active.txt.bak";
    FILE* file = std::fopen(temp, "wb");
    if (!file) return false;
    const bool written = std::fputc(slot, file) != EOF && std::fputc('\n', file) != EOF &&
                         std::fflush(file) == 0 && fsync(fileno(file)) == 0;
    const bool closed = std::fclose(file) == 0;
    if (written && closed && accepting && replace(map_library::pointer, temp, backup)) return true;
    std::remove(temp);
    return false;
}

bool valid_file(File type, const char* path, const char* temp) {
    if (type == File::License) return true;
    std::ifstream file(temp, std::ios::binary);
    if (type == File::Manifest) {
        if (file && meshmon::Json::accept(file)) return true;
        ESP_LOGW(tag, "SD map manifest invalid or unreadable: %s", temp);
        return false;
    }
    meshmon::MapData::Size size{};
    return validate_map(file, temp, size) && (!active_map(path) || probe_region(file, temp, size));
}

constexpr char page_start[] = R"HTML(<!doctype html><html lang="sv"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MeshCore SD</title>
<style>body{font:16px system-ui;max-width:38em;margin:2em auto;padding:0 1em}li{margin:.25em 0}</style>
<h1>SD-kort</h1>
<h2>Kartpaket</h2>
<form id="package"><label>Kartkatalog <input id="directory" type="file" webkitdirectory multiple required></label>
<button>Ladda upp kartpaket</button></form>
<progress id="progress" value="0" max="1" hidden></progress>
<p id="package-status" role="status"></p>
<h2>Diagnostik</h2>
<form id="diagnostics"><label><input id="detail-log" type="checkbox" disabled> Detaljerad seriell logg</label>
<button disabled>Spara</button></form>
<p id="diagnostics-status" role="status"></p>
<h2>Enskild fil</h2>
<form id="upload"><label>Plats <select id="dir"><option value="">SD-roten</option>
<option value="maps/">maps/</option></select></label>
<input id="file" type="file" required><button>Ladda upp</button></form>
<p id="status" role="status"></p><h2>Kartfiler</h2><ul>)HTML";

constexpr char page_end[] = R"HTML(</ul><script>
const single = document.querySelector('#upload');
const bulk = document.querySelector('#package');
const progress = document.querySelector('#progress');
const result = document.querySelector('#package-status');
const diag = document.querySelector('#diagnostics');
const detailLog = document.querySelector('#detail-log');
const diagStatus = document.querySelector('#diagnostics-status');
async function readDiagnostics() {
  try {
    const response = await fetch('/diagnostics', {cache:'no-store'});
    if (!response.ok) throw new Error();
    detailLog.checked = (await response.text()) === '1';
    detailLog.disabled = false;
    diag.querySelector('button').disabled = false;
  } catch {
    diagStatus.textContent = 'Kunde inte läsa logginställningen.';
  }
}
readDiagnostics();
diag.addEventListener('submit', async event => {
  event.preventDefault();
  const button = diag.querySelector('button');
  button.disabled = true;
  try {
    const response = await fetch('/diagnostics', {method:'POST', headers:{'X-Map-Upload':'1'},
      body:detailLog.checked ? '1' : '0'});
    diagStatus.textContent = await response.text();
  } catch {
    diagStatus.textContent = 'Kunde inte spara logginställningen.';
  } finally {
    button.disabled = false;
  }
});
function busy(value) {
  for (const button of document.querySelectorAll('#upload button, #package button')) button.disabled = value;
}
async function send(path, file) {
  const response = await fetch('/upload?path=' + path + encodeURIComponent(file.name),
    {method:'POST', headers:{'X-Map-Upload':'1'}, body:file});
  const message = await response.text();
  if (!response.ok) throw new Error(file.name + ' – ' + message);
  return message;
}
single.addEventListener('submit', async event => {
  event.preventDefault();
  const status = document.querySelector('#status');
  busy(true);
  status.textContent = 'Laddar upp…';
  try {
    status.textContent = await send(document.querySelector('#dir').value, document.querySelector('#file').files[0]);
    setTimeout(() => location.reload(), 700);
  } catch (error) {
    status.textContent = error.message || 'Överföringen avbröts.';
  } finally {
    busy(false);
  }
});
bulk.addEventListener('submit', async event => {
  event.preventDefault();
  const files = new Map(Array.from(document.querySelector('#directory').files, file => [file.name, file]));
  const index = files.get('library.txt');
  let done = 0;
  busy(true);
  progress.hidden = true;
  result.textContent = 'Kontrollerar katalogen…';
  try {
    if (!index || index.size > 262144) throw new Error('library.txt saknas eller är för stor.');
    const [header, ...rows] = (await index.text()).trimEnd().split(/\r?\n/);
    const [magic, version, count, licenseBytes, , regionalBytes] = header.split(' ');
    if (magic !== 'LPM2-LIBRARY' || version !== '2' || Number(count) !== rows.length || !rows.length) {
      throw new Error('Ogiltigt kartmanifest.');
    }
    const required = [['MAP-LICENSE.txt', Number(licenseBytes)], ['lpi.lpm', Number(regionalBytes)]];
    for (const row of rows) {
      const fields = row.split(' ');
      required.push([fields[0], Number(fields[7])]);
    }
    for (const [name, size] of required) {
      if (files.get(name)?.size !== size) throw new Error('Filen saknas eller har fel storlek: ' + name);
    }
    const target = await fetch('/package', {cache:'no-store'});
    const slot = await target.text();
    if (!target.ok || !/^[ab]$/.test(slot)) throw new Error('Kunde inte förbereda överföringen.');
    const path = 'maps/' + slot + '/';
    const upload = required.map(([name]) => files.get(name)).concat(index);
    progress.value = 0;
    progress.max = upload.length;
    progress.hidden = false;
    for (const file of upload) {
      const step = file === index ? 'Validerar och aktiverar paketet' : 'Överför ' + file.name;
      result.textContent = done + '/' + upload.length + ' filer. ' + step + '…';
      await send(path, file);
      progress.value = ++done;
    }
    result.textContent = done + '/' + upload.length + ' filer. Kartpaketet är aktivt. Avsluta SD-underhållet på displayen.';
  } catch (error) {
    result.textContent = done + ' filer överförda. ' + (error.message || 'Överföringen avbröts.');
  } finally {
    busy(false);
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

esp_err_t package_target(httpd_req_t* request) {
    if (!accepting) return ESP_FAIL;
    const char target[]{map_library::inactive_slot(), '\0'};
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, target);
}

bool from_maintenance_page(httpd_req_t* request) {
    char header[4];
    // Browsers require a CORS preflight to send this header from another origin.
    return httpd_req_get_hdr_value_str(request, "X-Map-Upload", header, sizeof header) == ESP_OK &&
           std::string_view(header) == "1";
}

esp_err_t get_diagnostics(httpd_req_t* request) {
    if (!accepting) return ESP_FAIL;
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, diagnostics::enabled() ? "1" : "0");
}

esp_err_t set_diagnostics(httpd_req_t* request) {
    if (!accepting) return ESP_FAIL;
    if (!from_maintenance_page(request)) return fail(request, "403 Forbidden", "Anvand underhallssidan.");
    char value;
    if (request->content_len != 1 || httpd_req_recv(request, &value, 1) != 1 || (value != '0' && value != '1')) {
        return fail(request, "400 Bad Request", "Ogiltigt logglage.");
    }
    if (!diagnostics::save(value == '1')) return fail(request, "500 Internal Server Error", "Kunde inte spara logglaget.");
    return httpd_resp_sendstr(request, value == '1' ? "Diagnostik aktiv." : "Normal drift aktiv.");
}

esp_err_t upload(httpd_req_t* request) {
    if (!accepting) return ESP_FAIL;
    if (!from_maintenance_page(request)) return fail(request, "403 Forbidden", "Anvand underhallssidan.");
    char query[80];
    if (httpd_req_get_url_query_str(request, query, sizeof query) != ESP_OK ||
        std::string_view(query).substr(0, 5) != "path=") {
        return fail(request, "400 Bad Request", "Ogiltig filsokvag.");
    }
    const std::string_view relative(query + 5);
    const auto type = file_type(relative);
    const auto slot = package_slot(relative);
    if (slot && slot != map_library::inactive_slot()) {
        return fail(request, "409 Conflict", "Detta kartpaket ar redan aktivt. Starta en ny overforing.");
    }
    if (type == File::Denied) return fail(request, "403 Forbidden", "Filtypen eller filsokvagen ar inte tillaten.");
    const auto limit = type == File::Library ? map_library::max_manifest : type == File::Map ? map_limit :
                       type == File::Manifest ? manifest_limit : license_limit;
    if (!request->content_len || request->content_len > limit) {
        return fail(request, "413 Payload Too Large", "Ogiltig filstorlek.");
    }
    if (relative.substr(0, 5) == "maps/" && mkdir(maps, 0755) != 0 && errno != EEXIST) {
        return fail(request, "500 Internal Server Error", "Kunde inte skapa maps/.");
    }

    if (slot) {
        char directory[path_capacity];
        std::snprintf(directory, sizeof directory, "%s/%c", maps, slot);
        if (mkdir(directory, 0755) != 0 && errno != EEXIST) {
            return fail(request, "500 Internal Server Error", "Kunde inte skapa paketets katalog.");
        }
    }

    char path[path_capacity], temp[path_capacity + 5], backup[path_capacity + 5];
    std::snprintf(path, sizeof path, "%s/%s", root, query + 5);
    std::snprintf(temp, sizeof temp, "%s.part", path);
    std::snprintf(backup, sizeof backup, "%s.bak", path);
    FILE* file = std::fopen(temp, "wb");
    if (!file) return fail(request, "500 Internal Server Error", "Kunde inte skriva till SD-kortet.");

    size_t left = request->content_len;
    bool stored = true;
    const auto deadline = esp_timer_get_time() + 120'000'000;
    while (left && accepting && esp_timer_get_time() < deadline) {
        const int got = httpd_req_recv(request, io_block, std::min(left, sizeof io_block));
        if (got <= 0) break;
        if (std::fwrite(io_block, 1, static_cast<size_t>(got), file) != static_cast<size_t>(got)) {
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

    bool valid = false;
    try {
        valid = type == File::Library ? validate_library(slot, temp) : valid_file(type, path, temp);
    } catch (const std::bad_alloc&) {
        ESP_LOGW(tag, "SD map validation allocation failed for %s: free=%zu largest=%zu", temp,
                 heap_caps_get_free_size(internal), heap_caps_get_largest_free_block(internal));
    }
    if (!valid) {
        std::remove(temp);
        return fail(request, "400 Bad Request", "Filen ar ogiltig, paketet ar ofullstandigt eller kartan ryms inte i minnet.");
    }
    if (!accepting || !replace(path, temp, backup)) {
        std::remove(temp);
        return fail(request, "500 Internal Server Error", "Kunde inte ersatta filen.");
    }
    if (type == File::Library && !activate_library(slot)) {
        ESP_LOGW(tag, "SD map package could not activate slot %c", slot);
        return fail(request, "500 Internal Server Error", "Kunde inte aktivera paketet. Tidigare paket finns kvar.");
    }
    if (type == File::Library || (!slot && (type == File::Map || type == File::Manifest))) replaced_map = true;
    DIAG_LOG("SD uploaded %s (%zu B)", path, request->content_len);
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(request, "Filen sparades.");
}
} // namespace

void recover_map(const char* path) {
    char backup[path_capacity + 5];
    std::snprintf(backup, sizeof backup, "%s.bak", path);
    recover_file(path, backup);
}

bool commit_staged_file(const char* path) {
    char temp[path_capacity + 5], backup[path_capacity + 5];
    std::snprintf(temp, sizeof temp, "%s.part", path);
    std::snprintf(backup, sizeof backup, "%s.bak", path);
    return replace(path, temp, backup);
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
    httpd_uri_t package{};
    package.uri = "/package";
    package.method = HTTP_GET;
    package.handler = package_target;
    httpd_uri_t diag_get{};
    diag_get.uri = "/diagnostics";
    diag_get.method = HTTP_GET;
    diag_get.handler = get_diagnostics;
    httpd_uri_t diag_post = diag_get;
    diag_post.method = HTTP_POST;
    diag_post.handler = set_diagnostics;
    if (httpd_register_uri_handler(server, &diag_get) != ESP_OK ||
        httpd_register_uri_handler(server, &diag_post) != ESP_OK ||
        httpd_register_uri_handler(server, &page) != ESP_OK ||
        httpd_register_uri_handler(server, &package) != ESP_OK ||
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
