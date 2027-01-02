"""Check the US disc's dynamic 3D assemblies for view-dependent openings.

Read the disc locally. The report contains counts and references, no model
vertices, artwork, or saves. Rest poses are a screening test. Check the ranked
results against live animation and texture cutouts before changing the renderer.
"""
import argparse
from dataclasses import dataclass
import json
from math import ceil, cos, radians, sin
from pathlib import Path
import struct

from fixture_lights import model_faces
from verify_maps import Maps, ROOMS, word


@dataclass(frozen=True)
class Part:
    model: int
    origin: tuple
    direct: bool
    slot: int


def actors(data, page):
    # The second page pointer is a list of 12-byte object initializers.
    # Low two bits select direction. Type 0 also indexes sprites by number,
    # so checking only whether a model number exists gives false positives.
    start = 4 + 2 * word(data, 6 + page * 6)
    for i in range(93):
        at = start + i * 12
        if word(data, at) == 0xffff:
            return
        model, x, y, z, flags = struct.unpack_from(">HhhhB", data, at)
        if flags & 12 in (4, 8):
            yield Part(model, (x*4, y*4, z*4), (flags & 12) == 4, i)
    if word(data, start + 93 * 12) != 0xffff:
        raise ValueError("Unterminated actor page")


def geometry(data, part):
    """Get original winding flags and corners from both SH-2 draw lists."""
    base = 4 + 2 * word(data, 0)
    if part.model >= word(data, base) // 8:
        raise ValueError("Actor model outside the scene table")
    rec = base + 16 * part.model
    vertices = base + 2 * word(data, rec)
    face = base + 2 * word(data, rec + 4)
    indexed = None if part.direct else iter(model_faces(data, part.model))
    for half in range(2):
        count = word(data, vertices)
        if count > 256:
            raise ValueError("Excessive vertex count")
        for i in range(512):
            offset = face + 2 + i * 8
            flags = data[offset]
            if flags == 255:
                break
            if indexed is None:
                indices = data[offset+2:offset+6]
                if len(indices) != 4 or max(indices) >= count:
                    raise ValueError("Actor vertex outside the pose")
                points = tuple(struct.unpack_from(">hhh", data, vertices + 2 + 6*j) for j in indices)
            else:
                _, points = next(indexed)
            yield flags, points
            if flags & 128:
                break
        else:
            raise ValueError("Unterminated face list")
        vertices += 2 + 6 * count
        face += word(data, face)


def bounds(faces):
    return tuple((min(axis), max(axis)) for axis in zip(*(p for _, quad in faces for p in quad)))


def assemblies(parts, shapes):
    """Cluster neighbouring 3D parts conservatively, without assuming slot order."""
    boxes = [tuple((a+t, b+t) for (a,b),t in zip(bounds(shapes[p.model]), p.origin)) for p in parts]
    # One 16-unit grid step allows for a loose joint. Nearby scenery can
    # join the same group, which is why this is never a runtime selection rule.
    left = set(range(len(parts)))
    while left:
        group = [left.pop()]
        for i in group:
            for j in sorted(left):
                if all(max(a,c) <= min(b,d)+16 for (a,b),(c,d) in zip(boxes[i], boxes[j])):
                    left.remove(j)
                    group.append(j)
        yield [parts[i] for i in sorted(group)]


def combined(parts, shapes):
    for part in parts:
        x,y,z = part.origin
        for flags, quad in shapes[part.model]:
            yield flags, tuple((a+x,b+y,c+z) for a,b,c in quad)


def gaps(faces, yaw, pitch, size=112):
    """Orthographic coverage in a small square. Ignore texture alpha and shading."""
    sy,cy = sin(radians(yaw)), cos(radians(yaw))
    sp,cp = sin(radians(pitch)), cos(radians(pitch))
    def project(x,y,z):
        return (-cy*x+sy*z, sp*(sy*x+cy*z)-cp*y)
    points = {p:project(*p) for _,q in faces for p in q}
    x,y = zip(*points.values())
    extent = max(max(x)-min(x), max(y)-min(y))
    if extent < 1:
        return 0,0,0
    a,b,k = min(x),min(y),(size-3)/extent
    points = {p:((u-a)*k+1,(v-b)*k+1) for p,(u,v) in points.items()}
    front,back = [0]*size,[0]*size
    for flags,quad in faces:
        q = [points[p] for p in quad]
        (x0,y0),(x1,y1),(x2,y2),_ = q
        cross = (x1-x0)*(y2-y1)-(y1-y0)*(x2-x1)
        out = front if flags&32 or (cross<0)!=bool(flags&64) else back
        # Even/odd scanline fill. Shared edges use the same half-open convention.
        edges = {}
        for (x,y),(u,v) in zip(q,q[1:]+q[:1]):
            if y > v:
                x,y,u,v = u,v,x,y
            if ceil(y) == ceil(v):
                continue
            slope = (u-x)/(v-y)
            for row in range(ceil(y),ceil(v)):
                edges.setdefault(row,[]).append(ceil(x+(row-y)*slope))
        for row,hits in edges.items():
            hits.sort()
            for u,v in zip(hits[::2],hits[1::2]):
                out[row] |= (1<<v)-(1<<u)
    filled = sum((a|b).bit_count() for a,b in zip(front,back))
    extra = sum((b & ~a).bit_count() for a,b in zip(front,back))
    if not extra:
        return filled,0,0
    # Flood the exterior. Enclosed holes are more interesting than a
    # silhouette change, which can just be the back of a one-sided panel.
    mask = (1<<size)-1
    outside = [0]*size
    stack = [0]
    outside[0] = mask
    while stack:
        r = stack.pop()
        span = outside[r]
        while True:
            wider = (span | span<<1 | span>>1) & mask & ~front[r]
            if wider == span:
                break
            span = wider
        outside[r] = span
        for t in (r-1,r+1):
            if 0 <= t < size and span & ~(front[t] | outside[t]):
                outside[t] |= span & ~front[t]
                stack.append(t)
    enclosed = sum((b & ~(a|o)).bit_count() for a,b,o in zip(front,back,outside))
    return filled,extra,enclosed


