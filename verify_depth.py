"""Rank possible visibility faults from the private US map survey.

Run verify_maps.py --depth --state PATH to capture the data. Re-run this
module on the resulting folder to change thresholds without visiting maps.
"""
import argparse
import csv
import json
from collections import Counter, defaultdict
from dataclasses import dataclass
from functools import lru_cache
from html import escape
from itertools import product
from math import prod
from pathlib import Path

from fixture_lights import material, model_faces


def bounds(points):
    return [(min(axis), max(axis)) for axis in zip(*points)]


def static_overlaps(maps, banks, rooms):
    """Check every placement, even in rooms where the camera cannot settle."""
    @lru_cache(None)
    def transparency(bank, slot):
        tile = material(banks[bank], slot)
        if not tile:
            return None
        w, h, texels, _ = tile
        return round(100 * texels.hex().count("0") / (w * h))

    @lru_cache(None)
    def rectangles(bank, model):
        result = []
        for slot, points in model_faces(maps.blocks[bank], model):
            if len(set(points)) != 4:
                continue
            box = bounds(points)
            axes = [i for i, (a, b) in enumerate(box) if a == b]
            if len(axes) != 1:
                continue
            axis = axes[0]
            u, v = (axis + 1) % 3, (axis + 2) % 3
            if any(len({p[k] for p in points}) != 2 for k in (u, v)):
                continue
            clear = transparency(bank, slot)
            if clear is not None and clear < 100:
                result.append((axis, u, v, box, clear >= 5))
        return result

    for room in rooms:
        planes = defaultdict(lambda: ([], []))
        for *origin, model in maps.layout(room["room"]):
            for axis, u, v, box, masked in rectangles(room["bank"], model):
                plane = axis, box[axis][0] + origin[axis]
                planes[plane][masked].append([(box[k][0] + origin[k], box[k][1] + origin[k])
                                             for k in (u, v)])
        count = 0
        for solid, cutout in planes.values():
            for a, b in product(solid, cutout):
                w, h = intersection(a, b)
                if min(w, h) >= 8 and w * h >= 256:
                    count += 1
        room["flushPairs"] = count


def intersection(a, b):
    return [min(hi, end) - max(lo, start) for (lo, hi), (start, end) in zip(a, b)]


@dataclass
class Draw:
    rank: int
    owner: int
    face: int
    ctrl: int
    overlap: int
    actor: int
    source: int
    width: int
    height: int
    mode: int
    depth: int
    points: list
    mask: str

    def opaque(self, u, v):
        if self.ctrl & 16:
            u = self.width - 1 - u
        if self.ctrl & 32:
            v = self.height - 1 - v
        k = v * self.width + u
        return int(self.mask[k >> 2], 16) & (1 << (k & 3))


def read_layers(path):
    with path.open() as stream:
        lines = csv.reader(stream)
        camera = list(map(int, next(lines)))
        masks, draws = {}, []
        for row in lines:
            values = list(map(int, row[:-1]))
            source, w, h = values[6:9]
            if row[-1]:
                masks[source] = row[-1]
            mask = masks.get(source, "")
            if len(mask) * 4 != w * h:
                continue
            points = list(zip(values[11::3], values[12::3], values[13::3]))
            draws.append(Draw(*values[:11], points, mask))
    return camera, draws


def world(camera, x, y, z):
    # The shader receives integer screen coordinates and the original
    # fixed-point camera matrix, so reconstructed planes have rounding error.
    _, _, focal, *pose = camera
    eye, basis = pose[:3], pose[3:]
    u, v = (x - 175.5) * z / focal, (120.5 - y) * z / focal
    return tuple(eye[k] + (u * basis[3*k] + v * basis[3*k+1] +
                 (z + 0.5) * basis[3*k+2] * (-1 if k == 1 else 1)) / 65536 for k in range(3))


def plane(camera, draw):
    box = bounds(world(camera, *point) for point in draw.points)
    # The map grid has four world units per step. Skip ambiguous planes.
    offsets = [round((a + b) / 8) * 4 for a, b in box]
    axes = [k for k, (a, b) in enumerate(box)
            if b - a < 3.8 and max(offsets[k] - a, b - offsets[k]) < 2.5]
    if len(axes) == 1:
        axis = axes[0]
        return (axis, offsets[axis]), [r for k, r in enumerate(box) if k != axis]


