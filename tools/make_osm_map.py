#!/usr/bin/env python3
"""Build a detailed LPM2 map and update the SD-card manifest from an OSM extract."""
import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
import re
import struct
from urllib.parse import urlencode
from urllib.request import Request, urlopen

import numpy as np
from shapely import constrained_delaunay_triangles, line_merge, make_valid, union_all
from shapely.geometry import GeometryCollection, LineString, MultiLineString, Polygon, box
from shapely.ops import polygonize

from make_map import WORLD, mercator

ENDPOINT = "https://ovp.dresel.systems/api/interpreter"
BBOX = (15.10, 58.27, 16.07, 58.57)
PLACE_RANK = {name: rank for rank, name in enumerate(
    ("city", "town", "village", "suburb", "quarter", "neighbourhood"))}
ROAD_RANK = {name: rank for rank, name in enumerate(
    ("motorway", "trunk", "primary", "secondary", "tertiary"))}
GREEN = {"park", "nature_reserve", "recreation_ground"}
LINKOPING_PROFILE = Path(__file__).with_name("linkoping-map.json")


def query(bounds, anchors=(), water_relations=()):
    west, south, east, north = bounds
    # Also find lakes whose shoreline lies outside a local map. Output whole
    # members so the rings can be assembled before clipping to a sheet.
    water_bbox = f"({max(-85, south-.12)},{max(-180, west-.2)},{min(85, north+.12)},{min(180, east+.2)})"
    anchor_query = f"way(id:{','.join(map(str, anchors))});" if anchors else ""
    water_query = f"relation(id:{','.join(map(str, water_relations))});" if water_relations else ""
    return f"""[out:json][timeout:90][bbox:{south},{west},{north},{east}];
(
  node["place"~"^(city|town|village|suburb|quarter|neighbourhood)$"]["name"];
  way["highway"~"^(motorway|trunk|primary|secondary|tertiary)$"];
  way["railway"="rail"]["service"!~"."]["usage"!="industrial"];
  way["waterway"~"^(river|canal|stream)$"];
  way["natural"="water"]{water_bbox};
  relation["type"="multipolygon"]["natural"="water"]{water_bbox};
  way["waterway"="riverbank"];
  relation["type"="multipolygon"]["waterway"="riverbank"];
  way["leisure"~"^(park|nature_reserve|recreation_ground)$"];
  relation["type"="multipolygon"]["leisure"~"^(park|nature_reserve|recreation_ground)$"];
  way["landuse"="recreation_ground"];
  way["landuse"="forest"]["name"];
  relation["type"="multipolygon"]["landuse"="forest"]["name"];
  way["natural"="wood"]["name"];
  relation["type"="multipolygon"]["natural"="wood"]["name"];
  way["place"~"^(suburb|quarter|neighbourhood)$"]["name"];
  relation["place"~"^(suburb|quarter|neighbourhood)$"]["name"];
  nwr["boundary"="place"]["place"~"^(suburb|quarter|neighbourhood)$"]["name"];
  {anchor_query}
  {water_query}
);
out geom;
"""


def fetch(bounds, endpoint, profile):
    request = Request(endpoint, data=urlencode({"data": query(bounds, profile.get("anchors", {}).values(),
                                                                profile.get("water_relations", []))}).encode(),
                      headers={"User-Agent": "MeshCoreLiveMonitor/0.2 (regional OSM map generator)"})
    with urlopen(request, timeout=120) as response:
        return json.load(response)


def parts(geometry, kind):
    if geometry.is_empty:
        return
    if geometry.geom_type == kind:
        yield geometry
    elif hasattr(geometry, "geoms"):
        for member in geometry.geoms:
            yield from parts(member, kind)


def lonlat(x, y):
    return x * 360 / WORLD - 180, math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * y / WORLD))))


def way_coords(element):
    geometry = element.get("geometry", ())
    # An out geom(...) response may contain gaps. Do not join their endpoints.
    if any(p is None for p in geometry):
        return []
    return [mercator((p["lon"], p["lat"]), quantize=False) for p in geometry]


