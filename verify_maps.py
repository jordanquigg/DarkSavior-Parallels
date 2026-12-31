"""US map audit. Read the player's own disc, never distribute maps or snapshots."""
import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from functools import lru_cache
import csv
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from translate import open_image
from fixture_lights import model_faces, compile_fixtures, load_banks, material

ROOMS = 0x32c
DIRECTORY = 0x20348
# Each exit has two 6-byte ends. The span is lateral to the axis of travel.
TABLES = (("z", 0x21ca8, 0x2298c), ("x", 0x2298e, 0x2364e))


def word(data, at):
    return struct.unpack_from(">H", data, at)[0]


class Maps:
    def __init__(self, cue):
        disc = open_image(cue)
        entries = {entry.path: entry for entry in disc.iso.walk()}

        def program(n):
            return disc.read_file(entries[f"/D_SAVIOR/PROGRAM.{n:03}"])

        self.code = bytes(0xc000) + program(2)
        self.rooms = [tuple(self.code[a:a+2]) for a in range(DIRECTORY, DIRECTORY+ROOMS*8, 8)]
        self.blocks = {bank: program(8+bank)[0x40000:] for bank, page in self.rooms if page == 0}
        self.exits = []
        self.neighbours = defaultdict(list)
        for axis, start, end in TABLES:
            if word(self.code, end) != 65535:
                raise ValueError("Unexpected exit table length")
            for a in range(start, end, 12):
                left, right = [struct.unpack_from(">HBBBB", self.code, i) for i in (a,a+6)]
                self.exits.append((axis,a,left,right))
                for p,q in ((left,right),(right,left)):
                    self.neighbours[p[0]].append((axis,p,q))

    @lru_cache(None)
    def layout(self, room):
        bank, page = self.rooms[room]
        data = self.blocks[bank]
        if page*3 >= word(data, 4):
            raise ValueError("Bad placement page")
        start = 4+2*word(data,4+page*6)
        places = []
        for offset in range(start,start+513*8,8):
            if word(data,offset)==65535:
                return places
            x,y,z,m = struct.unpack_from(">hhhH",data,offset)
            places.append((4*x,4*y,4*z,m&0x7fff))
        raise ValueError("Unterminated placement list")

    @lru_cache(None)
    def model(self, bank, model):
        # Validate the packed axis and face references, independently for
        # each SH-2 half. Retain flat, upward platforms as camera candidates.
        tiles = []
        count = 0
        for _,points in model_faces(self.blocks[bank],model):
            count += 1
            x,y,z = zip(*points)
            if min(y)==max(y) and max(x)-min(x)>=32 and max(z)-min(z)>=32:
                tiles.append(((min(x)+max(x))//2,y[0],(min(z)+max(z))//2,
                              (max(x)-min(x))*(max(z)-min(z))))
        return count,tiles

    def link(self,axis,a,p,q):
        # Trigger cells can be one tile or height step off the geometry.
        # Pick the offset supported by the most matching object placements.
        dx,dy,dz = (p[1]-q[1])*16,(p[2]-q[2])*8,(p[3]-q[3])*16
        local = set(self.layout(p[0]))
        other = self.layout(q[0])
        shifts = [(dx,dy,dz)]
        for horizontal in (0,-16,16):
            for vertical in (0,-8,8):
                shifts.append((dx+(horizontal if axis=="x" else 0),dy+vertical,
                               dz+(horizontal if axis=="z" else 0)))
        def support(d):
            return sum((x+d[0],y+d[1],z+d[2],m) in local for x,y,z,m in other)
        delta = max(shifts,key=support)
        return dict(axis=axis, address=a, source=p[0], target=q[0], offset=delta,
                    matches=support(delta), same_bank=self.rooms[p[0]][0]==self.rooms[q[0]][0])

    def inspect(self,room):
        bank,page = self.rooms[room]
        places = self.layout(room)
        faces,tiles,errors = 0,[],{}
        for x,y,z,m in places:
            try:
                n,surfaces = self.model(bank,m)
            except (ValueError,IndexError,struct.error) as ex:
                errors[m] = str(ex)
                continue
            faces += n
            tiles += [(x+i,y+j,z+k,area) for i,j,k,area in surfaces]
        # Prefer a real exit (standing height in units of eight). Step
        # inwards to avoid landing on the transition trigger itself.
        candidates = []
        for axis,p,q in self.neighbours[room]:
            _,x,y,z,span=p
            s=16 if (x>q[1] if axis=="x" else z>q[3]) else -16
            candidates.append((x*16+((span&127)*8 if axis=="z" else -s),y*8,
                               z*16+((span&127)*8 if axis=="x" else -s)))
        # For rooms with scripted entries, prefer a central walkable face.
        if tiles:
            ax,az = [sorted(t[i] for t in tiles)[len(tiles)//2] for i in (0,2)]
            tiles.sort(key=lambda t: abs(t[0]-ax)+abs(t[2]-az)-min(128,t[3]//128))
            candidates.extend(t[:3] for t in tiles)
        valid = list(dict.fromkeys((x,y,z) for x,y,z in candidates
                                    if 16<=x<2048 and 16<=z<2048 and -512<=y<=4095))
        if not valid:
            valid = [(max(16,min(2032,x)),max(-512,min(4000,y)),max(16,min(2032,z)))
                     for x,y,z,m in places[:3]]
        return dict(room=room,bank=bank,page=page,placements=len(places),faces=faces,
                    duplicates=len(places)-len(set(places)),errors=errors,anchors=valid[:12])

    def audit(self):
        return dict(rooms=[self.inspect(i) for i in range(ROOMS)],exits=len(self.exits),
                    links=[self.link(*t) for t in self.exits if t[2][-1]&128])

def check_lights(cue, maps, rooms):
    disc=open_image(cue)
    banks=load_banks(disc,{entry.path:entry for entry in disc.iso.walk()})
    tables=compile_fixtures(banks)
    for a,b,style in [((3,30),(48,152),"strip"),((3,163),(1,138),"rose")]:
        if material(banks[a[0]],a[1])!=material(banks[b[0]],b[1]):
            raise ValueError("Fixture reference artwork changed")
        for bank,slot in (a,b):
            if not any(any(t[3]==style for t in lights) and
                       any(mat==slot for mat,_ in model_faces(maps.blocks[bank],model))
                       for model,lights in tables[bank][2].items()):
                raise ValueError(f"Missing {style} in bank {bank} material {slot}")
    for row in rooms:
        sources=tables[row["bank"]][2]
        points={(x+u,y+v,z+w) for x,y,z,model in maps.layout(row["room"])
                for u,v,w,*_ in sources.get(model,())}
        row["staticLights"]=len(points)
    counts=[row["staticLights"] for row in rooms]
    if max(counts)>128:
        raise ValueError("Check the renderer's visible light capacity")
    print(f"{sum(n>0 for n in counts)} map entries with {sum(counts)} static lights, "
          f"{max(counts)} maximum in one entry",flush=True)
    return banks


def capture_batch(root, exe, state, group, attempt=0, depth=False):
    directory = root/f"area-{group[0]['bank']:02x}-{group[0]['room']:03x}"
    directory.mkdir(exist_ok=True)
    items=[]
    for row in group:
        points = row['anchors']
        if not points:
            continue
        x,y,z=points[attempt%len(points)]
        items.append(f"69488 {row['room']} {x} {y} {z}\n")
    if not items:
        return
    with tempfile.TemporaryDirectory(dir=directory) as temp:
        out=Path(temp)
        shutil.copyfile(state,out/"state-1.dss")
        (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\nvsync=0\nmotion_rate=0\n"
                                        "aspect=5\ninternal_resolution=1\ntrue_transparency=1\n")
        (out/"route.txt").write_text("".join(items))
        args=[exe,"--out",out,"--restore-slot","1","--vblanks",str(69530+330*len(items))]
        with (directory/"loader.log").open("wb") as log:
            try:
                env=dict(os.environ,DS_TEST_WINDOW='1',DS_TEST_ROUTE='1',DS_TEST_ATLAS='1',SDL_AUDIO_DRIVER='dummy')
                if depth:
                    env["DS_TEST_DEPTH_SCAN"]="1"
                if attempt:
                    env["DS_TEST_ATLAS_HOLD"]="1"
                code=subprocess.run(args,env=env,timeout=30+15*len(items),
                                    creationflags=subprocess.CREATE_NO_WINDOW,stdout=log,stderr=log).returncode
            except subprocess.TimeoutExpired:
                code=-1
        for pattern in ("map-*.png","layers-*.csv","visits.csv","route.csv"):
            for file in out.glob(pattern):
                shutil.copyfile(file,directory/file.name)
        (directory/"result.txt").write_text(str(code))
    return directory


def survey(root,exe,state,rooms,workers=2,attempt=0,depth=False):
    root.mkdir(exist_ok=True)
    groups=defaultdict(list)
    for row in rooms:
        groups[row["bank"]].append(row)
    # Start each asset bank with a fresh copy. Reusing a save from a
    # different story route is useful for rendering, never story evidence.
    batches=[v[i:i+10] for v in groups.values() for i in range(0,len(v),10)]
    def run(batch):
        capture_batch(root,exe,state,batch,attempt,depth)
    with ThreadPoolExecutor(workers) as pool:
        for n,_ in enumerate(pool.map(run,batches),1):
            if n%10==0 or n==len(batches):
                print(f"Inspected {n}/{len(batches)} room batches",flush=True)


def check_panels(root, exe, state, rooms):
    from verify_depth import check_grilles, check_frames
    # Preserve the bank's entry sequence. Jumping between two versions of
    # the same room directly can leave the second floor at a different height.
    batch = [rooms[i] for i in (82, 92, 96, 97, 130, 247, 248)]
    batch.extend(dict(rooms[i], anchors=[[1056, 496, 1152]]) for i in (249, 250))
    batch.append(rooms[251])
    batch.extend(dict(rooms[i], anchors=[[1056, 496, 1168]]) for i in (248, 251))
    directory = root / "grilles"
    directory.mkdir(exist_ok=True)
    check_grilles(capture_batch(directory, exe, state, batch))
    # Approach the two framed doors from the outside, including a control
    # where the character is clear of the lock and a platform passes in front.
    frames = [dict(rooms[i], anchors=[[x, y, z]]) for z in (112, 128, 144)
              for i, x, y in ((725, 480, 0), (726, 192, 96))]
    check_frames(capture_batch(directory, exe, state, frames, depth=True))


def test_scene(root,exe,source,name,fields,keys="",route=(),options="",scale=4,trace=True,aspect=5,
               checkpoint=None,mesh=False,local_water=False):
    """Run a copied checkpoint in the private GPU host and retain the evidence."""
    out=root/name
    out.mkdir()
    shutil.copyfile(source,out/"state-1.dss")
    (out/"route.txt").write_text("".join(" ".join(map(str,r))+"\n" for r in route))
    (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\nvsync=0\n"
        f"aspect={aspect}\ninternal_resolution={scale}\ntrue_transparency=1\n"
        +("" if "motion_rate=" in options else "motion_rate=0\n")+options)
    args=[exe,"--out",out,"--restore-slot","1","--vblanks",str(max(max(fields),checkpoint or 0)+3),
          "--shot",",".join(map(str,fields))]
    if checkpoint:
        args+=["--checkpoint-at",str(checkpoint)]
    if keys:
        args+=["--input",keys]
    with (out/"test.log").open("wb") as log:
        subprocess.run(args,env=dict(os.environ,DS_TEST_WINDOW="1",DS_TEST_ROUTE="1",
            DS_PLANE_TRACE="1",SDL_AUDIO_DRIVER="dummy",**({"DS_GPU_TRACE":"1"} if trace else {}),
            **({"DS_TEST_LOCAL_WATER":"1"} if local_water else {}),
            **({"DS_TEST_TRANSPARENCY":"1"} if mesh else {})),
            timeout=120,creationflags=subprocess.CREATE_NO_WINDOW,stdout=log,stderr=log,check=True)
    return out


def read_trace(path,columns):
    with path.open() as data:
        return {int(r[0]):list(map(float,r)) for r in csv.reader(data) if len(r)==columns and all(r)}


def check_effects(root,exe,state,workers):
    """Rotate a camera in several story variants, then check translucent geometry."""
    from verify_gpu import check_transparency,require
    # Coordinates from the room survey. The ship switches camera modes
    # during the walk. The same ocean must survive that switch.
    samples=[
        (780,352,80,832,128), (303,1504,152,688,128), (805,1584,712,864,128),
        (389,1320,224,1328,128), (673,1608,512,304,256), (214,1184,832,256,256),
        (672,1560,512,1120,0), (307,1344,544,1040,40),
    ]
    fields=(69725,69734,69750,69767,69768,69793)
    def motion(job):
        room,x,y,z,side=job
        controls="69726:L+RIGHT,69757:,69763:R+UP,69802:"
        def run(rate,smooth):
            path=test_scene(root,exe,state,f"room-{room}-{rate}-{smooth}",fields,controls,
                route=[(69488,room,x,y,z)],scale=2,trace=False,checkpoint=69811,
                options=f"motion_rate={rate}\nsmooth_backgrounds={smooth}\n")
            log=read_trace(path/"planes.csv",5)
            span=[log[n] for n in range(fields[0],69812)]
            require(all(int(row[1])>>16==room and row[2]==side*smooth and row[4] for row in span),
                    f"Background or framing changed in {room}, rate {rate}, smoothing {smooth}")
            require(any(row[3] for row in span)==bool(rate),f"Unexpected motion mode in {room}")
            if room==389:
                require(log[69767][1]!=log[69768][1],"Missed the ship camera change")
            return path
        original=run(0,1)
        smooth=run(1,1)
        modes=[original,smooth]
        if room in (780,389,673,307):
            off=run(1,0)
            modes.append(off)
            require(any((off/f"gpu-{n}.png").read_bytes()!=(smooth/f"gpu-{n}.png").read_bytes()
                        for n in fields),f"Background toggle had no effect in {room}")
        for filename in ["state-1.dss",*(f"shot-{n}.png" for n in fields)]:
            expected=(original/filename).read_bytes()
            require(all((p/filename).read_bytes()==expected for p in modes[1:]),
                    f"Rendering changed {filename} in {room}")
    # Include mesh texels that land on terrain joins. The reference
    # renders for solid and hidden effects use the same camera and tick.
    def alpha(pos):
        path=test_scene(root,exe,state,f"mesh-{pos[0]}",[69725],route=[(69488,*pos)],
                        options="motion_rate=1\n",scale=2,trace=False,mesh=True)
        check_transparency(path,69725,2)
    with ThreadPoolExecutor(workers) as pool:
        list(pool.map(motion,samples))
        print("PASS. Eight camera routes, original backgrounds, 60 FPS and identical states.",flush=True)
        list(pool.map(alpha,[(273,1824,384,1440),(640,416,128,544),(502,736,512,880),
                             (449,880,232,560),(111,64,544,1120),(785,688,192,720)]))
        print("PASS. Six transparent scenes including mesh effects at terrain seams.",flush=True)


def check_scenes(root,exe,states):
    from verify_gpu import WIDE, fixture_rows, rows, require
    # These are literal snapshots. No user progress is modified. Only the
    # controlled walkway view uses the private room-entry hook.
    for gait,button,cap in (("walk","",5),("run","+C",6),("jump","+B",0)):
        out=test_scene(root,exe,states/"planks.dss",gait,[103044,103076,103105],
                       f"103044:UP+LEFT{button},103101:",scale=1)
        c=read_trace(out/"camera.csv",26)
        if gait=="jump":
            require(max(c[n][1] for n in range(103046,103067))>100 and
                    all(c[n][10]==0 for n in range(103046,103069)),"Smoothed a real jump")
        else:
            y=[c[n][8]-c[n][10] for n in range(103058,103103,2)]
            require(y[-1]-y[0]==80 and all(0<=b-a<=cap for a,b in zip(y,y[1:])),f"{gait} camera {y}")
    for kind,opt in (("water","map_crossings=0\n"),("native-water","")):
        out=test_scene(root,exe,states/"crossing.dss",kind,[69491,69492,69569,69570],
                       "69479:UP+RIGHT,69518:,69521:DOWN+LEFT,69582:",options=opt,scale=2,local_water=kind=="native-water")
        c=read_trace(out/"camera.csv",26)
        for n in (69491,69492,69569,69570):
            r=c[n]
            if kind=="water":
                require(r[13]==128 and r[18]==-1 and
                        abs(2*r[14]-r[21]-r[24])<.1 and abs(2*r[15]-r[23]-r[25])<.1,
                        f"Water detached from scenery at {n}")
            else:
                require(r[13]==0 and r[18]>=0,"Water option also disabled geometry")
    print("PASS. Plank walk, run, jump and independent water alignment.",flush=True)

    out=test_scene(root,exe,states/"floor.dss","grass",[142684,142702,142710],"142692:UP,142712:")
    for f in (142684,142702,142710):
        image=rows(out/f"gpu-{f}.png",4*WIDE,960)
        blue=sum(row[i+2]>max(row[i],row[i+1]) for row in image[621:] for i in range(0,len(row),3))
        require(blue==0,f"{blue} background samples between hillside panels at {f}")
    out=test_scene(root,exe,states/"crossing.dss","walkway",[69740],route=[(69488,71,881,1704,542)])
    image=fixture_rows(out/"gpu-69740.png",4)
    require(any(image[320]) and any(image[550]),"Walkway capture was blank")
    require(not any(image[round(434-(x-994)*31/67)+dy][3*x:3*x+3]==bytes((0,48,96))
                    for x in range(995,1160) for dy in (-1,0,1)),"Rear edge shows through the ramp")
    print("PASS. Grass slopes, cutout diagonals and adjoining ramp surfaces.",flush=True)

    for name,post,options in (("dense",1,""),("dense-motion",2,"motion_rate=1\nfilter=2\n")):
        out=test_scene(root,exe,states/"edges.dss",name,[164905,164926,164945,164964,164983,165012],
                       "164936:UP+RIGHT,164994:",options=options,trace=False)
        planes=read_trace(out/"planes.csv",5)
        require(all(n in planes and planes[n][4] for n in range(164900,165016)),
                f"{name} dropped a 4x frame to the native viewport")
        require(any(r[3] for r in planes.values())==(post==2),f"Wrong motion mode in {name}")
        image=rows(out/"gpu-164926.png",4*WIDE*post,960*post)
        require(all(sum(sum(row[side]) for row in image)>100000
                    for side in (slice(300*post),slice(-300*post,None))),
                f"Empty side margins in {name}")
    print("PASS. GPU 4x stayed wide with Original and 60 FPS motion.",flush=True)


def check_water(camera,n,kind):
    from verify_gpu import require
    # All controlled approaches keep the same field of view and pitch.
    # The eye height times the centre divisor should therefore be fixed,
    # even when a return changes the waterline before switching rooms.
    for field in range(n-2,n+2):
        r=camera[field]
        height=r[11]+r[22]-r[19]-(128 if kind in (0x22,0x32) else 0)
        require(r[13]==128 and r[20]>=2 and abs(height*r[16]-541.28)<.1,
                f"Water height changed at {field}")
        require(abs(2*r[15]-r[23]-r[25])<.1,f"Water moved along Z at {field}")
        if kind!=1:
            require(abs(2*r[14]-r[21]-r[24])<.1,f"Water moved along X at {field}")
    if kind==1:
        # The ship scrolls its sea texture by one texel per scene.
        def scroll(r):
            return 2*r[14]-r[21]-r[24]
        require(abs(scroll(camera[n])-scroll(camera[n-1])+2)<.1,"Ship sea stopped or skipped")


def sweep(root,exe,state,maps,workers,aspect=5,motion=False):
    """Walk real exit triggers from controlled approaches. Report direction separately."""
    from verify_gpu import WIDE, WIDTHS, require, rows
    width=WIDTHS[aspect]
    def test(link):
        axis,address,p,q=link
        if address==0x2343e: # approach from the open side
            p,q=q,p
        x,y,z,span=p[1:]
        sign=1 if (x>q[1] if axis=="x" else z>q[3]) else -1
        x=x*16+((span&127)*8 if axis=="z" else -sign*27)
        z=z*16+((span&127)*8 if axis=="x" else -sign*27)
        forward,backward=("DOWN+LEFT","UP+RIGHT") if axis=="x" else ("DOWN+RIGHT","UP+LEFT")
        if sign<0:
            forward,backward=backward,forward
        when=69725
        prefix=""
        if address==0x2343e:
            prefix="".join(f"{n}:PAD_A,{n+5}:," for n in range(69600,69990,22))
            when=70015
        elif address in (0x22dae,0x22dba,0x22dc6):
            # Finish the bird's tutorial on the upper deck.
            prefix="".join(f"{n}:PAD_A,{n+5}:," for n in range(69600,70790,12))
            when=70815
        keys=prefix+f"{when}:{forward},{when+36}:,{when+43}:{backward},{when+104}:"
        fields=[when-4,*range(when+12,when+34),when+43,when+94]
        out=test_scene(root,exe,state,f"link-{address:x}",fields,keys,[(69488,p[0],x,y*8,z)],scale=1,trace=False,aspect=aspect)
        for n in fields:
            frame=out/f"gpu-{n}.png"
            with frame.open("rb") as f:
                require(struct.unpack_from(">II",f.read(24),16)==(width,240),f"Framing at {address:x}/{n}")
        # The three routes through this junction use a stationary actor
        # for a plank that the other side lists as fixed scenery. Sample
        # the middle of the board where the old view exposed the water.
        if address in (0x2238c,0x223a4,0x223b0):
            n=69756 if address==0x223a4 else 69746
            image=rows(out/f"gpu-{n}.png",width,240)
            left=width//2-48
            wood=sum(row[x]>row[x+1]>row[x+2]
                     for row in image[146:152] for x in range(left*3,(left+10)*3,3))
            require(wood>=45,f"Gap at the platform handoff {address:x}, field {n}")
        route=read_trace(out/"route.csv",9)
        camera=read_trace(out/"camera.csv",26)
        changes=[n for n in sorted(route) if n>=when and n-1 in route and
                 route[n][7]!=route[n-1][7] and {route[n][7],route[n-1][7]}=={p[0],q[0]}]
        kind=maps.code[DIRECTORY+8*p[0]+2]
        water=kind in (1,2,0x22,0x32)
        for field in changes:
            for n in (field-1,field):
                r=camera[n]
                require(r[18]==p[0]+q[0]-route[n][7],f"Missing neighbouring page at {address:x}/{n}")
            if water:
                check_water(camera,field,kind)
        if motion and changes:
            # Use the observed transfer times as the reference for a
            # separate 4x run, including the walk back if the gate permits.
            samples=[n+offset for n in changes for offset in (-1,0,1)]
            second=test_scene(root,exe,state,f"motion-{address:x}",samples,keys,[(69488,p[0],x,y*8,z)],
                              options="motion_rate=1\n",scale=4,trace=False)
            poses=read_trace(second/"transitions.csv",7)
            trace=read_trace(second/"camera.csv",26)
            rates=read_trace(second/"planes.csv",5)
            require(all(rates[n][4] for n in range(when,max(samples)+1)),f"Native fallback at {address:x}")
            for n in changes:
                require(all(int(rates[f][1])>>16==route[f][7] for f in (n-1,n)),
                        f"Map timing changed at {address:x}/{n}")
                require(n-1 in poses and poses[n-1][1]>0,f"No moving faces at {address:x}/{n}")
                if water:
                    check_water(trace,n,kind)
                    require(all(abs(trace[n-1][i]+trace[n][i]-2*poses[n-1][i-11])<.0001
                                for i in (14,15,16,17)),f"Missed water midpoint at {address:x}/{n}")
            for n in samples:
                with (second/f"gpu-{n}.png").open("rb") as f:
                    require(struct.unpack_from(">II",f.read(24),16)==(4*WIDE,960),f"4x frame at {address:x}/{n}")
                original=out/f"shot-{n}.png"
                if original.exists():
                    require(original.read_bytes()==(second/original.name).read_bytes(),f"State at {address:x}/{n}")
        return dict(address=address,source=p[0],target=q[0],changes=changes,water=water)
    with ThreadPoolExecutor(workers) as pool:
        results=list(pool.map(test,(e for e in maps.exits if e[2][-1]&128)))
    (root/"walks.json").write_text(json.dumps(results,indent=1))
    require(all(r["changes"] for r in results),"Some exit triggers were not reached")
    require(all(len(r["changes"])>=2 or r["address"] in (0x2356a,0x2359a) for r in results),
            "Missed an expected return crossing")
    print("Seamless pairs visited",len(results),"both ways",sum(len(r["changes"])>=2 for r in results))
    if motion:
        print("4x motion checked at",sum(len(r["changes"]) for r in results),"crossings,",
              sum(len(r["changes"]) for r in results if r["water"]),"over water")


def gallery(root, data, folders):
    """Create an offline, filterable index. Keep room ID, activity and image quality separate."""
    from verify_gpu import WIDE, rows
    from html import escape
    views={}
    for folder in folders:
        for file in folder.glob("area-*/visits.csv"):
            with file.open() as stream:
                for r in csv.reader(stream):
                    if len(r)!=11 or not all(r):
                        continue
                    room,field,ok,actors,faces,effects,joins,overlaps,x,y,z=map(int,r)
                    path=file.parent/f"map-{field}.png"
                    if not ok or not path.is_file():
                        continue
                    rgb=b"".join(rows(path,WIDE,240))
                    # A faded frame, or a character falling through a scripted
                    # entry, is not useful evidence of visible level geometry.
                    light=sum(rgb)/len(rgb)
                    useful=faces>=3 and light>4 and max(rgb)>=64
                    score=(useful,light>4,faces)
                    if room not in views or score>views[room][0]:
                        views[room]=(score,dict(image=path.relative_to(root).as_posix(),field=field,
                            faces=faces,actors=actors,mesh=effects,joins=joins,overlaps=overlaps,
                            position=[x,y,z],visible=useful))
    report={i:v[1] for i,v in sorted(views.items())}
    (root/"views.json").write_text(json.dumps(report,indent=1))
    linked={t[key] for t in data["links"] for key in ("source","target")}
    total=len(data["rooms"])
    useful=sum(v["visible"] for v in report.values())
    print(f"{len(report)}/{total} captured, {useful} with visible scenery. See atlas.html.",flush=True)
    cards=[]
    for room in sorted(data["rooms"],key=lambda r:(r["bank"],r["room"])):
        i=room["room"]
        v=report.get(i)
        asset=room["bank"]
        tags=["visible" if v and v["visible"] else "check"]
        if i in linked:
            tags.append("linked")
        label=f"{i:03X} &nbsp; · &nbsp; Bank {asset:02X} &nbsp; / &nbsp; Page {room['page']:02X}"
        if v:
            name=escape(v["image"],quote=True)
            photo=f'<a href="{name}"><img loading="lazy" src="{name}" alt="Room {i:03X}"></a>'
            stats=f"{v['faces']} faces · {v['actors']} actors · {v['mesh']} mesh effects"
            if v["mesh"]:
                tags.append("mesh")
        else:
            photo='<div>Awaiting a matching scene</div>'
            stats="No stable frame"
            tags.append("missing")
        cards.append(f'<article data-tags="{" ".join(tags)}">{photo}<b>{label}</b>{stats}</article>')
    head="""<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><title>Dark Savior • Room survey</title>
<style>
*{box-sizing:border-box}body{font:15px/1.45 system-ui;color:#b3c4d2;background:#0c1520;margin:3vw}
h1,b{color:#f7e8c9}h1{margin:0}p{max-width:75ch}
nav{position:sticky;top:0;z-index:1;background:#0c1520ef;padding:14px 0;display:flex;gap:12px;align-items:center;flex-wrap:wrap}
input,select{padding:.6em .9em;border:1px solid #5c7285;background:#172537;color:#fff;border-radius:4px;font:inherit}
main{display:grid;grid-template-columns:repeat(auto-fill,minmax(min(100%,315px),1fr));gap:18px}
article{background:#152433;padding:10px;border-bottom:2px solid #425468}
article[data-tags^=check]{border-color:#da925d}
b{display:block;margin:8px 0 2px}img,article div{width:100%;aspect-ratio:16/9;background:#070c14;display:block;image-rendering:pixelated}
article div{display:grid;place-items:center}output{color:#f6c370}
</style><h1>Room survey</h1>"""
    footer="""<nav><input type="search" placeholder="Room or bank" aria-label="Room or bank">
<select aria-label="View"><option value="visible">Visible scenery</option><option value="linked">Connected maps</option>
<option value="mesh">Mesh effects</option><option value="check">Needs another look</option>
<option value="missing">Missing frames</option><option value="">All records</option></select><output></output></nav>
<main>"""+"".join(cards)+"""</main><script>
const find=s=>document.querySelector(s), items=[...document.querySelectorAll('article')];
function filter(){
 let n=0, q=find('input').value.toLowerCase(), kind=find('select').value;
 for(const card of items){
  card.hidden=!(card.dataset.tags.includes(kind)&&card.querySelector('b').textContent.toLowerCase().includes(q));
  if(!card.hidden)n++;
 }
 find('output').textContent=n+' rooms';
}
document.oninput=filter;filter();
</script></html>"""
    note=(f"<p>{useful} views with visible scenery · {len(report)} captures · {total} room records</p>"
          "<p>Controlled camera visits on a private test save. A view can show scenery without proving "
          "story access or correct draw order. The amber rule marks dim, empty or missing views. "
          "Room and bank numbers are hexadecimal. Open any image for the original capture.</p>")
    (root/"atlas.html").write_text(head+note+footer,encoding="utf-8")
    return report


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--state",type=Path,help="Field 69479 US state. Omit for disc checks only.")
    parser.add_argument("--scenes",type=Path,help="Directory of private planks, crossing, floor and edges states.")
    parser.add_argument("--walks",action="store_true",help="Test seamless exits from --state instead of capturing the atlas.")
    parser.add_argument("--walk-motion",action="store_true",help="Repeat the crossings at 4x with 60 FPS motion.")
    parser.add_argument("--effects",action="store_true",help="Check camera motion, backgrounds and mesh from --state.")
    parser.add_argument("--depth",action="store_true",help="Check flush surfaces. Add --state for a depth atlas and gate tests.")
    parser.add_argument("--walk-aspect",choices=("16:9","21:9","32:9"),default="16:9")
    parser.add_argument("--workers",type=int,choices=range(1,5),default=2)
    parser.add_argument("--cue",type=Path)
    args=parser.parse_args()
    if args.walk_motion:
        args.walks=True
    if (args.walks or args.effects) and not args.state:
        parser.error("--walks and --effects require --state")
    if args.depth and (args.walks or args.effects):
        parser.error("--depth uses the atlas. Run --walks and --effects separately.")
    base=Path(__file__).resolve().parent
    os.chdir(base)
    root=Path(tempfile.mkdtemp(prefix="maps-",dir="build")).resolve()
    print(root,flush=True)
    cue=args.cue or Path(Path("PC/disc.txt").read_text().strip())
    maps=Maps(cue)
    data=maps.audit()
    banks=check_lights(cue,maps,data['rooms'])
    if args.depth:
        import verify_depth
        verify_depth.static_overlaps(maps,banks,data["rooms"])
        pairs=[room["flushPairs"] for room in data["rooms"]]
        print(f"{sum(pairs)} possible flush overlaps in {sum(n>0 for n in pairs)} entries",flush=True)
    del banks
    (root/"audit.json").write_text(json.dumps(data,indent=1))
    errors=sum(len(row["errors"]) for row in data["rooms"])
    print(f"{len(data['rooms'])} room records, {data['exits']} exits, {len(data['links'])} linked crossings, "
          f"{errors} invalid model references",flush=True)
    if args.state or args.scenes:
        import compile_pc
        compile_pc.PC=root/"player"
        compile_pc.build(gpu_test=True)
        (compile_pc.PC/"disc.txt").write_text(str(cue.resolve()))
        exe=compile_pc.PC/"DarkSavior.exe"
        if args.scenes:
            check_scenes(root,exe,args.scenes)
        if args.effects:
            check_effects(root,exe,args.state,args.workers)
        if args.walks:
            sweep(root,exe,args.state,maps,args.workers,{"16:9":5,"21:9":6,"32:9":7}[args.walk_aspect],
                  args.walk_motion)
        elif args.state and not args.effects:
            survey(root,exe,args.state,data['rooms'],args.workers,depth=args.depth)
            views=gallery(root,data,[root])
            retry=[r for r in data['rooms'] if r['placements']>1
                   and not views.get(r['room'],{}).get('visible')]
            if retry:
                survey(root/"retry",exe,args.state,retry,args.workers,attempt=3,depth=args.depth)
                gallery(root,data,[root,root/"retry"])
            if args.depth:
                verify_depth.analyze(root)
                check_panels(root,exe,args.state,data["rooms"])
    if errors:
        raise SystemExit("Inspect the failing models in audit.json")


if __name__=="__main__":
    main()
