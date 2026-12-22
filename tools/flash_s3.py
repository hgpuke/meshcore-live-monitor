#!/usr/bin/env python3
"""Build, verify and install MeshCore Live Monitor ESP32-S3 flash assets."""

import argparse
import csv
from getpass import GetPassWarning, getpass
from hashlib import md5, sha256
from importlib.util import find_spec
import json
from os import environ
from pathlib import Path
import re
from struct import Struct, pack_into
import subprocess
import sys
from tempfile import TemporaryDirectory
from warnings import catch_warnings, simplefilter
from zlib import crc32

from build_release import checked_library, load_map_library


HEADER = Struct('<8sIIII32s8x')
ENTRY = Struct('<64sII')
PARTITION = Struct('<HBBII16sI')
MAGIC = b'MMLPMIMG'
VERSION = 1
CRC_OFFSET = 20
SECTOR = 4096
FLASH_SIZE = 16 * 1024 * 1024
BOARD_APPS = {'meshcore-fnk0104n.bin', 'meshcore-fnk0104s.bin'}


def partitions(table):
    result = {}
    end = 0x9000
    for pos in range(0, len(table) - PARTITION.size + 1, PARTITION.size):
        raw = table[pos:pos + PARTITION.size]
        if raw[:2] == b'\xeb\xeb':
            if raw[:16] != b'\xeb\xeb' + b'\xff' * 14 or raw[16:] != md5(table[:pos]).digest():
                raise ValueError('Partition table checksum mismatch')
            if table[pos + PARTITION.size:] != b'\xff' * (len(table) - pos - PARTITION.size):
                raise ValueError('Unexpected data after partition table checksum')
            return result
        magic, kind, subtype, offset, size, label, flags = PARTITION.unpack(raw)
        name = label.split(b'\0', 1)[0].decode('ascii')
        if (magic != 0x50AA or name in result or offset < end or offset % SECTOR or not size or
                size % SECTOR or offset + size > FLASH_SIZE or (kind == 0 and offset % 0x10000)):
            raise ValueError(f'Invalid or overlapping partition {name!r}')
        result[name] = (kind, subtype, offset, size, flags)
        end = offset + size
    raise ValueError('Missing partition table checksum')


def build_layout(build):
    config = json.loads((build / 'flasher_args.json').read_text())
    if config['extra_esptool_args']['chip'] != 'esp32s3' or config['flash_settings']['flash_size'] != '16MB':
        raise ValueError('Expected a 16 MiB ESP32-S3 build')
    app = config['app']['file']
    if app not in BOARD_APPS:
        raise ValueError('Expected a FNK0104N or FNK0104S firmware build')
    flash = config['flash_files']
    table_path = 'partition_table/partition-table.bin'
    if flash != {'0x0': 'bootloader/bootloader.bin', '0x8000': table_path, '0x10000': app}:
        raise ValueError('Unexpected ESP32-S3 flash offsets')
    layout = partitions((build / table_path).read_bytes())
    expected = {'factory': (0, 0), 'maps': (1, 0x41), 'wifi_cfg': (1, 2)}
    for key, kind in expected.items():
        if layout[key][:2] != kind:
            raise ValueError(f'Unexpected partition type for {key}')
    if layout['factory'][2] != 0x10000 or layout['wifi_cfg'][2] <= layout['maps'][2]:
        raise ValueError('Unexpected factory or Wi-Fi partition offset')
    return config, layout


def image_crc(data):
    return crc32(data[CRC_OFFSET + 4:], crc32(data[:CRC_OFFSET]))


def valid_release(release):
    return re.fullmatch(r'[A-Za-z0-9_-][A-Za-z0-9_.-]{0,30}', release)


def verify(data, capacity):
    if not HEADER.size <= len(data) <= capacity:
        raise ValueError('Image length exceeds partition or is shorter than its header')
    magic, version, count, size, checksum, release = HEADER.unpack_from(data)
    release = release.split(b'\0', 1)[0].decode('ascii')
    next_offset = HEADER.size + count * ENTRY.size
    if (magic != MAGIC or version != VERSION or not 3 <= count <= 4099 or size != len(data) or
            next_offset >= size or not valid_release(release)):
        raise ValueError('Invalid map image header')
    if image_crc(memoryview(data)) != checksum:
        raise ValueError('Map image CRC mismatch')
    files = {}
    previous = ''
    for index in range(count):
        entry = HEADER.size + index * ENTRY.size
        name_bytes, offset, length = ENTRY.unpack_from(data, entry)
        if b'\0' not in name_bytes:
            raise ValueError('Invalid map file name')
        name = name_bytes.split(b'\0', 1)[0].decode('ascii')
        if (not re.fullmatch(r'[A-Za-z0-9_-][A-Za-z0-9_.-]{0,62}', name) or
                name <= previous or offset != next_offset or not 0 < length <= size - offset):
            raise ValueError(f'Invalid map image entry {name!r}')
        files[name] = data[offset:offset + length]
        next_offset += length
        previous = name
    if next_offset != size or checked_library(files.__getitem__).keys() != files.keys():
        raise ValueError('Image and LPM2 manifest have different members')
    return release, files


def pack_library(directory, release, capacity):
    if not valid_release(release):
        raise ValueError('Use a map version of 1–31 ASCII letters, digits, dots, underscores or dashes')
    files = load_map_library(directory)
    offset = HEADER.size + len(files) * ENTRY.size
    size = offset + sum(map(len, files.values()))
    if size > capacity:
        raise ValueError(f'Map image uses {size} B of {capacity} B available')
    data = bytearray(HEADER.pack(MAGIC, VERSION, len(files), size, 0, release.encode('ascii')))
    for name in sorted(files):
        data.extend(ENTRY.pack(name.encode('ascii'), offset, len(files[name])))
        offset += len(files[name])
    for name in sorted(files):
        data.extend(files[name])
    pack_into('<I', data, CRC_OFFSET, image_crc(memoryview(data)))
    return bytes(data)