def area_kind(tags):
    if tags.get("place") in {"suburb", "quarter", "neighbourhood"} and tags.get("name"):
        return "districts"
    if tags.get("natural") == "water" or tags.get("waterway") == "riverbank":
        return "water"
    if tags.get("leisure") in GREEN or tags.get("landuse") == "recreation_ground":
        return "parks"
    if tags.get("name") and (tags.get("landuse") == "forest" or tags.get("natural") == "wood"):
        return "parks"
    return None


def extract(elements, limits, profile):
    areas = defaultdict(list)
    district_edges = []
    water_labels = []
    required_water = set(profile.get("water_relations", []))

    def store_area(category, geometry):
        for p in parts(make_valid(geometry), "Polygon"):
            if category == "districts":
                # Clip the boundary itself so the extract edge never becomes a border.
                district_edges.extend(parts(p.boundary.intersection(limits), "LineString"))
            else:
                # Simplify the complete polygon at each detail level, then clip to sheets.
                if p.intersects(limits):
                    areas[category].append(p)

    member_ids = set()
    for element in elements:
        if element["type"] != "relation":
            continue
        category = area_kind(element.get("tags", {}))
        if not category:
            continue
        rings = defaultdict(list)
        for member in element["members"]:
            if member["type"] != "way" or member.get("role") not in ("", None, "outer", "inner"):
                continue
            points = way_coords(member)
            if len(points) >= 2:
                rings[member.get("role") or "outer"].append(LineString(points))
        outer = union_all(list(polygonize(rings["outer"])))
        if not outer.is_empty:
            inner = union_all(list(polygonize(rings["inner"])))
            polygon = outer.difference(inner)
            store_area(category, polygon)
            member_ids.update(m["ref"] for m in element["members"] if m["type"] == "way")
            if element["id"] in required_water and polygon.intersects(limits):
                required_water.remove(element["id"])
                center = polygon.intersection(limits).representative_point()
                water_labels.append((element["tags"]["name"], center.x, center.y))
    if required_water:
        raise ValueError(f"Missing water polygons: {sorted(required_water)}")

    lines = defaultdict(list)
    labels = []
    districts = {name.casefold() for name in profile.get("districts", [])}
    anchors = {osm_id: name for name, osm_id in profile.get("anchors", {}).items()}

    def add_label(name, x, y, rank):
        if (0 < len(name.encode()) <= 63 and limits.bounds[0] <= x <= limits.bounds[2]
                and limits.bounds[1] <= y <= limits.bounds[3]):
            priority = 0 if rank <= 1 else 1 if name.casefold() in districts else 2 if rank == 2 else 3
            labels.append((priority, rank, name, x, y))

    for element in elements:
        tags = element.get("tags", {})
        if element["type"] == "node":
            rank = PLACE_RANK.get(tags.get("place"))
            name = tags.get("name:sv", tags.get("name", "")).strip()
            if rank is not None:
                add_label(name, *mercator((element["lon"], element["lat"]), quantize=False), rank)
            continue
        if element["type"] != "way":
            continue
        points = way_coords(element)
        if len(points) < 2:
            continue
        if element["id"] in anchors and len(points) >= 4 and points[0] == points[-1]:
            point = Polygon(points).representative_point()
            add_label(anchors[element["id"]], point.x, point.y, len(PLACE_RANK))
        category = area_kind(tags)
        if category and len(points) >= 4 and points[0] == points[-1] and element["id"] not in member_ids:
            store_area(category, Polygon(points))
        road = tags.get("highway")
        waterway = tags.get("waterway")
        if road in ROAD_RANK:
            # Tertiaries with names supply urban main streets. Leave farm and local roads out.
            if road == "tertiary" and not (tags.get("name") or tags.get("ref")):
                continue
            key = road, tags.get("ref") or tags.get("name", "")
        elif tags.get("railway") == "rail":
            key = "rail", ""
        elif waterway in {"river", "canal", "stream"}:
            if waterway == "stream" and not tags.get("name"):
                continue
            key = waterway, tags.get("name", "")
        else:
            continue
        lines[key].extend(parts(LineString(points).intersection(limits), "LineString"))

    roads, rails, streams = [], [], []
    for (kind, name), group in sorted(lines.items()):
        for line in parts(line_merge(MultiLineString(group)), "LineString"):
            if kind in ROAD_RANK:
                roads.append((ROAD_RANK[kind], line))
            elif kind == "rail":
                rails.append(line)
            else:
                streams.append((kind, name, line))

    for name, x, y in water_labels:
        add_label(name, x, y, PLACE_RANK["village"])
    names = []
    seen = set()
    for priority, _, name, x, y in sorted(labels):
        if name.casefold() in seen:
            continue
        seen.add(name.casefold())
        names.append((0 if priority == 0 else 2 if priority == 3 else 1, name, round(x), round(y)))
    if missing := districts - seen:
        raise ValueError(f"Missing district label points: {', '.join(sorted(missing))}")
    return areas, streams, roads, rails, district_edges, names


