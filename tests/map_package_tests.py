#!/usr/bin/env python3
"""Exercise both installers' map input using only the tracked library."""

from pathlib import Path
from struct import pack
import sys
from tempfile import TemporaryDirectory
import unittest
from zlib import crc32

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from build_release import checked_library, map_files, write_zip
from flash_s3 import pack_library, verify

CAPACITY = 8 * 1024 * 1024
VERSION = 'ostergotland-urb1-546d6e98'


def fixture(region):
    license = b'Test license\n'
    detail = pack('<4sII8H', b'LPM2', 0, 0, 10, 10, 0, 0, 0, 0, 0, 0)
    manifest = (f'LPM2-LIBRARY 2 1 {len(license)} {crc32(license)} {len(region)} {crc32(region)}\n'
                f'detail.lpm 0 0 10 10 185 960 {len(detail)} {crc32(detail)}\n').encode('ascii')
    return {'library.txt': manifest, 'MAP-LICENSE.txt': license, 'lpi.lpm': region, 'detail.lpm': detail}


class MapPackageTests(unittest.TestCase):
    def test_tracked_maps_reproduce_both_packages(self):
        directory = ROOT / 'sdcard/ostergotland'
        sd, sheets, region_crc = map_files(directory)
        self.assertEqual((sheets, region_crc), (189, 0x546D6E98))
        image = pack_library(directory, VERSION, CAPACITY)
        self.assertEqual(image, pack_library(directory, VERSION, CAPACITY))
        release, flash = verify(image, CAPACITY)
        self.assertEqual(release, VERSION)
        self.assertEqual(len(flash), 192)
        self.assertEqual(sd, {f'maps/a/{name}': data for name, data in flash.items()})
        with TemporaryDirectory() as temp:
            a, b = Path(temp) / 'a.zip', Path(temp) / 'b.zip'
            write_zip(a, sd)
            write_zip(b, sd)
            self.assertEqual(a.read_bytes(), b.read_bytes())
        with self.assertRaisesRegex(ValueError, 'uses .* available'):
            pack_library(directory, VERSION, len(image) - 1)

    def test_regional_trailer_must_be_present_at_the_end(self):
        # A place named URB1 never counts as a settlement trailer.
        base = pack('<4sII8H', b'LPM2', 0, 0, 10, 10, 0, 0, 0, 0, 0, 1)
        base += pack('<HHBB4s', 1, 1, 0, 4, b'URB1')
        urban = pack('<4sH8H', b'URB1', 1, 1, 1, 0, 0, 10, 10, 1, 0)
        self.assertEqual(checked_library(fixture(base + urban).__getitem__)['lpi.lpm'], base + urban)
        for malformed in (base, base + urban[:-1], base + urban + b'\x00'):
            with self.subTest(length=len(malformed)), self.assertRaisesRegex(ValueError, 'URB1'):
                checked_library(fixture(malformed).__getitem__)


if __name__ == '__main__':
    unittest.main()
