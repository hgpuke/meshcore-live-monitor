#!/usr/bin/env python3
"""Build and check the Östergötland LPM2 library from SCB 2025 and a local OSM PBF."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
import shutil
import sqlite3
import struct
import tempfile
import unicodedata
from zlib import crc32

import numpy as np
import osmium
from pyproj import Transformer
from shapely import STRtree, from_wkb, line_merge, make_valid, union_all
from shapely.geometry import MultiLineString, Point, box
from shapely.ops import polygonize, polylabel, transform
from shapely.prepared import prep

from make_map import WORLD, mercator
from make_osm_map import (LINKOPING_PROFILE, ROAD_RANK, SheetBudgetError, area_kind,
                          build_sheet, parts, prepare_level, triangles)

LEVELS = ((185, 1800, 1150), (400, 1150, 720), (630, 760, 470))
FOCUS = {"stångån", "kinda kanal", "motala ström", "göta kanal", "svartån", "storån", "finspångsån"}
DISTRICTS = {"suburb", "quarter", "neighbourhood"}
LOCAL_ROADS = {"unclassified", "residential", "living_street"}
GENERALIZATIONS = (1, 1.35, 1.9, 2.7, 3.8, 5.2, 7.2)
SCB_SOURCE = "https://www.scb.se/vara-tjanster/oppna-data/oppna-geodata/statistiska-tatorter/"
OSM_SOURCE = "https://download.geofabrik.de/europe/sweden.html"
HEADER = struct.Struct("<4sII8H")
URBAN_HEADER = struct.Struct("<4sH")
URBAN_AREA = struct.Struct("<8H")
URBAN_TOLERANCE = {0: 6, 185: 2.4, 400: 1.4, 630: 0.85}
URBAN_CREDIT = (f"Tätortsytor och tätortsnamn: SCB, Statistiska tätorter 2025, CC0 1.0. {SCB_SOURCE}\n"
                "https://creativecommons.org/publicdomain/zero/1.0/\n").encode()


def osm_world(lon, lat, z=None):
    return ((np.asarray(lon) + 180) * WORLD / 360,
            (1 - np.arcsinh(np.tan(np.radians(lat))) / np.pi) * WORLD / 2)


def scb_towns(path):
    """Use SCB's published county prefix and SWEREF 99 TM GeoPackage polygons."""
    with sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True) as db:
        rows = db.execute("""SELECT kod, officielltnamn, befolkning, sp_geometry
                             FROM Tatorter_2025 WHERE kod LIKE '05%' ORDER BY kod""").fetchall()
    if len(rows) != 100 or len({row[0] for row in rows}) != 100:
        raise ValueError(f"Expected 100 unique 2025 localities in SCB county 05, found {len(rows)}")
    convert = Transformer.from_crs(3006, 4326, always_xy=True).transform
    towns = []
    for code, name, population, blob in rows:
        header = 8 + (0, 32, 48, 48, 64)[(blob[3] >> 1) & 7]
        geom = make_valid(transform(lambda x, y: osm_world(*convert(x, y)), from_wkb(blob[header:])))
        towns.append((code, name.removesuffix("_preliminär beteckning"), population, geom))
    return towns


def water_off_coast(lines, domain):
    # OSM coastlines run with land on the left. The projected y-axis points
    # down, so left of a line in numerical coordinates is the water side.
    shores = [part for line in lines for part in parts(line.intersection(domain), "LineString")]
    faces = list(polygonize(union_all([domain.boundary, *shores])))
    if len(faces) < 2:
        raise ValueError("Could not close the OSM coastline within the regional extract")
    tree = STRtree(faces)
    prepared = [prep(face) for face in faces]
    votes = Counter()
    for shore in shores:
        coordinates = list(shore.coords)
        (x, y), (a, b) = max(zip(coordinates, coordinates[1:]),
                              key=lambda segment: math.dist(*segment))
        dx, dy = a - x, b - y
        length = math.hypot(dx, dy)
        if length < 0.1:
            continue
        for sign in (-1, 1):
            point = Point((x+a)/2 - sign*dy/length*0.12, (y+b)/2 + sign*dx/length*0.12)
            for face in tree.query(point):
                if prepared[face].contains(point):
                    votes[int(face)] += sign
    water = [geom for i, geom in enumerate(faces) if votes[i] > 0]
    if not water:
        raise ValueError("No seawater identified from OSM coastlines")
    return water