def merge(build, config, layout, image, output, esptool):
    offset, capacity = layout['maps'][2:4]
    segments = [(int(address, 16), build / name) for address, name in config['flash_files'].items()]
    limits = [0x8000, 0x9000, layout['factory'][2] + layout['factory'][3], offset + capacity]
    segments.append((offset, image))
    previous = 0
    for (start, path), limit in zip(segments, limits):
        end = start + path.stat().st_size
        if not previous <= start < end <= limit:
            raise ValueError(f'{path} does not fit its flash region')
        if path.resolve() == output.resolve():
            raise ValueError('Output would replace an input image')
        previous = end
    rows = [field for start, path in segments for field in (hex(start), str(path.resolve()))]
    subprocess.run([*esptool, '--chip', 'esp32s3', 'merge-bin', '--format', 'raw', '-o', str(output),
                    *config['write_flash_args'], *rows], check=True)
    data = output.read_bytes()
    if any(data[start:start + path.stat().st_size] != path.read_bytes() for start, path in segments):
        raise ValueError('Merged file does not match the input segments')
    print(f'{output} at 0x0  {len(data)} B  SHA-256 {sha256(data).hexdigest()}')


def nvs_generator():
    if find_spec('esp_idf_nvs_partition_gen') is not None:
        return [sys.executable, '-m', 'esp_idf_nvs_partition_gen']
    if environ.get('IDF_PATH'):
        script = Path(environ['IDF_PATH']) / 'components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py'
        if script.is_file():
            return [sys.executable, str(script)]
    raise ValueError('Install esp-idf-nvs-partition-gen in the current Python environment')


def generate_wifi(directory, generator, size, ssid, password):
    ssid = ssid.encode('utf-8')
    password = password.encode('utf-8')
    if not 1 <= len(ssid) <= 32 or b'\0' in ssid:
        raise ValueError('SSID must use 1–32 bytes')
    if (password and not 8 <= len(password) <= 63 and not re.fullmatch(rb'[A-Fa-f0-9]{64}', password)) or b'\0' in password:
        raise ValueError('Enter an empty password, an 8–63 byte WPA passphrase, or a 64-digit hex PSK')
    source = directory / 'wifi.csv'
    image = directory / 'wifi.bin'
    with source.open('w', newline='') as file:
        csv.writer(file).writerows([
            ('key', 'type', 'encoding', 'value'),
            ('meshmon_wifi', 'namespace', '', ''),
            ('ssid', 'data', 'hex2bin', ssid.hex()),
            ('password', 'data', 'hex2bin', (password or b'\0').hex()),
        ])
    subprocess.run([*generator, 'generate', str(source), str(image), hex(size), '--version', '2'], check=True)
    if image.stat().st_size != size:
        raise ValueError('NVS generator produced an unexpected image size')
    return image


def write(esptool, port, image, offset):
    subprocess.run([*esptool, '--chip', 'esp32s3', '--port', port, 'write-flash', hex(offset), str(image)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True, help='ESP-IDF profile build directory')
    parser.add_argument('--esptool', help='esptool executable (defaults to the current Python module)')
    commands = parser.add_subparsers(dest='command', required=True)
    create = commands.add_parser('pack', help='create a verified map image')
    create.add_argument('library', type=Path)
    create.add_argument('image', type=Path)
    create.add_argument('--version', required=True, help='map package version label')
    commands.add_parser('verify', help='verify map image and embedded manifest').add_argument('image', type=Path)
    combined = commands.add_parser('merge', help='create a merged first-install image at 0x0')
    combined.add_argument('image', type=Path)
    combined.add_argument('output', type=Path)
    flash = commands.add_parser('flash-maps', help='update only the map partition over USB')
    flash.add_argument('image', type=Path)
    flash.add_argument('--port', required=True)
    wifi = commands.add_parser('wifi', help='prompt for credentials and write only the dedicated Wi-Fi partition')
    wifi.add_argument('--port', required=True)
    args = parser.parse_args()
    esptool = [args.esptool] if args.esptool else [sys.executable, '-m', 'esptool']

    try:
        config, layout = build_layout(args.build)
        offset, capacity = layout['maps'][2:4]
        if args.command == 'wifi':
            if not sys.stdin.isatty():
                raise ValueError('Wi-Fi provisioning requires an interactive terminal')
            generator = nvs_generator()
            wifi_offset, size = layout['wifi_cfg'][2:4]
            ssid = input('Wi-Fi SSID: ')
            with catch_warnings():
                simplefilter('error', GetPassWarning)
                password = getpass('Wi-Fi password: ')
            with TemporaryDirectory(prefix='meshmon-wifi-') as temp:
                private = generate_wifi(Path(temp), generator, size, ssid, password)
                write(esptool, args.port, private, wifi_offset)
            return
        if args.command == 'pack':
            data = pack_library(args.library, args.version, capacity)
        else:
            data = args.image.read_bytes()
        release, files = verify(data, capacity)
        print(f'{release}: {len(files) - 2} LPM2 files, {len(data)} / {capacity} B, CRC {image_crc(data):08x}')
        if args.command == 'pack':
            with args.image.open('xb') as file:
                file.write(data)
        elif args.command == 'flash-maps':
            write(esptool, args.port, args.image, offset)
        elif args.command == 'merge':
            merge(args.build, config, layout, args.image, args.output, esptool)
    except GetPassWarning:
        parser.exit(1, 'The terminal cannot hide the Wi-Fi password. Open an interactive terminal and try again.\n')
    except (OSError, EOFError, KeyError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()
