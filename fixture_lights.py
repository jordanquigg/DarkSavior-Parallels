"""Bind light sources to scenery art when translating a player's US disc.

A reference slot names one known example. Its local number, palette address
and VRAM location can all change between banks. Match the indexed artwork,
dimensions and colours, then bake model-local anchors, never room coordinates.
"""
import struct


# Radius, red, green, blue, halo radius. A glowing face and the light cast
# by that face are separate. Windows and broad surfaces get little or no halo.
STYLES = {
    "deck":    (115, 1.04, .78, .47, 13),
    "sconce":  (101, 1.00, .72, .40, 11),
    "lamp":    (130, .89, .91, 1.05, 16),
    "tube":    (87, .62, .90, 1.00, 9),
    "strip":   (59, .10, .60, 1.27, 9),
    "door":    (109, .15, .88, .61, 17),
    "blue":    (144, .22, .40, 1.03, 18),
    "yellow":  (102, 1.05, .55, .09, 13),
    "green":   (98, .18, .97, .40, 13),
    "rose":    (163, 1.33, .32, .40, 23),
    "stage":   (138, 1.48, .80, .22, 0),
    "flame":   (151, 1.34, .55, .12, 22),
    "torch":   (121, 1.35, .68, .22, 14),
    "red":     (65, 1.01, .12, .06, 8),
    "display": (66, .20, .81, .60, 7),
    "violet":  (99, .73, .21, .88, 13),
    "window":  (94, .12, .52, .88, 7),
    "ice":     (112, .15, .88, 1.18, 14),
    "lava":    (108, .79, .20, .025, 0),
    "gold":    (104, 1.00, .73, .27, 13),
    "uplight": (97, .73, .80, 1.03, 10),
    "bar":     (73, .70, .24, .54, 5),
}

# (sample bank, material) -> (style, offset from face centre, half-length).
# For a wall tube follow the face's horizontal direction. Several pieces of
# artwork can make up a single sign. Only the anchoring piece is registered.
RULES = {
    (3,30):  [("strip",0,1,3,14)],
    (3,88):  [("door",4,-6,0,14)],
    (3,157): [("blue",5,7,-32,34), ("yellow",6,-18,-32,16)],
    (3,161): [("green",0,-4,4,10)],
    (3,163): [("rose",0,1,5,0)],
    (3,173): [("stage",-32,46,-32,0)],
}
# Other lamps, neon and emissive surfaces. Use the centre of the individual
# fixture face so repeated, rotated and mirrored walls need no special cases.
def register(style, samples, y=0, length=0):
    for sample in samples:
        if sample in RULES:
            raise ValueError(f"Duplicate fixture {sample}")
        RULES[sample]=[(style,0,y,0,length)]


# Ship cabins, decks, bridge instruments and fire.
register("deck", [(1,13)], 9)
register("sconce", [(1,14)], 13)
register("display", [(1,18),(2,169),(2,213),(45,34)], 0, 9)
register("red", [(2,162),(45,184),(58,238)])
register("flame", [(31,509)], 2)
# Towers, cell blocks, torch brackets, hanging lamps and crystal tips.
register("lamp", [(5,6)], 15)
register("lamp", [(6,250)], -14)
register("sconce", [(8,163),(37,113)])
register("torch", [(15,63)], 2)
register("gold", [(5,54),(62,165)], -3)
register("window", [(6,77)])
register("ice", [(74,112)])
# Street signs and theatre entrances.
register("rose", [(28,140),(28,151)])
register("blue", [(19,24),(19,51),(42,64),(61,98)], 0, 15)
register("yellow", [(19,34),(42,47)], 0, 13)
register("green", [(19,36),(19,70),(42,40),(42,66)], 0, 14)
register("violet", [(19,35),(32,127),(42,52),(42,65)])
register("bar", [(19,45),(42,9),(42,11),(42,67),(42,162)], 0, 24)
# Industrial lights, energy sources, molten rock and machinery.
register("tube", [(33,200),(45,92),(76,26)], 0, 13)
register("uplight", [(28,178),(28,180)], 3)
register("ice", [(0,506),(5,237),(45,84)])
register("lava", [(24,504),(24,508)], 5)
register("red", [(76,125)], 5)


def word(data, offset):
    return struct.unpack_from(">H", data, offset)[0]