def display_name(tags):
    name = unicodedata.normalize("NFC", tags.get("name:sv", tags.get("name", ""))).strip()
    if 0 < len(name.encode()) <= 63 and all(32 <= ord(c) <= 126 or 160 <= ord(c) <= 255 or c in "–—’" for c in name):
        return name
    return ""


def osm_features(path, domain, towns):
    areas, lines = defaultdict(list), defaultdict(list)
    coasts, borders, points = [], [], []
    local = prep(union_all([item[3] for item in towns]).buffer(14))
    in_domain = prep(domain)
    factory = osmium.geom.WKBFactory()
    processor = osmium.FileProcessor(path).with_locations().with_areas().with_filter(osmium.filter.EmptyTagFilter())
    for element in processor:
        tags = element.tags
        if element.is_node():
            kind = tags.get("place")
            if kind not in DISTRICTS | {"city", "town", "village", "hamlet"}:
                continue
            name = display_name(tags)
            point = Point(*mercator((element.lon, element.lat), quantize=False))
            if name and in_domain.covers(point):
                points.append((kind, name, point))
        elif element.is_way():
            road, water = tags.get("highway"), tags.get("waterway")
            coast = tags.get("natural") == "coastline"
            if road in ROAD_RANK:
                key = (road, tags.get("ref") or tags.get("name", ""))
            elif road in LOCAL_ROADS and (road == "unclassified" or tags.get("name")):
                key = ("local", tags.get("name", ""))
            elif tags.get("railway") == "rail" and not tags.get("service") and tags.get("usage") != "industrial":
                key = ("rail", "")
            elif water in {"river", "canal", "stream"} and (water != "stream" or tags.get("name")):
                key = (water, tags.get("name", ""))
            elif not coast:
                continue
            try:
                line = transform(osm_world, from_wkb(bytes.fromhex(factory.create_linestring(element))))
            except (osmium.InvalidLocationError, RuntimeError):
                continue
            if not in_domain.intersects(line):
                continue
            if coast:
                coasts.append(line)
            elif key[0] != "local" or local.intersects(line):
                lines[key].extend(parts(line.intersection(domain), "LineString"))
        elif element.is_area():
            category = area_kind(tags)
            unnamed_forest = not category and (tags.get("landuse") == "forest" or tags.get("natural") == "wood")
            if not category and not unnamed_forest:
                continue
            try:
                geom = transform(osm_world, from_wkb(bytes.fromhex(factory.create_multipolygon(element))))
            except (osmium.InvalidLocationError, RuntimeError):
                continue
            if (unnamed_forest and geom.area < 6000) or not in_domain.intersects(geom):
                continue
            for polygon in parts(make_valid(geom), "Polygon"):
                if category == "districts":
                    borders.extend(parts(polygon.boundary.intersection(domain), "LineString"))
                    name = display_name(tags)
                    if name:
                        points.append((tags.get("place"), name, polygon.representative_point()))
                elif not unnamed_forest or polygon.area >= 6000:
                    areas[category or "woods"].append(polygon)
    print(f"OSM: sammanfogar {len(coasts)} kustlinjer och {len(lines)} linjegrupper", flush=True)
    areas["water"].extend(water_off_coast(coasts, domain))
    channels, roads, rails = [], [], []
    for (kind, name), segments in sorted(lines.items()):
        for line in parts(line_merge(MultiLineString(segments)), "LineString"):
            if kind in ROAD_RANK or kind == "local":
                roads.append((ROAD_RANK.get(kind, 5), line))
            elif kind == "rail":
                rails.append(line)
            else:
                channels.append((kind, name, line))
    labels = labels_for(towns, points)
    print(f"OSM: {len(roads)} sammanhängande vägstråk, {len(areas['water'])} vattenytor, {len(labels)} namn", flush=True)
    return areas, channels, roads, rails, borders, labels


