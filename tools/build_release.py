#!/usr/bin/env python3
"""Package the FNK0114S flash image and a validated LPM2 map library."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import shlex
import subprocess
from struct import Struct, iter_unpack
from tempfile import TemporaryDirectory
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo
from zlib import crc32


ROOT = Path(__file__).resolve().parents[1]
LPM2_HEADER = Struct("<4sII8H")
URB1_HEADER = Struct("<4sH")
URB1_AREA = Struct("<8H")
FLASH_OPTIONS = {
    "--flash-mode": "dio", "--flash-freq": "40m", "--flash-size": "4MB",
}
FLASH_FILES = {
    "0x1000": "bootloader/bootloader.bin",
    "0x8000": "partition_table/partition-table.bin",
    "0x10000": "meshcore-fnk0114s.bin",
}
FLASH_LIMITS = (0x8000, 0x9000, 0x310000)
PARTITIONS = {
    b"nvs": (1, 2, 0x9000, 0x6000),
    b"factory": (0, 0, 0x10000, 0x300000),
    b"nodes": (1, 0x40, 0x310000, 320 * 1024),
}


def verify_partitions(path):
    partitions = {}
    for magic, kind, subtype, offset, size, name, flags in iter_unpack("<HBBII16sI", path.read_bytes()):
        if magic != 0x50AA:
            break
        label = name.split(b"\0", 1)[0]
        if label in partitions or flags:
            raise ValueError(f"Unexpected partition label or flags: {label!r}")
        partitions[label] = (kind, subtype, offset, size)
    if partitions != PARTITIONS:
        raise ValueError("Expected the FNK0114S NVS, 3 MiB application and 320 KiB node partitions")


def verify_and_merge(build, destination, esptool):
    options, *rows = (build / "flash_args").read_text().splitlines()
    args = shlex.split(options)
    records = [shlex.split(row) for row in rows]
    config = json.loads((build / "flasher_args.json").read_text())
    if (len(args) != 6 or dict(zip(args[::2], args[1::2])) != FLASH_OPTIONS
            or records != [list(record) for record in FLASH_FILES.items()]
            or config["flash_files"] != FLASH_FILES
            or config["flash_settings"] != {"flash_mode": "dio", "flash_freq": "40m",
                                             "flash_size": "4MB"}
            or config["extra_esptool_args"]["chip"] != "esp32"):
        raise ValueError("Unexpected FNK0114S flash layout")

    verify_partitions(build / FLASH_FILES["0x8000"])
    subprocess.run([esptool, "--chip", "esp32", "merge-bin", "--format", "raw",
                    "-o", str(destination), *args, *[field for row in records for field in row]],
                   cwd=build, check=True)

    image = destination.read_bytes()
    info = [
        "ESP32 merged first-install flash image at 0x0, DIO / 40 MHz / 4 MB",
        "Factory application partition: 0x10000, 3 MiB",
        "Node registry partition: 0x310000, 320 KiB",
    ]
    previous_end = 0
    for (offset, name), limit in zip(records, FLASH_LIMITS):
        start = int(offset, 16)
        original = (build / name).read_bytes()
        end = start + len(original)
        if not original or not (previous_end <= start < end <= limit):
            raise ValueError(f"{name} exceeds its flash region")
        if image[start:end] != original or image[previous_end:start] != b"\xff" * (start - previous_end):
            raise ValueError(f"{name} bytes or preceding padding differ from the source build")
        info.append(f"{offset}  {len(original):>8} B  {sha256(original).hexdigest()}  {name}")
        previous_end = end
    if len(image) != previous_end:
        raise ValueError("Unexpected bytes after the application")
    return info


def add_checked_map(files, read, name, size, crc):
    data = read(name)
    if (name in files or not size.isdecimal() or not crc.isdecimal() or
            (len(data), crc32(data)) != (int(size), int(crc))):
        raise ValueError(f"Duplicate or invalid map-library member: {name}")
    if name.endswith(".lpm") and (not 28 <= len(data) <= 512 * 1024 or not data.startswith(b"LPM2")):
        raise ValueError(f"Invalid LPM2 header: {name}")
    if name == "MAP-LICENSE.txt" and not 1 <= len(data) <= 32 * 1024:
        raise ValueError("Invalid map license size")
    files[name] = data



def require_regional_urb1(data):
    # The extension starts after the base geometry and the variable-length
    # place names. An occurrence of URB1 elsewhere in the file is insufficient.
    _, _, _, _, _, green, wet, borders, rail, road, labels = LPM2_HEADER.unpack_from(data)
    offset = LPM2_HEADER.size + 12 * (green + wet + borders) + 8 * (rail + road)
    for _ in range(labels):
        if offset + 6 > len(data):
            raise ValueError("Regional LPM2 place data is truncated")
        length = data[offset + 5]
        if not 1 <= length <= 63:
            raise ValueError("Invalid regional LPM2 place name length")
        offset += 6 + length
    if offset + URB1_HEADER.size > len(data):
        raise ValueError("Regional map has no complete URB1 settlement layer")
    magic, count = URB1_HEADER.unpack_from(data, offset)
    if magic != b"URB1" or not 1 <= count <= 100:
        raise ValueError("Invalid regional URB1 settlement header")
    offset += URB1_HEADER.size
    for _ in range(count):
        if offset + URB1_AREA.size > len(data):
            raise ValueError("Regional URB1 settlement records are truncated")
        _, _, _, _, _, _, _, triangles = URB1_AREA.unpack_from(data, offset)
        offset += URB1_AREA.size + 12 * triangles
    if offset != len(data):
        raise ValueError("Regional URB1 settlement size does not match the data")


def checked_library(read):
    manifest = read("library.txt")
    header, *rows, trailing = manifest.decode("ascii").split("\n")
    magic, version, count, license_size, license_crc, region_size, region_crc = header.split(" ")
    if (magic != "LPM2-LIBRARY" or version != "2" or not 1 <= int(count) <= 4096
            or not count.isdecimal() or int(count) != len(rows) or trailing or len(header) >= 95 or len(manifest) > 256 * 1024):
        raise ValueError("Invalid map manifest header or row count")

    maps = {"library.txt": manifest}
    add_checked_map(maps, read, "MAP-LICENSE.txt", license_size, license_crc)
    add_checked_map(maps, read, "lpi.lpm", region_size, region_crc)
    require_regional_urb1(maps["lpi.lpm"])
    for row in rows:
        name, *bounds_and_scales, size, crc = row.split(" ")
        if (len(row) >= 159 or len(bounds_and_scales) != 6 or not all(field.isdecimal() for field in bounds_and_scales) or
                not re.fullmatch(r"[a-zA-Z0-9_-]{1,52}\.lpm", name)):
            raise ValueError(f"Invalid map entry: {name}")
        west, north, east, south, minimum, maximum = map(int, bounds_and_scales)
        world = 1 << 20
        if not (0 <= west < east <= world and 0 <= north < south <= world and
                east - west <= 65535 and south - north <= 65535 and 185 <= minimum <= maximum <= 960):
            raise ValueError(f"Invalid map bounds or scale: {name}")
        add_checked_map(maps, read, name, size, crc)
    return maps


def load_map_library(directory):
    maps = checked_library(lambda name: (directory / name).read_bytes())
    if {name for name in maps if name.endswith(".lpm")} != {p.name for p in directory.glob("*.lpm")}:
        raise ValueError("Map manifest and directory contain different LPM2 files")
    return maps


def map_files(directory):
    maps = load_map_library(directory)
    region_checksum = crc32(maps["lpi.lpm"])
    count = len(maps) - 3
    print(f"Verified {count} detail sheets and regional URB1 map CRC {region_checksum:08x}.")
    return {f"maps/a/{name}": data for name, data in maps.items()}, int(count), region_checksum


def write_zip(path, files):
    with ZipFile(path, "w", compression=ZIP_DEFLATED, compresslevel=9) as archive:
        for name, data in sorted(files.items()):
            # Fixed ZIP metadata keeps the archive independent of worktree mtimes.
            archive.writestr(ZipInfo(name), data, ZIP_DEFLATED, compresslevel=9)
    with ZipFile(path) as archive:
        if archive.testzip() is not None or set(archive.namelist()) != files.keys():
            raise ValueError(f"Invalid archive: {path.name}")


def checksums(path, files):
    path.write_text("".join(f"{sha256(file.read_bytes()).hexdigest()}  {file.name}\n"
                            for file in files), encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True, help="existing ESP-IDF build directory")
    parser.add_argument("--output", type=Path, required=True, help="public candidate artifact directory")
    parser.add_argument("--revision", required=True, help="source revision used for the existing build")
    parser.add_argument("--baseline", help="internal production source revision, if rebuilt from a clean export")
    parser.add_argument("--map-library", type=Path, default=ROOT / "sdcard/ostergotland",
                        help="LPM2 map library directory containing library.txt")
    parser.add_argument("--version", default="v1.0-beta", help="release asset version")
    parser.add_argument("--esptool", default="esptool", help="esptool executable, version 5 or later")
    parser.add_argument("--private-node-cache", type=Path, help="also create a private seeded SD archive")
    args = parser.parse_args()
    if (not re.fullmatch(r"[a-f0-9]{7,40}", args.revision)
            or (args.baseline and not re.fullmatch(r"[a-f0-9]{7,40}", args.baseline))
            or not re.fullmatch(r"v[\w.-]+", args.version)):
        parser.error("Use a Git revision hash and a version beginning with v")

    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    prefix = f"meshcore-live-monitor-{args.version}"
    sd_files, detail_count, region_checksum = map_files(args.map_library)
    sd_files.update({
        "maps/active.txt": b"a\n",
        "wifi.example.txt": (ROOT / "sdcard/wifi.example.txt").read_bytes(),
        "ODbL-1.0.txt": (ROOT / "LICENSES/ODbL-1.0.txt").read_bytes(),
    })
    node_seed = args.private_node_cache.read_bytes() if args.private_node_cache else None
    if node_seed is not None:
        cache = json.loads(node_seed)
        if not isinstance(cache, dict) or not isinstance(cache.get("nodes"), list) or not cache["nodes"]:
            raise ValueError("The private node cache must contain a nonempty nodes array")

    with TemporaryDirectory(dir=output) as temp:
        staging = Path(temp)
        merged = staging / f"{prefix}-fnk0114s.bin"
        layout = verify_and_merge(args.build.resolve(), merged, args.esptool)
        provenance = staging / "BUILD-INFO.txt"
        info = [f"Firmware source revision: {args.revision}"]
        if args.baseline:
            info.append(f"Production baseline revision: {args.baseline}")
        info += [*layout, f"SD library: {detail_count} detail sheets, regional URB1 CRC32 {region_checksum:08x}"]
        provenance.write_text("\n".join(info) + "\n", encoding="ascii")
        sd_zip = staging / f"{prefix}-sd.zip"
        write_zip(sd_zip, sd_files)
        notices = staging / f"{prefix}-firmware-notices.zip"
        license_paths = [ROOT / "LICENSE", ROOT / "THIRD_PARTY_NOTICES.md",
                         *sorted((ROOT / "LICENSES").glob("*.txt"))]
        write_zip(notices, {str(file.relative_to(ROOT)): file.read_bytes() for file in license_paths})
        sums = staging / "SHA256SUMS"
        artifacts = [merged, sd_zip, notices, provenance]
        checksums(sums, artifacts)
        for file in artifacts + [sums]:
            file.replace(output / file.name)

    if node_seed is not None:
        private = output.parent / "private-preview"
        if private == output:
            raise ValueError("Use a separate directory for public candidates")
        private.mkdir(mode=0o700, exist_ok=True)
        private.chmod(0o700)
        with TemporaryDirectory(dir=private) as temp:
            sd_zip = Path(temp) / f"{prefix}-private-sd.zip"
            write_zip(sd_zip, {**sd_files, "nodes-lpi.json": node_seed})
            sums = Path(temp) / "SHA256SUMS"
            checksums(sums, [sd_zip])
            for file in (sd_zip, sums):
                file.chmod(0o600)
                file.replace(private / file.name)
        print(f"Private SD kit ({len(cache['nodes'])} cached nodes): {private}")


if __name__ == "__main__":
    main()