def material(bank, slot):
    desc=struct.unpack_from(">I",bank,4*slot)[0]
    w,h=8*(1+((desc>>6)&15)),2*(1+(desc&63))
    offset=8*((desc>>16)&0xfffc)-0x7800
    palette=0x40004+2*word(bank,0x40002)+32*((desc>>10)&255)
    if offset<0x800 or offset+w*h//2>0x40000 or palette+32>len(bank):
        return None
    return w,h,bank[offset:offset+w*h//2],bank[palette:palette+32]


def model_faces(data,model):
    """Decode the two geometry halves. Coordinates are relative to the pivot."""
    base = 4+2*word(data,0)
    table = base+16*model
    verts = base+2*word(data,table)
    face = base+2*word(data,table+4)
    axis = base+struct.unpack_from(">I",data,table+8)[0]
    for half in range(2):
        n = word(data,verts)
        if n>256:
            raise ValueError("Excessive vertex count")
        axes = []
        for _ in range(3):
            size = data[axis]
            if size>64:
                raise ValueError("Axis outside renderer capacity")
            axes.append(struct.unpack_from("b"*size,data,axis+1))
            axis += 1+size
        points = []
        for i in range(n):
            offsets = struct.unpack_from(">HHH",data,verts+2+6*i)
            if any(u%12 or u//12>=len(a) for u,a in zip(offsets,axes)):
                raise ValueError("Axis index out of range")
            points.append(tuple(4*a[u//12] for u,a in zip(offsets,axes)))
        for p in range(face+2,face+2+8*512,8):
            if data[p]==255:
                break
            ids = data[p+2:p+6]
            if len(ids)!=4 or max(ids)>=n:
                raise ValueError("Face vertex out of range")
            yield word(data,p)&511, tuple(points[i] for i in ids)
            if data[p]&128:
                break
        else:
            raise ValueError("Unterminated face list")
        face += word(data,face)
        verts += 2+6*n


def anchors(data, model, matches):
    points=set()
    for mat,ps in model_faces(data,model):
        if mat not in matches:
            continue
        x,y,z=(sum(t)//4 for t in zip(*ps))
        # Floor strips run along X. Signs run along their wall.
        dx,dy,dz=(max(t)-min(t) for t in zip(*ps))
        for style,u,v,w,length in matches[mat]:
            along_z=dz>dx and dy>0
            points.add((x+u,y+v,z+w,style,0 if along_z else length,length if along_z else 0))
    return sorted(points)


def placed_models(data):
    # Other entries in the same table include sprites and script data
    # without model geometry. Visit only scenery and 3D platform records.
    for page in range(word(data,4)//3):
        start=4+2*word(data,4+6*page)
        for pos in range(start,start+512*8,8):
            if word(data,pos)==65535:
                break
            yield word(data,pos+6)&0x7fff
        start=4+2*word(data,6+6*page)
        for pos in range(start,start+93*12,12):
            model=word(data,pos)
            if model>=512:
                break
            if data[pos+8]==0x18:
                yield model


def compile_fixtures(banks):
    # Exact comparisons on local data. No source artwork or game-wide
    # asset database is needed in the public builder or during a frame.
    library={}
    for (bank,slot),lights in RULES.items():
        key=material(banks[bank],slot)
        if key is None or key in library:
            raise ValueError(f"Invalid or ambiguous light reference {bank}:{slot}")
        library[key]=lights
    output={}
    for bank,raw in banks.items():
        matches={}
        for slot in range(512):
            key=material(raw,slot)
            if key in library:
                matches[slot]=library[key]
        data=raw[0x40000:]
        base=4+2*word(data,0)
        count=word(data,base)//8
        models={}
        if matches:
            for model in sorted(set(placed_models(data))):
                if model>=count:
                    raise ValueError(f"Bad model for bank {bank}")
                lights=anchors(data,model,matches)
                if lights:
                    models[model]=lights
        output[bank]=(base,count,models)
    return output


def load_banks(disc,entries):
    return {b:disc.read_file(entries[f"/D_SAVIOR/PROGRAM.{b+8:03}"]) for b in range(100)}


def generate(disc, entries, path):
    tables=compile_fixtures(load_banks(disc,entries))
    banks,models,lights=[],[],[]
    styles=list(STYLES)
    for bank,(base,count,sources) in sorted(tables.items()):
        assert bank==len(banks)
        banks.append((base,len(models),count if sources else 0))
        if sources:
            for model in range(count):
                models.append(len(lights))
                for x,y,z,style,dx,dz in sources.get(model,()):
                    lights.append((x,y,z,styles.index(style),dx,dz))
            models.append(len(lights))
    if not lights or max(len(models),len(lights))>=65536:
        raise ValueError("Unexpected US scene lighting table size")
    def array(kind,name,items):
        lines=[f"constexpr {kind} {name}[]={{"]
        for row in items:
            nums=[str(v)+("f" if isinstance(v,float) else "") for v in row]
            lines.append("    {"+",".join(nums)+"},")
        return lines+["};"]
    lines=array("Style","styles",STYLES.values())+array("Emitter","emitters",lights)
    lines+=array("Bank","banks",banks)+["constexpr uint16_t offsets[]={"]
    for i in range(0,len(models),24):
        lines.append("    "+",".join(map(str,models[i:i+24]))+",")
    lines.append("};")
    path.write_text("\n".join(lines)+"\n",encoding="ascii")
    return tables