def labels_for(towns, points):
    by_name = defaultdict(list)
    for _, name, point in points:
        by_name[name.casefold()].append(point)
    labels = []
    used = defaultdict(list)
    for _, name, population, geom in sorted(towns, key=lambda town: -town[2]):
        inside = [point for point in by_name[name.casefold()] if geom.covers(point)]
        point = min(inside, key=geom.centroid.distance) if inside else geom.representative_point()
        labels.append((0 if population >= 10_000 else 1, name, round(point.x), round(point.y)))
        used[name.casefold()].extend((round(p.x), round(p.y)) for p in [point, *inside])
    ranks = {"city": 0, "town": 1, "village": 1, "hamlet": 2, "suburb": 3, "quarter": 3, "neighbourhood": 2}
    for kind, name, point in sorted(points, key=lambda item: (item[0] == "neighbourhood", item[1], item[2].x, item[2].y)):
        if kind == "hamlet":
            continue
        x, y = round(point.x), round(point.y)
        previous = used[name.casefold()]
        if any((x-a)**2 + (y-b)**2 <= 35**2 for a, b in previous):
            continue
        previous.append((x, y))
        labels.append((ranks[kind], name, x, y))
    return labels


def sheet_labels(labels, mandatory, bounds, scale):
    west, north, east, south = bounds.bounds
    result = []
    separation = 10_000 / scale
    for i, label in enumerate(labels):
        tier, _, x, y = label
        if not (west <= x <= east and north <= y <= south):
            continue
        if i >= mandatory:
            if (tier == 2 and scale == 185) or len(result) >= 200:
                continue
            if any((x-a)**2 + (y-b)**2 < separation**2 for _, _, a, b in result):
                continue
        result.append(label)
    return result


def tile_centers(urban, width, height):
    west, north, east, south = urban.bounds
    useful = prep(urban)
    for y in range(math.floor(north / height), math.ceil(south / height)):
        for x in range(math.floor(west / width), math.ceil(east / width)):
            rect = box(x*width, y*height, (x+1)*width, (y+1)*height)
            if useful.intersects(rect):
                yield x, y, rect.bounds


def layout(urban):
    levels = {}
    for scale, width, height in LEVELS:
        xpad, ypad = math.ceil(240_000 / scale) + 3, math.ceil(144_000 / scale) + 3
        context = urban.buffer(450 if scale <= 400 else 340)
        levels[scale] = [(f"ost-{scale}-{x}-{y}.lpm", box(w-xpad, n-ypad, e+xpad, s+ypad))
                         for x, y, (w, n, e, s) in tile_centers(context, width, height)]
    return levels


def indexed_level(data, scale, factor):
    level = prepare_level(data, scale/1000, FOCUS, scale == LEVELS[0][0], factor, merge_areas=False)
    return tuple(STRtree(list(parts(geom, "Polygon" if i < 2 else "LineString"))) for i, geom in enumerate(level))


def tile_level(indexes, bounds):
    layers = []
    for i, tree in enumerate(indexes):
        selected = tree.geometries[tree.query(bounds)]
        if i < 2:
            layers.append(union_all([geo.intersection(bounds) for geo in selected]))
        else:
            layers.append(MultiLineString(selected.tolist()))
    return layers


def sheet_info(name, data, scale):
    magic, w, n, dx, dy, *_ = HEADER.unpack_from(data)
    assert magic == b"LPM2"
    return name, w, n, w+dx, n+dy, scale, 960, len(data), crc32(data)


def reference_sheets(directory):
    districts = set(json.loads(LINKOPING_PROFILE.read_text())["districts"])
    entries = json.loads((directory / "manifest.json").read_text())["maps"]
    for entry in entries:
        name = entry["file"]
        if not name.startswith("linkoping"):
            continue
        data = bytearray((directory / name).read_bytes())
        _, _, _, _, _, green, wet, borders, rail, road, labels = HEADER.unpack_from(data)
        pos = HEADER.size + 12*(green+wet+borders) + 8*(rail+road)
        for _ in range(labels):
            length = data[pos+5]
            label = data[pos+6:pos+6+length].decode()
            if label in districts:
                data[pos+4] = 3  # Same approved geometry, retain district priority and use the smaller font.
            pos += 6 + length
        assert pos == len(data)
        yield sheet_info(name, data, round(entry["min_scale"]*1000)), data


def urban_sources(towns):
    features = []
    for _, name, population, geometry in sorted(towns, key=lambda town: -town[2]):
        polygon = max(parts(geometry, "Polygon"), key=lambda p: p.area)
        anchor = polylabel(polygon, tolerance=1)
        x, y = round(anchor.x), round(anchor.y)
        if not geometry.covers(Point(x, y)):
            raise ValueError(f"Tätortsankare utanför SCB-gränsen: {name}")
        w, n, e, s = polygon.bounds
        # A readable polygon needs both a useful area and enough pixels across.
        threshold = math.ceil(1000 * max(math.sqrt(16 / polygon.area), 3 / min(e - w, s - n)))
        features.append((name, 0 if population >= 10_000 else 1, x, y, max(1, threshold), geometry))
    return features