def sample_face(draw, samples, hits):
    for a, b, c in ((0, 1, 2), (0, 2, 3)):
        ax, ay, az = draw.points[a]
        bx, by, bz = draw.points[b]
        cx, cy, cz = draw.points[c]
        bx, by, cx, cy = bx - ax, by - ay, cx - ax, cy - ay
        det = bx * cy - by * cx
        if not det:
            continue
        for (x, y), stack in zip(samples, hits):
            p = ((x - ax) * cy - (y - ay) * cx) / det
            q = ((y - ay) * bx - (x - ax) * by) / det
            if p < 0 or q < 0 or p + q > 1:
                continue
            u, v = (p + q, q) if b == 1 else (p, p + q)
            if draw.opaque(min(draw.width - 1, int(u * draw.width)),
                           min(draw.height - 1, int(v * draw.height))):
                depth = 1 / ((1 - p - q) / az + p / bz + q / cz)
                stack.append((depth, draw))


def actor_conflicts(camera, actor, scenery, position):
    # Only sample opaque sprite interiors in the original viewport.
    (left, right), (top, bottom), (z, _) = bounds(actor.points)
    w, h = right - left, bottom - top
    if z <= 0 or not 8 <= w <= 104 or not 10 <= h <= 150:
        return
    estimate = world(camera, (left + right) / 2, bottom - 6, z)
    player = actor.owner == 0x060def00
    feet = position if player else [round(v) for v in estimate]
    if max(abs(a - b) for a, b in zip(estimate, feet)) > 24:
        return
    x0, y0, _ = actor.points[0]
    samples = [(x, y) for y in range(max(0, top + 4), min(240, bottom - 2), 3)
               for x in range(max(0, left + 2), min(352, right - 1), 3)
               if actor.opaque(abs(x - x0) * actor.width // (w + 1),
                               abs(y - y0) * actor.height // (h + 1))]
    if len(samples) < 10:
        return
    hits = [[] for _ in samples]
    for draw, box, _ in scenery:
        if min(intersection(box[:2], [(left, right), (top, bottom)])) >= 0:
            sample_face(draw, samples, hits)
    planes = {draw.rank: face for draw, _, face in scenery}
    totals = defaultdict(Counter)
    for (_, y), stack in zip(samples, hits):
        if not stack:
            continue
        # Estimate which face wins the terrain depth test, including the
        # near-tie tolerance, then apply the renderer's pairwise reversals.
        near = min(depth for depth, _ in stack)
        draw = max((d for depth, d in stack if depth <= near + 4), key=lambda d: d.rank)
        front = (draw.rank > actor.rank) != bool(draw.overlap & actor.overlap)
        stat = totals[draw.owner]
        stat["front" if front else "back"] += 1
        if not planes[draw.rank]:
            continue
        (axis, at), _ = planes[draw.rank]
        offset = feet[axis] - at
        if axis == 1:
            if front and offset >= 0 and y < bottom - 8:
                stat["hidden"] += 1
        elif abs(offset) >= 9:
            same_side = offset * (camera[3 + axis] - at) > 0
            if front == same_side:
                stat["hidden" if front else "exposed"] += 1
    for owner, stat in totals.items():
        stat["split"] = min(stat["front"], stat["back"])
        kind = max(("hidden", "exposed", "split"), key=stat.__getitem__)
        if stat[kind] >= 4:
            yield dict(kind=kind, score=stat[kind], samples=len(samples), counts=dict(stat),
                       owner=hex(owner), actor=hex(actor.owner), player=player)


def flush_conflicts(scenery):
    # Flag cutouts submitted underneath a solid face at the same depth.
    solids, masks = defaultdict(list), defaultdict(list)
    for draw, box, face in scenery:
        if not face or min(intersection(box[:2], [(-34, 386), (4, 236)])) < 0:
            continue
        key, rect = face
        pts = draw.points
        area = abs(sum((a[0] - b[0]) * (a[1] + b[1])
                       for a, b in zip(pts, pts[1:] + pts[:1]))) / 2
        if area < 50:
            continue
        coverage = opacity(draw.mask)
        if coverage == 1:
            solids[key].append((draw, rect))
        elif 0.05 < coverage < 0.95:
            masks[key].append((draw, rect, area * coverage))
    for key, entries in masks.items():
        for cutout, rect, area in entries:
            for solid, other in solids.get(key, []):
                if cutout.rank >= solid.rank:
                    continue
                size = intersection(rect, other)
                if min(size) < 6:
                    continue
                fraction = prod(size) / prod(b - a for a, b in rect)
                score = round(area * fraction)
                if fraction >= 0.03 and score >= 32:
                    yield dict(kind="flush", score=score, owner=hex(cutout.owner),
                               cover=hex(solid.owner), face=hex(cutout.face), axis=key[0])


@lru_cache(4096)
def opacity(mask):
    return sum(int(c, 16).bit_count() for c in mask) / (4 * len(mask))


def inspect(camera, draws, position):
    scenery = [(d, bounds(d.points), plane(camera, d)) for d in draws
               if not d.actor and not d.ctrl & 0x10000 and d.depth and min(p[2] for p in d.points) > 0]
    for actor in draws:
        # Exclude Jack, a flying companion whose feet need no ground contact.
        if actor.actor and actor.mode & ~4 == 8 and actor.owner != 0x060df100:
            yield from actor_conflicts(camera, actor, scenery, position)
    yield from flush_conflicts(scenery)


def analyze(root):
    rooms = json.loads((root / "audit.json").read_text())["rooms"]
    views = json.loads((root / "views.json").read_text())
    results = []
    for row in rooms:
        room = row["room"]
        view = views.get(str(room))
        result = dict(room=room, bank=row["bank"], status="missing", flags=[])
        results.append(result)
        if "flushPairs" in row:
            result["flushPairs"] = row["flushPairs"]
        if not view:
            continue
        result.update(image=view["image"], status="dim")
        if not view["visible"]:
            continue
        path = (root / view["image"]).with_name(f"layers-{view['field']}.csv")
        result["status"] = "no trace"
        if not path.is_file():
            continue
        camera, draws = read_layers(path)
        if camera[0] != room or not camera[1] or not camera[2]:
            result["status"] = "other camera"
            continue
        result.update(status="checked", flags=list(inspect(camera, draws, view["position"])))
    counts = Counter(r["status"] for r in results)
    if not counts["checked"]:
        raise ValueError("No scene traces. Capture the atlas using verify_maps.py --depth --state PATH.")
    groups = Counter(kind for r in results for kind in {f["kind"] for f in r["flags"]})
    report = dict(coverage=dict(counts), groups=dict(groups), rooms=results)
    (root / "depth.json").write_text(json.dumps(report, indent=1))
    write_report(root, results, counts, groups)
    print(f"{counts['checked']} views checked, {sum(bool(r['flags']) for r in results)} for review. "
          f"See {root / 'depth.html'}", flush=True)
    return report


LABELS = dict(hidden="Actor obscured", exposed="Actor showing through",
              split="Split draw order", flush="Covered detail")


def write_report(root, results, counts, groups):
    flagged = [r for r in results if r["flags"]]
    def priority(room):
        return max((f.get("player", False), f["kind"] != "flush", f["score"])
                   for f in room["flags"])

    cards = []
    for room in sorted(flagged, key=priority, reverse=True):
        image = escape(room["image"])
        kinds = Counter(f["kind"] for f in room["flags"])
        tags = "".join(f"<span>{LABELS[k]} &times; {n}</span>" for k, n in kinds.items())
        cards.append(f"""<article data-kinds="{' '.join(kinds)}">
        <a href="{image}"><img loading="lazy" width="432" height="243" src="{image}"
         alt="Room {room['room']}"></a>
        <h2>Room {room['room']} &middot; Bank {room['bank']:02X}</h2>{tags}</article>""")
    buttons = "".join(f'<button data-kind="{k}">{label} ({groups[k]})</button>'
                      for k, label in LABELS.items())
    (root / "depth.html").write_text(f"""<!doctype html><html lang="en"><meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>Dark Savior | Depth review</title>
    <style>
    body{{background:#101721;color:#dde8f5;font:16px/1.5 system-ui;margin:3vw}}
    main{{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,380px),1fr));gap:18px}}
    h1,h2{{margin:0}} h2{{font-size:17px;margin:8px 0}} a{{color:#91dfea}}
    p{{max-width:80ch}} img{{width:100%;height:auto;image-rendering:pixelated}}
    article{{background:#192636;padding:12px;border-radius:6px}}
    button,span{{display:inline-block;font:inherit;font-size:14px;color:inherit;background:#273b52;
    border:0;border-radius:5px;padding:4px 10px;margin:0 6px 8px 0}}
    button{{cursor:pointer;padding:8px 14px}} button[aria-pressed=true]{{background:#f2c678;color:#101721}}
    nav{{margin:20px 0}}
    </style><h1>Dark Savior &middot; Depth review</h1>
    <p>{counts['checked']} views checked across {len(results)} entries.
    {counts['missing']} missing, {counts['dim']} dim or sparse,
    {counts['no trace'] + counts['other camera']} without a usable depth trace.
    <a href="atlas.html">All rooms</a> &nbsp; <a href="depth.json">Sample data</a></p>
    <p>These are leads for review. The scan estimates which surfaces cover each sprite and checks
    for cutouts beneath solid faces. Handrails, doorways and layered floor markings can be intentional.
    A single view can miss movement or story changes. Select an image to inspect the captured frame.</p>
    <nav><button data-kind="" aria-pressed="true">All flagged rooms ({len(cards)})</button>{buttons}</nav>
    <main>{''.join(cards)}</main>
    <script>
    const controls = document.querySelectorAll('button')
    for (const b of controls) b.onclick = () => {{
        for (const c of controls) c.setAttribute('aria-pressed', c === b)
        for (const card of document.querySelectorAll('article'))
            card.hidden = !!b.dataset.kind && !card.dataset.kinds.split(' ').includes(b.dataset.kind)
    }}
    </script></html>""", encoding="utf-8")


def check_grilles(directory):
    """Two gate variants, with the camera looking at both sides of the bars."""
    from verify_gpu import require, rows, WIDE
    visits = list(csv.reader((directory / "visits.csv").read_text().splitlines()))
    checked = set()
    for entry in visits:
        room, field, ok, *_, x, y, z = map(int, entry)
        if room not in (248, 251) or not ok:
            continue
        require((x, y) == (1056, 496), f"Unexpected gate position in room {room}")
        frame = rows(directory / f"map-{field}.png", WIDE, 240)
        # The gate lies on Z=1200. At the near position a single bar used
        # to bisect the head. On the far side the lit bars must still win.
        line = [row[(WIDE//2)*3:(WIDE//2+1)*3] for row in frame[80:91]]
        if z == 1232:
            require(any(r > 200 and g > 120 and b < 120 for r, g, b in line),
                    f"Gate crosses the foreground sprite in room {room}")
        elif z == 1168:
            require(min(min(pixel) for pixel in line) > 150,
                    f"Sprite shows through the foreground gate in room {room}")
        checked.add((room, z))
    require(checked == {(room, z) for room in (248, 251) for z in (1168, 1232)}, "Missing gate positions")
    print("PASS. Both sides of two barred gates.", flush=True)


def check_frames(directory):
    """A multi-part lock must stay behind the actor on the walkable side."""
    from verify_gpu import require, rows, WIDE
    checked = set()
    for entry in csv.reader((directory / "visits.csv").read_text().splitlines()):
        room, field, ok, *_, x, y, z = map(int, entry)
        require(ok and (room, x, y) in ((725, 480, 0), (726, 192, 96)), "Missing framed gate")
        camera, draws = read_layers(directory / f"layers-{field}.csv")
        flags = [f for f in inspect(camera, draws, (x, y, z)) if f.get("player")]
        require(not flags, f"Framed gate cuts into the player in room {room} at Z={z}")
        # Check real pixels too. At the threshold a gold lock used to cover
        # the chest. With the lock behind him the grey armour stays visible.
        frame = rows(directory / f"map-{field}.png", WIDE, 240)
        armour = [row[u*3:u*3+3] for row in frame[93:116] for u in range(WIDE//2-10, WIDE//2+1)]
        gold = sum(r > 80 and g > 55 and r > b + 70 and g > b + 46 and r > g for r, g, b in armour)
        require(gold < 50 and sum(g > 30 and b > 30 for r, g, b in armour) > 100,
                f"Framed gate covers the player's armour in room {room}")
        checked.add((room, z))
    require(checked == set(product((725, 726), (112, 128, 144))), "Incomplete framed gate walk")
    print("PASS. Framed gates at the threshold and two steps away.", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    analyze(parser.parse_args().folder)