def triangles(polygons):
    shapes = []
    for p in polygons:
        for triangle in constrained_delaunay_triangles(p).geoms:
            points = tuple((round(x), round(y)) for x, y in list(triangle.exterior.coords)[:3])
            (ax, ay), (bx, by), (cx, cy) = points
            if (bx - ax) * (cy - ay) != (by - ay) * (cx - ax):
                shapes.append(points)
    return sorted(shapes)


def segments(lines):
    result = set()
    for line in lines:
        points = [(round(x), round(y)) for x, y in line.coords]
        result.update(tuple(sorted((a, b))) for a, b in zip(points, points[1:]) if a != b)
    return sorted(result)


def prepare_level(data, scale, focus, overview, generalization=1, merge_areas=True):
    areas, streams, roads, rails, districts, _ = data
    tolerance = (3.4 if overview else 2.5 if scale < 0.6 else 1.8) / scale * (1 + (generalization - 1) / 4)

    def area_layer(kind, pixels):
        polygons = []
        for p in areas[kind]:
            if p.area * scale**2 < pixels * generalization ** (2 if kind == "woods" else 1):
                continue
            holes = [hole for hole in p.interiors if Polygon(hole).area * scale**2 >= 3 * generalization]
            polygons.append(Polygon(p.exterior, holes))
        if not merge_areas:
            error = tolerance * (2.8 if kind == "woods" else 1)
            return GeometryCollection([p.simplify(error, preserve_topology=True) for p in polygons])
        return union_all(polygons).simplify(tolerance, preserve_topology=True)

    def lines(items):
        return MultiLineString([line.simplify(tolerance) for line in items])

    green = area_layer("parks", 40 if overview else 26)
    if not merge_areas:
        woods = area_layer("woods", 600 if overview else 420)
        green = GeometryCollection([green, woods])
    wet = area_layer("water", 32 if overview else 16)
    channels = lines(line for kind, name, line in streams if name.casefold() in focus
                     or line.length * scale >= (36 if kind == "stream" else 12) * generalization)
    borders = lines(districts)
    rail = lines(line for line in rails if line.length * scale >= 5)
    lengths = (4, 4, 7, 18, 68, math.inf) if overview else (4, 4, 6, 10, 32 if scale < 0.6 else 20, 38 if scale < 0.6 else 21)
    major = lines(line for rank, line in roads if line.length * scale >=
                  lengths[rank] * (1 if rank <= 2 else generalization))
    return green, wet, channels, borders, rail, major


def layers_for(level, limits):
    green, wet, channels, borders, rail, roads = level
    green = triangles(parts(green.intersection(limits), "Polygon"))
    wet = triangles(parts(wet.intersection(limits), "Polygon"))
    channels = segments(parts(channels.intersection(limits), "LineString"))
    borders = segments(parts(borders.intersection(limits), "LineString"))
    rail = segments(parts(rail.intersection(limits), "LineString"))
    roads = segments(parts(roads.intersection(limits), "LineString"))
    # Degenerate LPM2 triangles encode waterways (a,b,b) and district borders (a,a,b).
    return [green, wet, [(a, b, b) for a, b in channels] + [(a, a, b) for a, b in borders], rail, roads]