def place_entries(data):
    _, _, _, _, _, green, wet, borders, rail, road, labels = HEADER.unpack_from(data)
    start = HEADER.size + 12*(green+wet+borders) + 8*(rail+road)
    end = start
    places = []
    for _ in range(labels):
        x, y, style, length = struct.unpack_from("<HHBB", data, end)
        name = data[end+6:end+6+length].decode()
        places.append((style, name, x, y))
        end += 6 + length
    return start, end, places


def add_urban_layer(data, sources, simplified):
    _, west, north, dx, dy, *_ = HEADER.unpack_from(data)
    limits = box(west, north, west + dx, north + dy)
    place_start, end, old = place_entries(data)
    if end != len(data):
        raise ValueError("Använd ett oförändrat LPM2-baspaket utan tätortslager")
    official = defaultdict(list)
    for name, _, _, _, _, shape in sources:
        official[name.casefold()].append(shape)
    other_labels = [(style, name, x, y) for style, name, x, y in old if not any(
        shape.distance(Point(west + x, north + y)) <= 25
        for shape in official.get(name.casefold(), []))]
    labels = []
    areas = []
    for (name, tier, x, y, threshold, _), geometry in zip(sources, simplified):
        anchor_here = west <= x <= west + dx and north <= y <= north + dy
        shapes = triangles(parts(geometry.intersection(limits), "Polygon")) if geometry.intersects(limits) else []
        shapes.sort(key=lambda shape: (min(p[1] for p in shape), min(p[0] for p in shape)))
        if not shapes and not anchor_here:
            continue
        anchor = (x - west, y - north) if anchor_here else (65535, 65535)
        if anchor_here:
            labels.append((tier | 0x80, name, *anchor))
        local = [value for shape in shapes for a, b in shape for value in (a - west, b - north)]
        xs, ys = local[::2], local[1::2]
        bbox = (min(xs), min(ys), max(xs), max(ys)) if local else (0, 0, 0, 0)
        areas.append(URBAN_AREA.pack(*anchor, *bbox, threshold, len(shapes))
                     + struct.pack(f"<{len(local)}H", *local))
    if not areas:
        return data
    labels.extend(other_labels)
    if len(labels) > 200:
        raise ValueError("För många ortnamn på kartbladet")
    # Keep every existing OSM/Natural Earth shape byte-for-byte.
    output = bytearray(data[:place_start])
    struct.pack_into("<H", output, HEADER.size - 2, len(labels))
    for style, name, x, y in labels:
        encoded = name.encode()
        output.extend(struct.pack("<HHBB", x, y, style, len(encoded)) + encoded)
    output.extend(URBAN_HEADER.pack(b"URB1", len(areas)))
    output.extend(b"".join(areas))
    return output


def enhance_library(source, destination, towns):
    _, *rows = (source / "library.txt").read_text().splitlines()
    sources = urban_sources(towns)
    simplified = {scale: [shape.simplify(error, preserve_topology=True) for *_, shape in sources]
                  for scale, error in URBAN_TOLERANCE.items()}
    license = (source / "MAP-LICENSE.txt").read_bytes() + URBAN_CREDIT
    regional = add_urban_layer((source / "lpi.lpm").read_bytes(), sources, simplified[0])
    (destination / "MAP-LICENSE.txt").write_bytes(license)
    (destination / "lpi.lpm").write_bytes(regional)
    entries = []
    for row in rows:
        name, _, _, _, _, minimum, *_ = row.split()
        data = add_urban_layer((source / name).read_bytes(), sources, simplified[int(minimum)])
        (destination / name).write_bytes(data)
        entries.append(sheet_info(name, data, int(minimum)))
    (destination / "library.txt").write_text(f"LPM2-LIBRARY 2 {len(entries)} {len(license)} {crc32(license)} "
                                             f"{len(regional)} {crc32(regional)}\n" +
                                             "".join(" ".join(map(str, entry)) + "\n" for entry in entries))


