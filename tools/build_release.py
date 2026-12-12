#!/usr/bin/env python3
"""Package the FNK0114S flash image and unchanged regional map library."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import shlex
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo
from zlib import crc32


ROOT = Path(__file__).resolve().parents[1]
FLASH_OPTIONS = {
    "--flash-mode": "dio", "--flash-freq": "40m", "--flash-size": "4MB",
}
FLASH_FILES = {
    "0x1000": "bootloader/bootloader.bin",
    "0x8000": "partition_table/partition-table.bin",
    "0x10000": "meshcore-fnk0114s.bin",
}
FLASH_LIMITS = (0x8000, 0x9000, 0x310000)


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

    subprocess.run([esptool, "--chip", "esp32", "merge-bin", "--format", "raw",
                    "-o", str(destination), *args, *[field for row in records for field in row]],
                   cwd=build, check=True)

    image = destination.read_bytes()
    info = ["ESP32 merged flash image at 0x0, DIO / 40 MHz / 4 MB"]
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


def add_checked_map(files, directory, name, size, crc):
    data = (directory / name).read_bytes()
    if name in files or (len(data), crc32(data)) != (int(size), int(crc)):
        raise ValueError(f"Duplicate or invalid map-library member: {name}")
    if name.endswith(".lpm") and not data.startswith(b"LPM2"):
        raise ValueError(f"Invalid LPM2 header: {name}")
    files[name] = data


def map_files():
    directory = ROOT / "sdcard/ostergotland"
    manifest = (directory / "library.txt").read_bytes()
    header, *rows = manifest.decode("ascii").splitlines()
    magic, version, count, license_size, license_crc, region_size, region_crc = header.split()
    if magic != "LPM2-LIBRARY" or version != "2" or int(count) != len(rows):
        raise ValueError("Invalid map manifest header or row count")

    maps = {"library.txt": manifest}
    add_checked_map(maps, directory, "MAP-LICENSE.txt", license_size, license_crc)
    add_checked_map(maps, directory, "lpi.lpm", region_size, region_crc)
    for row in rows:
        name, *bounds_and_scales, size, crc = row.split()
        if len(bounds_and_scales) != 6 or not re.fullmatch(r"[a-zA-Z0-9_-]+\.lpm", name):
            raise ValueError(f"Invalid map entry: {name}")
        add_checked_map(maps, directory, name, size, crc)
    if {name for name in maps if name.endswith(".lpm")} != {p.name for p in directory.glob("*.lpm")}:
        raise ValueError("Map manifest and directory contain different LPM2 files")
    print(f"Verified {count} detail sheets and the regional map against the manifest.")
    return {f"maps/a/{name}": data for name, data in maps.items()}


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
    parser.add_argument("--version", default="v1.0-beta", help="release asset version")
    parser.add_argument("--esptool", default="esptool", help="esptool executable, version 5 or later")
    parser.add_argument("--private-node-cache", type=Path, help="also create a private seeded SD archive")
    args = parser.parse_args()
    if not re.fullmatch(r"[a-f0-9]{7,40}", args.revision) or not re.fullmatch(r"v[\w.-]+", args.version):
        parser.error("Use a Git revision hash and a version beginning with v")

    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    prefix = f"meshcore-live-monitor-{args.version}"
    sd_files = map_files()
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
        provenance.write_text(f"Firmware source revision: {args.revision}\n" + "\n".join(layout) + "\n",
                              encoding="ascii")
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