def detail_sheets(limits, columns, rows, scale):
    west, north, east, south = map(int, limits.bounds)
    # Adjacent sheets overlap by a full viewport at their lowest scale.
    # The firmware can therefore select one complete sheet for any view.
    xpad, ypad = math.ceil(240 / scale) + 2, math.ceil(144 / scale) + 2
    for col in range(columns):
        for row in range(rows):
            yield col, row, box(max(west, west + (east-west)*col//columns - xpad),
                                max(north, north + (south-north)*row//rows - ypad),
                                min(east, west + (east-west)*(col+1)//columns + xpad),
                                min(south, north + (south-north)*(row+1)//rows + ypad))


def viewport_heap(layers, labels, limits, scale, margin, resident=False):
    # Bound the references the firmware would read for any viewport center.
    # Count against whole 16-world-unit cells, including centers between grid points.
    west, north, east, south = limits.bounds
    rx, ry = 240 / scale, 144 / scale
    x0, y0 = west + rx, north + ry
    step = 16
    cols = max(1, math.ceil((east - rx - x0) / step))
    rows = max(1, math.ceil((south - ry - y0) / step))
    grid = np.zeros((rows + 1, cols + 1), dtype=np.int32)
    rx += margin / scale
    ry += margin / scale

    def add(xs, ys, cost):
        x1 = max(0, math.floor((min(xs) - rx - x0) / step))
        y1 = max(0, math.floor((min(ys) - ry - y0) / step))
        x2 = min(cols, math.floor((max(xs) + rx - x0) / step) + 1)
        y2 = min(rows, math.floor((max(ys) + ry - y0) / step) + 1)
        if x1 >= x2 or y1 >= y2:
            return
        grid[y1, x1] += cost
        grid[y1, x2] -= cost
        grid[y2, x1] -= cost
        grid[y2, x2] += cost

    vertices = {}
    for layer in layers:
        for shape in layer:
            xs, ys = zip(*shape)
            add(xs, ys, (2 if resident else 8) * len(shape))
            a, b, c, d = min(xs), min(ys), max(xs), max(ys)
            # A vertex participates whenever any incident shape intersects the window.
            for point in shape:
                old = vertices.get(point)
                vertices[point] = (min(a, old[0]), min(b, old[1]), max(c, old[2]), max(d, old[3])) if old else (a, b, c, d)
    for a, b, c, d in vertices.values():
        add((a, c), (b, d), 8)
    for _, name, x, y in labels:
        add((x,), (y,), (36 + len(name.encode())) if resident else 128)
    return int(grid.cumsum(axis=0).cumsum(axis=1).max()) + (0 if resident else 12 * 1024)


class SheetBudgetError(ValueError):
    pass


def build_sheet(file, limits, level, labels, scale, max_scale, date, headroom, verbose=True):
    west, north, east, south = map(int, limits.bounds)
    layers = layers_for(level, limits)
    labels = [place for place in labels if west <= place[2] <= east and north <= place[3] <= south]
    refs = sum(len(shape) for layer in layers for shape in layer)
    check_bytes = viewport_heap(layers, labels, limits, scale, 2)
    if check_bytes > headroom or len(labels) > 200 or sum(map(len, layers)) > 30000:
        raise SheetBudgetError(f"{file}: {len(labels)} labels, {check_bytes} B viewport load headroom. "
                               "Change the detail level or increase the available heap.")
    padded_bytes = viewport_heap(layers, labels, limits, scale, 16)
    resident_bytes = viewport_heap(layers, labels, limits, scale, 16, resident=True)
    binary = bytearray(struct.pack("<4sII8H", b"LPM2", west, north, east-west, south-north,
                                   *(len(group) for group in layers), len(labels)))
    for layer in layers:
        for shape in layer:
            points = [v for x, y in shape for v in (x-west, y-north)]
            binary += struct.pack("<" + "H"*len(points), *points)
    for tier, name, x, y in labels:
        text = name.encode()
        binary += struct.pack("<HHBB", x-west, y-north, tier, len(text)) + text
    w, s = lonlat(west, south)
    e, n = lonlat(east, north)
    entry = {"file": file, "bounds": [w, s, e, n], "min_scale": scale, "max_scale": max_scale,
             "source_date": date}
    if verbose:
        print(f"{file}: {len(binary)} B, {refs} refs, {len(labels)} labels, "
              f"{resident_bytes} B resident viewport incl. labels, {check_bytes}/{padded_bytes} B viewport headroom")
    return entry, binary, (resident_bytes, check_bytes, padded_bytes)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bbox", nargs=4, type=float, default=BBOX, metavar=("WEST", "SOUTH", "EAST", "NORTH"))
    parser.add_argument("--name", default="linkoping")
    parser.add_argument("--output", type=Path, default=Path("sdcard/maps"))
    parser.add_argument("--endpoint", default=ENDPOINT)
    parser.add_argument("--overpass-json", type=Path, help="Reuse a response from the same bounding box")
    parser.add_argument("--min-scale", type=float, default=0.185)
    parser.add_argument("--max-scale", type=float, default=0.96)
    parser.add_argument("--waterway", action="append", help="Prioritize a named river or canal (repeatable)")
    parser.add_argument("--profile", type=Path, help="District names, OSM anchors and detail levels")
    parser.add_argument("--max-load-heap", type=int, default=52 * 1024, help="Available ESP32 heap before loading a sheet window")
    args = parser.parse_args()
    w, s, e, n = args.bbox
    if not (-180 <= w < e <= 180 and -85 <= s < n <= 85 and (e-w)*(n-s) <= 0.3):
        parser.error("Use a bounded local geographic area")
    if not re.fullmatch(r"[a-z0-9_-]{1,48}", args.name) or args.name == "lpi":
        parser.error("Use a detail name made of lowercase letters, digits, hyphens or underscores")
    if not 0 < args.min_scale <= args.max_scale <= 0.96 or args.max_load_heap < 12 * 1024:
        parser.error("Invalid scale range or heap budget")
    profile_path = args.profile or (LINKOPING_PROFILE if args.name == "linkoping" else None)
    profile = json.loads(profile_path.read_text()) if profile_path else {}
    raw = json.loads(args.overpass_json.read_bytes()) if args.overpass_json else fetch(args.bbox, args.endpoint, profile)
    if raw.get("remark") or not raw.get("elements"):
        raise ValueError(f"Incomplete Overpass response: {raw.get('remark', 'no elements')}")
    limits = box(*mercator((w, n)), *mercator((e, s)))
    data = extract(raw["elements"], limits, profile)
    focus = {name.casefold() for name in (args.waterway or profile.get("waterways", []))}
    date = raw.get("osm3s", {}).get("timestamp_osm_base", "")
    overview = prepare_level(data, args.min_scale, focus, True)
    sheets = [(args.name + ".lpm", limits, overview, args.min_scale)]
    for i, config in enumerate(profile.get("detail_levels", []), start=1):
        cols, rows = config["grid"]
        scale = config["scale"]
        if not (1 <= cols and 1 <= rows and 1 < cols * rows <= 15 and args.min_scale < scale <= args.max_scale):
            parser.error("Invalid profile detail grid or scale")
        detail = prepare_level(data, scale, focus, False)
        sheets += [(f"{args.name}-d{i}-{x+1}-{y+1}.lpm", bounds, detail, scale)
                   for x, y, bounds in detail_sheets(limits, cols, rows, scale)]
    output = args.output
    manifest_path = output / "manifest.json"
    manifest = json.loads(manifest_path.read_text()) if manifest_path.exists() else {"version": 1, "maps": []}
    if manifest["version"] != 1:
        raise ValueError("Unsupported manifest version")
    prefix = re.compile(re.escape(args.name) + r"(?:-d[0-9]+-[0-9]+-[0-9]+)?\.lpm")
    other = [old for old in manifest["maps"] if not prefix.fullmatch(old["file"])]
    if len(other) + len(sheets) > 16 or any(len(file) > 56 for file, *_ in sheets):
        raise ValueError("Too many map sheets in the manifest or file name too long")
    built = [build_sheet(file, bounds, level, data[-1], scale, args.max_scale, date, args.max_load_heap)
             for file, bounds, level, scale in sheets]
    output.mkdir(parents=True, exist_ok=True)
    for entry, binary, _ in built:
        (output / entry["file"]).write_bytes(binary)
    manifest["maps"] = other + [entry for entry, _, _ in built]
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
    (output / "MAP-LICENSE.txt").write_text(
        "© OpenStreetMap contributors\n"
        "Derived LPM2 detail data under the Open Database License (ODbL) 1.0.\n"
        "https://www.openstreetmap.org/copyright\n"
        "https://opendatacommons.org/licenses/odbl/1-0/\n"
        "Source snapshot dates are recorded in manifest.json.\n"
        "The derived database consists of the accompanying LPM2 files.\n"
        "Boundary lines come from actual OSM suburb, quarter or neighbourhood areas.\n"
    )


if __name__ == "__main__":
    main()