def verify_urban(data, anchors):
    _, end, labels = place_entries(data)
    if end == len(data):
        return set()
    _, west, north, dx, dy, *_ = HEADER.unpack_from(data)
    magic, count = URBAN_HEADER.unpack_from(data, end)
    assert magic == b"URB1" and 0 < count <= 100
    end += URBAN_HEADER.size
    names = {(x, y): name for style, name, x, y in labels if style & 0x80}
    covered = set()
    for _ in range(count):
        x, y, w, n, e, s, scale, triangles_count = URBAN_AREA.unpack_from(data, end)
        end += URBAN_AREA.size
        assert 0 < scale and 0 <= w <= e <= dx and 0 <= n <= s <= dy
        if (x, y) != (65535, 65535):
            name = names.pop((x, y))
            assert (name, x + west, y + north) in anchors
            assert triangles_count > 0
            covered.add((name, x + west, y + north))
        for a, b in struct.iter_unpack("<HH", data[end:end + 12*triangles_count]):
            assert w <= a <= e and n <= b <= s
        end += 12*triangles_count
    assert end == len(data) and not names
    return covered


def verify(directory, towns):
    header, *rows = (directory / "library.txt").read_text().splitlines()
    magic, version, count, license_size, license_crc, regional_size, regional_crc = header.split()
    license = (directory / "MAP-LICENSE.txt").read_bytes()
    regional = (directory / "lpi.lpm").read_bytes()
    assert (magic, version, int(count), int(license_size), int(license_crc)) == (
        "LPM2-LIBRARY", "2", len(rows), len(license), crc32(license))
    assert regional[:4] == b"LPM2" and (int(regional_size), int(regional_crc)) == (len(regional), crc32(regional))
    sheets = defaultdict(list)
    paths = set()
    names = defaultdict(set)
    anchors = {(name, x, y) for name, _, x, y, _, _ in urban_sources(towns)}
    urban = {0: verify_urban(regional, anchors)}
    for row in rows:
        name, *numbers = row.split()
        w, n, e, s, scale, maximum, size, crc = map(int, numbers)
        assert name not in paths
        paths.add(name)
        data = (directory / name).read_bytes()
        assert sheet_info(name, data, scale) == (name, w, n, e, s, scale, maximum, size, crc)
        xr, yr = 240_000/scale + 1, 144_000/scale + 1
        sheets[scale].append(box(w+xr, n+yr, e-xr, s-yr))
        _, end, labels = place_entries(data)
        names[scale].update(name for _, name, _, _ in labels)
        if end != size:
            urban.setdefault(scale, set()).update(verify_urban(data, anchors))
    uncovered = []
    for scale, *_ in LEVELS:
        coverage = prep(union_all(sheets[scale]))
        uncovered.extend((name, scale) for _, name, _, shape in towns if not coverage.covers(shape))
    official = {town[1] for town in towns}
    missing_names = [(scale, sorted(official - names[scale])) for scale, *_ in LEVELS if official - names[scale]]
    if uncovered or missing_names:
        raise ValueError(f"Uncovered localities: {uncovered}; missing labels: {sorted(missing_names)}")
    if paths | {"lpi.lpm"} != {path.name for path in directory.glob("*.lpm")}:
        raise ValueError("Unexpected map files in package")
    print(f"SCB: {len(towns)}/{len(towns)} tätorter täckta på tre nivåer med ortnamn. {len(paths)} kartblad.", flush=True)
    if any(urban.values()):
        assert all(urban.get(scale) == anchors for scale in [0, *(level[0] for level in LEVELS)])
        print(f"SCB: {len(anchors)} polygoner med förankrade namn i regionkartan och på varje detaljnivå.", flush=True)
    return len(paths)


