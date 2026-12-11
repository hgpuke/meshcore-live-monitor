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

from shapely import constrained_delaunay_triangles, line_merge, make_valid, union_all
from shapely.geometry import LineString, MultiLineString, Polygon, box
from shapely.ops import polygonize

from make_map import WORLD, mercator

ENDPOINT = "https://ovp.dresel.systems/api/interpreter"
BBOX = (15.10, 58.27, 16.07, 58.57)
PLACE_RANK = {name: rank for rank, name in enumerate(
    ("city", "town", "village", "suburb", "quarter", "neighbourhood", "hamlet"))}
ROAD_RANK = {name: rank for rank, name in enumerate(
    ("motorway", "trunk", "primary", "secondary", "tertiary"))}
GREEN = {"park", "nature_reserve", "recreation_ground"}


def query(bounds):
    west, south, east, north = bounds
    return f"""[out:json][timeout:90][bbox:{south},{west},{north},{east}];
(
  node["place"~"^(city|town|village|suburb|quarter|neighbourhood|hamlet)$"]["name"];
  way["highway"~"^(motorway|trunk|primary|secondary|tertiary)$"];
  way["railway"="rail"]["service"!~"."]["usage"!="industrial"];
  way["waterway"~"^(river|canal|stream)$"];
  way["natural"="water"];
  relation["type"="multipolygon"]["natural"="water"];
  way["waterway"="riverbank"];
  relation["type"="multipolygon"]["waterway"="riverbank"];
  way["leisure"~"^(park|nature_reserve|recreation_ground)$"];
  relation["type"="multipolygon"]["leisure"~"^(park|nature_reserve|recreation_ground)$"];
  way["landuse"="recreation_ground"];
  way["place"~"^(suburb|quarter|neighbourhood)$"]["name"];
  relation["place"~"^(suburb|quarter|neighbourhood)$"]["name"];
  nwr["boundary"="place"]["place"~"^(suburb|quarter|neighbourhood)$"]["name"];
);
out geom;
"""


