#!/usr/bin/env python3
"""Build a small EPSG:3857 vector map for the LPI display."""
import argparse
import json
import math
from pathlib import Path
import struct

BOUNDS = (13.55, 57.65, 17.65, 59.22)
WORLD = 1 << 20
ROOT = Path(__file__).resolve().parents[1]
LAYERS = {"land": 0, "water": 1, "road": 2, "highway": 3, "place": 4}


def mercator(point, *, quantize=True):
    lon, lat = point[:2]
    x = (lon + 180) * WORLD / 360
    y = (1 - math.asinh(math.tan(math.radians(lat))) / math.pi) * WORLD / 2
    return (round(x), round(y)) if quantize else (x, y)


def clip_ring(ring):
    """Sutherland–Hodgman clipping against the four edges of the regional rectangle."""
    points = ring[:-1] if ring and ring[0] == ring[-1] else ring[:]
    for axis, border, sign in ((0, BOUNDS[0], 1), (0, BOUNDS[2], -1),
                               (1, BOUNDS[1], 1), (1, BOUNDS[3], -1)):
        if not points:
            break
        output = []
        prev = points[-1]
        for point in points:
            prev_inside = sign * (prev[axis] - border) >= 0
            inside = sign * (point[axis] - border) >= 0
            if inside != prev_inside:
                fraction = (border - prev[axis]) / (point[axis] - prev[axis])
                crossing = [a + fraction * (b - a) for a, b in zip(prev, point)]
                crossing[axis] = border
                output.append(crossing)
            if inside:
                output.append(point)
            prev = point
        points = output
    return points


def clip_line(a, b):
    start, stop = 0.0, 1.0
    dx, dy = b[0] - a[0], b[1] - a[1]
    for p, q in ((-dx, a[0] - BOUNDS[0]), (dx, BOUNDS[2] - a[0]),
                 (-dy, a[1] - BOUNDS[1]), (dy, BOUNDS[3] - a[1])):
        if not p:
            if q < 0:
                return None
        elif p < 0:
            start = max(start, q / p)
        else:
            stop = min(stop, q / p)
    if start <= stop:
        return ((a[0] + dx * start, a[1] + dy * start),
                (a[0] + dx * stop, a[1] + dy * stop))
    return None


def cross(a, b, c):
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])


def triangles(ring):
    """Ear clipping for simple lake, island and mainland rings after clipping and rounding."""
    points = []
    for xy in map(mercator, clip_ring(ring)):
        if not points or xy != points[-1]:
            points.append(xy)
    if len(points) > 1 and points[0] == points[-1]:
        points.pop()
    if len(points) < 3:
        return
    area = sum(cross((0, 0), a, b) for a, b in zip(points, points[1:] + points[:1]))
    if area < 0:
        points.reverse()
    while len(points) >= 3:
        for index, b in enumerate(points):
            a, c = points[index - 1], points[(index + 1) % len(points)]
            if cross(a, b, c) == 0:
                points.pop(index)
                break
            if cross(a, b, c) < 0:
                continue
            if any(min(cross(a, b, p), cross(b, c, p), cross(c, a, p)) >= 0
                   for p in points if p not in (a, b, c)):
                continue
            yield a, b, c
            points.pop(index)
            break
        else:
            raise ValueError("Invalid polygon after clipping and quantization")


def build(features, output):
    west, north = mercator((BOUNDS[0], BOUNDS[3]))
    east, south = mercator((BOUNDS[2], BOUNDS[1]))
    geometry = [[] for _ in range(5)]
    labels = []

    def local(points):
        for x, y in points:
            yield x - west
            yield y - north

    for item in features:
        props = item["properties"]
        layer = LAYERS[props["layer"]]
        shape = item["geometry"]
        kind, coords = shape["type"], shape["coordinates"]
        if layer <= 1:
            for polygon in coords if kind == "MultiPolygon" else [coords]:
                for triangle in triangles(polygon[0]):
                    geometry[layer].append(struct.pack("<6H", *local(triangle)))
                # A lake's interior rings are islands, drawn over the water layer.
                for ring in polygon[1:]:
                    for triangle in triangles(ring):
                        geometry[2 if layer == 1 else 1].append(struct.pack("<6H", *local(triangle)))
        elif layer <= 3:
            for line in coords if kind == "MultiLineString" else [coords]:
                for a, b in zip(line, line[1:]):
                    segment = clip_line(a, b)
                    if segment and mercator(segment[0]) != mercator(segment[1]):
                        geometry[layer + 1].append(struct.pack("<4H", *local(map(mercator, segment))))
        elif BOUNDS[0] <= coords[0] <= BOUNDS[2] and BOUNDS[1] <= coords[1] <= BOUNDS[3]:
            name = props["name"].encode("utf-8")
            if len(name) <= 63:
                record = struct.pack("<HHBB", *local([mercator(coords)]), props.get("tier", 1), len(name))
                labels.append((props.get("tier", 1), name, record + name))

    output.parent.mkdir(parents=True, exist_ok=True)
    counts = [len(layer) for layer in geometry]
    if sum(counts) > 30000 or len(labels) > 200:
        raise ValueError("Map exceeds the emulator format limits")
    with output.open("wb") as stream:
        stream.write(struct.pack("<4sII8H", b"LPM2", west, north, east - west, south - north,
                                 *counts, len(labels)))
        for layer in geometry:
            stream.writelines(layer)
        stream.writelines(label[2] for label in sorted(labels))
    print(f"{output}: {counts} shapes, {len(labels)} labels, {output.stat().st_size} bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", type=Path, default=ROOT / "map/lpi.geojson")
    parser.add_argument("--output", type=Path, default=ROOT / "data/lpi.lpm")
    args = parser.parse_args()
    base = json.loads(args.base.read_text())["features"]
    build(base, args.output)


if __name__ == "__main__":
    main()