def write_library(args, towns, directory):
    urban = union_all([row[3] for row in towns])
    levels = layout(urban)
    domain = union_all([shape for sheets in levels.values() for _, shape in sheets]).envelope.buffer(12).envelope
    license = ("© OpenStreetMap contributors. Derived LPM2 database under ODbL 1.0.\n"
               "https://www.openstreetmap.org/copyright\nhttps://opendatacommons.org/licenses/odbl/1-0/\n"
               f"Source extract: Geofabrik, {args.osm_date}. {OSM_SOURCE}\n"
               "Linköping reference: OSM snapshot 2026-12-10, preserved LPM2 geometry from revision 8c772fc.\n"
               f"Settlement coverage and statistical names: SCB, Statistiska tätorter 2025, CC0 1.0. {SCB_SOURCE}\n"
               "https://creativecommons.org/publicdomain/zero/1.0/\n"
               "Drawn district boundaries come from OSM place polygons. SCB polygons define coverage.\n"
               "Regional fallback lpi.lpm: Made with Natural Earth, public domain.\n"
               "https://www.naturalearthdata.com/about/terms-of-use/\n").encode()
    regional = args.region_map.read_bytes()
    if regional[:4] != b"LPM2":
        raise ValueError("Invalid LPM2 regional fallback")
    (directory / "MAP-LICENSE.txt").write_bytes(license)
    (directory / "lpi.lpm").write_bytes(regional)
    reference, generated, stats = [], [], []
    for info, binary in reference_sheets(args.linkoping):
        (directory / info[0]).write_bytes(binary)
        reference.append(info)
    if len(reference) != 9:
        raise ValueError("The approved Linköping reference package must contain nine sheets")
    print(f"Bearbetar OSM för {sum(map(len, levels.values()))} kartblad", flush=True)
    features = osm_features(args.pbf, domain, towns)
    for scale, tiles in levels.items():
        indexes = {}
        counts = Counter()
        for name, bounds in tiles:
            names = sheet_labels(features[-1], len(towns), bounds, scale)
            for factor in GENERALIZATIONS:
                if factor not in indexes:
                    indexes[factor] = indexed_level(features, scale, factor)
                try:
                    _, binary, metric = build_sheet(name, bounds, tile_level(indexes[factor], bounds), names,
                                                     scale/1000, 0.96, args.osm_date, args.heap, verbose=False)
                    break
                except SheetBudgetError as error:
                    if factor == GENERALIZATIONS[-1]:
                        raise error
            counts[factor] += 1
            stats.append(metric)
            (directory / name).write_bytes(binary)
            generated.append(sheet_info(name, binary, scale))
        print(f"Skala {scale/1000}: {len(tiles)} blad, förenkling {sorted(counts.items())}", flush=True)
    # Prefer the highest eligible level. The approved Linköping geometry wins at its own level.
    infos = sorted(reference + generated, key=lambda x: (-x[5], not x[0].startswith("linkoping"),
                                                          (x[3]-x[1])*(x[4]-x[2]), x[0]))
    (directory / "library.txt").write_text(f"LPM2-LIBRARY 2 {len(infos)} {len(license)} {crc32(license)} "
                                         f"{len(regional)} {crc32(regional)}\n" +
                                         "".join(" ".join(map(str, info)) + "\n" for info in infos))
    print("Max RAM för genererade blad (beständigt fönster, inläsning, inläsning med marginal): "
          + "/".join(str(max(group)) for group in zip(*stats)) + " B", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scb", type=Path, required=True)
    parser.add_argument("--pbf", type=Path)
    parser.add_argument("--osm-date", required=False)
    parser.add_argument("--linkoping", type=Path, default=Path("sdcard/maps"))
    parser.add_argument("--region-map", type=Path, default=Path("data/lpi.lpm"))
    parser.add_argument("--output", type=Path, default=Path("sdcard/ostergotland"))
    parser.add_argument("--heap", type=int, default=52*1024)
    parser.add_argument("--verify-only", action="store_true")
    parser.add_argument("--urban-from", type=Path, help="Reuse a base map library and add the SCB settlement layer")
    args = parser.parse_args()
    towns = scb_towns(args.scb)
    if args.verify_only:
        verify(args.output, towns)
        return
    if not args.urban_from and (not args.pbf or not args.osm_date):
        parser.error("--pbf and --osm-date are required to build the package")
    args.output.parent.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(prefix="maps-", dir=args.output.parent) as temp:
        directory = Path(temp)
        if args.urban_from:
            if args.urban_from.resolve() == args.output.resolve():
                parser.error("--urban-from and --output must be separate")
            enhance_library(args.urban_from, directory, towns)
        else:
            write_library(args, towns, directory)
        verify(directory, towns)
        args.output.mkdir(exist_ok=True)
        for path in directory.iterdir():
            shutil.copyfile(path, args.output / path.name)
        verify(args.output, towns)
    print(f"{args.output}: {sum(path.stat().st_size for path in args.output.iterdir())} B")


if __name__ == "__main__":
    main()