def sloping(faces):
    # Count faces oblique to all three axes. A model with many distinct
    # sloped parts merits inspection even if nearby props cover its gaps.
    count = 0
    for _, (a, b, c, _) in faces:
        x,y,z = (u-v for u,v in zip(b,a))
        i,j,k = (u-v for u,v in zip(c,a))
        count += int(y*k != z*j and z*i != x*k and x*j != y*i)
    return count


def dragon_groups(parts, data):
    # Independent disc check for the live seven-part detector in gpu_scene.
    base = 4 + 2 * word(data, 0)
    def count(p):
        return word(data, base+2*word(data,base+16*p.model+4))//8
    for i in range(len(parts)-6):
        group = parts[i:i+7]
        if group[-1].slot-group[0].slot != 6 or [p.direct for p in group] != [True]*2+[False]*5:
            continue
        head,neck,chest,*body = map(count,group)
        tail,left,right,torso = sorted(body)
        if (head == 31 and neck in (5,7) and chest == 20 and
                (tail,left,right) == (16,29,29) and 61 <= torso <= 68):
            yield group


def audit(maps):
    shapes, groups, dragons = {}, {}, {}
    placements = 0
    for room,(bank,page) in enumerate(maps.rooms):
        data = maps.blocks[bank]
        parts = list(actors(data,page))
        placements += len(parts)
        for p in parts:
            if (bank,p.model) not in shapes:
                shapes[bank,p.model] = (p.direct,list(geometry(data,p)))
            if shapes[bank,p.model][0] != p.direct:
                raise ValueError("Inconsistent pose format")
        local = {p.model:shapes[bank,p.model][1] for p in parts}

        def record(table, group):
            origin = group[0].origin
            key = (bank,tuple((p.model,tuple(a-b for a,b in zip(p.origin,origin))) for p in group))
            if key not in table:
                ids = [p.model for p in group]
                table[key] = dict(rooms=[],bank=bank,models=ids,direct=sum(p.direct for p in group),
                                  curvedParts=sum(sloping(local[m]) >= 7 for m in set(ids)),
                                  faces=list(combined(group,local)))
            table[key]["rooms"].append(room)
        for group in assemblies(parts, local):
            if len(group) > 1:
                record(groups, group)
        for group in dragon_groups(parts, data):
            record(dragons, group)

    # Validate the remaining indexed geometry, including entries which
    # have no placements. Only the dynamic groups get the angular sweep.
    records = total = 0
    for bank,data in maps.blocks.items():
        base = 4 + 2*word(data,0)
        for model in range(word(data,base)//8):
            records += 1
            if (bank,model) in shapes:
                total += len(shapes[bank,model][1])
            else:
                total += sum(1 for _ in model_faces(data,model))

    angles = [(yaw,pitch) for pitch in (-20,10,40) for yaw in range(0,360,30)]
    counts = dict(rooms=len(maps.rooms),banks=len(maps.blocks),records=records,faces=total,
                  actorModels=len(shapes),placements=placements,assemblies=len(groups),
                  angles=len(angles),dragonModels=len(dragons))
    print(counts,flush=True)
    for row in [*dragons.values(),*groups.values()]:
        faces = row.pop("faces")
        row["faces"] = len(faces)
        row["oneSided"] = sum(not f&32 for f,q in faces)
        row["rooms"] = sorted(set(row["rooms"]))
        scores = [(*gaps(faces,*angle),*angle) for angle in angles] if row["oneSided"] else []
        fill,extra,enclosed,yaw,pitch = max(scores,key=lambda s:(s[2],s[1]),default=(0,)*5)
        row.update(viewsWithHoles=sum(s[2]>=4 for s in scores),peakHoleArea=enclosed,
                   addedAtPeak=extra,projectedArea=fill,yaw=yaw,pitch=pitch)
    ranked = sorted(groups.values(),key=lambda g:(g["viewsWithHoles"],g["peakHoleArea"]),reverse=True)
    return dict(counts=counts,dragons=list(dragons.values()),groups=ranked)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cue",type=Path)
    parser.add_argument("--out",type=Path,default=Path("build/model-audit.json"))
    args = parser.parse_args()
    cue = args.cue or Path(Path("PC/disc.txt").read_text().strip())
    report = audit(Maps(cue))
    args.out.parent.mkdir(parents=True,exist_ok=True)
    args.out.write_text(json.dumps(report,indent=2)+"\n")
    print(f"Geometry candidates for visual review saved to {args.out}")


if __name__ == "__main__":
    main()