def fetch(bounds, endpoint):
    request = Request(endpoint, data=urlencode({"data": query(bounds)}).encode(),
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


def way_coords(element):
    return [mercator((p["lon"], p["lat"])) for p in element.get("geometry", ()) if p is not None]


def area_kind(tags):
    if tags.get("place") in {"suburb", "quarter", "neighbourhood"} and tags.get("name"):
        return "districts"
    if tags.get("natural") == "water" or tags.get("waterway") == "riverbank":
        return "water"
    if tags.get("leisure") in GREEN or tags.get("landuse") == "recreation_ground":
        return "parks"
    return None


def extract(elements, limits, metres):
    areas = defaultdict(list)
    district_edges = []

    def store_area(category, geometry):
        for p in parts(make_valid(geometry), "Polygon"):
            if category == "districts":
                # Clip the boundary itself so the extract edge never becomes a border.
                district_edges.extend(parts(p.boundary.intersection(limits), "LineString"))
            else:
                areas[category].extend(parts(p.intersection(limits), "Polygon"))

    member_ids = set()
    for element in elements:
        if element["type"] != "relation":
            continue
        category = area_kind(element.get("tags", {}))
        if not category:
            continue
        rings = defaultdict(list)
        for member in element["members"]:
            points = way_coords(member)
            if len(points) >= 2:
                rings[member.get("role") or "outer"].append(LineString(points))
        outer = union_all(list(polygonize(rings["outer"])))
        if not outer.is_empty:
            inner = union_all(list(polygonize(rings["inner"])))
            store_area(category, outer.difference(inner))
            member_ids.update(m["ref"] for m in element["members"] if m["type"] == "way")

    lines = defaultdict(list)
    labels = []
    for element in elements:
        tags = element.get("tags", {})
        if element["type"] == "node":
            rank = PLACE_RANK.get(tags.get("place"))
            name = tags.get("name:sv", tags.get("name", "")).strip()
            if rank is not None and 0 < len(name.encode()) <= 63:
                x, y = mercator((element["lon"], element["lat"]))
                if limits.bounds[0] <= x <= limits.bounds[2] and limits.bounds[1] <= y <= limits.bounds[3]:
                    labels.append((rank, name, x, y))
            continue
        if element["type"] != "way":
            continue
        points = way_coords(element)
        if len(points) < 2:
            continue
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
                if line.length * metres >= (500 if kind == "tertiary" else 140):
                    roads.append((ROAD_RANK[kind], line))
            elif kind == "rail":
                if line.length * metres >= 180:
                    rails.append(line)
            elif line.length * metres >= (800 if kind == "stream" else 150):
                streams.append((kind, name, line))

    water = union_all([p for p in areas["water"] if p.area * metres**2 >= 5500])
    parks = union_all([p for p in areas["parks"] if p.area * metres**2 >= 35000])
    names = []
    seen = set()
    for rank, name, x, y in sorted(labels):
        if name.casefold() in seen or any((x-a)**2 + (y-b)**2 < (210/metres)**2 for _, _, a, b in names):
            continue
        seen.add(name.casefold())
        names.append((rank, name, x, y))
        if len(names) == 44:
            break
    return parks, water, streams, roads, rails, district_edges, names


def triangles(geometry, tolerance):
    shapes = []
    for p in parts(make_valid(geometry.simplify(tolerance, preserve_topology=True)), "Polygon"):
        for triangle in constrained_delaunay_triangles(p).geoms:
            points = tuple((round(x), round(y)) for x, y in list(triangle.exterior.coords)[:3])
            if len(set(points)) == 3:
                (ax, ay), (bx, by), (cx, cy) = points
                if (bx - ax) * (cy - ay) != (by - ay) * (cx - ax):
                    shapes.append(points)
    return shapes


def segments(lines, tolerance):
    result = set()
    for line in lines:
        points = [(round(x), round(y)) for x, y in line.simplify(tolerance).coords]
        result.update(tuple(sorted((a, b))) for a, b in zip(points, points[1:]) if a != b)
    return sorted(result)


def bounded(items, convert, limit):
    """Keep complete features; skip a feature if it cannot fit the remaining budget."""
    result = set()
    for item in items:
        shapes = set(convert(item))
        if len(result | shapes) <= limit:
            result.update(shapes)
    return sorted(result)


def layers_for(data, limits, budget, focus):
    parks, water, streams, roads, rails, districts, _ = data
    center = limits.centroid
    # Prefer large features and keep nearby urban parks and principal streets visible.
    parks = sorted(parts(parks, "Polygon"), key=lambda p: p.area / (1 + p.distance(center) / 300)**2,
                   reverse=True)
    water = sorted(parts(water, "Polygon"), key=lambda p: p.area, reverse=True)
    streams.sort(key=lambda item: (("river", "canal", "stream").index(item[0]), -item[2].length))
    rails.sort(key=lambda line: line.length, reverse=True)

    for tolerance in (4, 6, 8, 11, 15, 20):
        green = bounded(parks, lambda p: triangles(p, tolerance), budget // 28)
        wet = bounded(water, lambda p: triangles(p, tolerance), budget // 11)
        # Preserve the named waterways as complete lines before filling the remaining quota.
        focused = segments((line for _, name, line in streams if name.casefold() in focus), tolerance)
        quota = max(budget // 23, len(focused))
        if quota > budget // 12:
            continue
        channels = set(focused)
        channels.update(bounded((line for _, name, line in streams if name.casefold() not in focus),
                               lambda line: segments([line], tolerance), quota - len(focused)))
        borders = bounded(districts, lambda line: segments([line], 2), budget // 35)
        rail = bounded(rails, lambda line: segments([line], tolerance), budget // 20)
        remaining = (budget - 3 * (len(green) + len(wet) + len(channels) + len(borders)) - 2*len(rail)) // 2

        major = set()
        for ranks, share in (({0, 1, 2}, 45), ({3}, 34), ({4}, 21)):
            quota = min(remaining - len(major), remaining * share // 100)
            ranked = sorted((line for r, line in roads if r in ranks),
                            key=lambda line: line.length / (1 + line.distance(center) / 450),
                            reverse=True)
            major.update(bounded(ranked, lambda line: segments([line], tolerance), quota))
        if green and wet and channels and rail and major:
            # Degenerate LPM2 triangles encode waterways (a,b,b) and district borders (a,a,b).
            overlay = [(a, b, b) for a, b in sorted(channels)] + [(a, a, b) for a, b in borders]
            layers = [green, wet, overlay, rail, sorted(major)]
            refs = sum(len(shape) for layer in layers for shape in layer)
            return layers, tolerance, refs
    raise ValueError(f"Geometry exceeds the {budget}-point budget; choose a different area or budget")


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
    parser.add_argument("--point-budget", type=int, default=1450)
    args = parser.parse_args()
    w, s, e, n = args.bbox
    if not (-180 <= w < e <= 180 and -85 <= s < n <= 85 and (e-w)*(n-s) <= 0.3):
        parser.error("Use a bounded local geographic area")
    if not re.fullmatch(r"[a-z0-9_-]{1,48}", args.name) or args.name == "lpi":
        parser.error("Use a detail name made of lowercase letters, digits, hyphens or underscores")
    if not (0 < args.min_scale <= args.max_scale <= 0.96 and 0 < args.point_budget <= 10000):
        parser.error("Invalid scale range or point budget")
    raw = json.loads(args.overpass_json.read_bytes()) if args.overpass_json else fetch(args.bbox, args.endpoint)
    if raw.get("remark") or not raw.get("elements"):
        raise ValueError(f"Incomplete Overpass response: {raw.get('remark', 'no elements')}")
    west, north = mercator((w, n))
    east, south = mercator((e, s))
    limits = box(west, north, east, south)
    metres = math.cos(math.radians((s+n)/2)) * (40075016.686 / WORLD)
    data = extract(raw["elements"], limits, metres)
    focus = args.waterway if args.waterway is not None else (["Stångån", "Kinda kanal"] if args.name == "linkoping" else [])
    layers, tolerance, refs = layers_for(data, limits, args.point_budget, {name.casefold() for name in focus})
    output = args.output
    output.mkdir(parents=True, exist_ok=True)
    file = args.name + ".lpm"
    labels = data[-1]
    with (output / file).open("wb") as stream:
        stream.write(struct.pack("<4sII8H", b"LPM2", west, north, east-west, south-north,
                                 *(len(group) for group in layers), len(labels)))
        for layer in layers:
            for shape in layer:
                points = [v for x, y in shape for v in (x-west, y-north)]
                stream.write(struct.pack("<" + "H"*len(points), *points))
        for rank, name, x, y in labels:
            text = name.encode()
            tier = 0 if rank <= 2 else 1 if rank <= 3 else 2
            stream.write(struct.pack("<HHBB", x-west, y-north, tier, len(text)) + text)

    manifest_path = output / "manifest.json"
    manifest = json.loads(manifest_path.read_text()) if manifest_path.exists() else {"version": 1, "maps": []}
    if manifest["version"] != 1:
        raise ValueError("Unsupported manifest version")
    entry = {"file": file, "bounds": args.bbox, "min_scale": args.min_scale, "max_scale": args.max_scale,
             "source_date": raw.get("osm3s", {}).get("timestamp_osm_base", "")}
    manifest["maps"] = [old for old in manifest["maps"] if old["file"] != file] + [entry]
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
    (output / "MAP-LICENSE.txt").write_text(
        "© OpenStreetMap contributors\n"
        "Derived LPM2 detail data under the Open Database License (ODbL) 1.0.\n"
        "https://www.openstreetmap.org/copyright\n"
        "https://opendatacommons.org/licenses/odbl/1-0/\n"
        "Source snapshot dates are recorded in manifest.json.\n"
        "The derived database is the accompanying LPM2 file.\n"
        "Boundary lines come from actual OSM suburb, quarter or neighbourhood areas.\n"
    )
    unique = len({p for layer in layers for shape in layer for p in shape})
    geometry_ram = refs * 2 + unique * 8
    print(f"{output/file}: {(output/file).stat().st_size} B, {refs} references, "
          f"{unique} vertices, {len(labels)} places, tolerance {tolerance}, "
          f"indexed geometry incl. projection cache {geometry_ram} B, "
          f"load headroom {refs*18+len(labels)*128+12288} B")
    print("Shapes (parks, water, waterways/borders, rail, roads):", [len(g) for g in layers])


if __name__ == "__main__":
    main()
