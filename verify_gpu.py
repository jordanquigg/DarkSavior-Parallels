"""D3D11 presentation and input tests on the player's own US disc."""
from pathlib import Path
import argparse
import hashlib
import os
import shutil
import statistics
import struct
import subprocess
import tempfile
import zlib

import compile_pc
from verify import HOME, SHIP, SHIP_FRAMES, require
from verify_checkpoints import BATTLE, remaining_inputs


def rows(path, width, height):
    data = path.read_bytes()
    require(struct.unpack_from(">II", data, 16) == (width, height), f"Unexpected resolution at {path}")
    pixels = zlib.decompress(data[data.index(b"IDAT")+4:])
    stride = 3*width + 1
    require(len(pixels) == stride*height and not any(pixels[::stride]), str(path))
    return [pixels[i+1:i+stride] for i in range(0, len(pixels), stride)]


def check_transparency(path, field, scale):
    def read(prefix):
        return rows(path/f"{prefix}-{field}.png", 428*scale, 240*scale)

    on, off, solid, under, restored = map(read, ("gpu", "mesh", "solid", "under", "restored"))
    require(on == restored, f"Toggling transparency changed the held scene at {field}")
    if scale == 1:
        native = rows(path/f"shot-{field}.png", 352, 240)
        require(native == [line[114:-114] for line in off], f"Mesh differs from native at {field}")
    changed = 0
    for y, (a, b, front, back) in enumerate(zip(on, off, solid, under)):
        if front == back:
            require(a == b == front, f"Uncovered row changed at {field}/{y}")
            continue
        # Both mesh phases use the same pixel location, even at 4x.
        blend = bytes((x+z+1)//2 for x,z in zip(front,back))
        checker = bytes(z if (i//(3*scale) ^ y//scale) & 1 else x
                        for i,(x,z) in enumerate(zip(front,back)))
        require(a == blend and b == checker, f"Wrong mesh coverage at {field}/{y}")
        changed += sum(x != z for x,z in zip(front,back))
    require(changed > 500, f"No visible mesh to test at {field}")


def check_characters(root, field):
    # Walking towards the pier at +15% and 4x. Bounds cover Garian, Jack,
    # the three people across the water and their half-step positions.
    areas=[(760,312,980,630),(856,158,1048,284),(828,0,975,225),
           (482,0,630,141),(1280,0,1472,185)]
    def frame(folder,prefix):
        return rows(root/folder/f"{prefix}-{field}.png",1712,960)
    off=frame("walk","gpu")
    on=frame("characters","gpu")
    changed=[0]*len(areas)
    for a,b,restored,preview in zip(off,on,frame("characters","back"),frame("characters","switch")):
        # Hardware anisotropic filtering can round water by one channel step.
        for x,y in ((a,preview),(b,restored)):
            require(x==y or all(abs(i-j)<=1 for i,j in zip(x,y)),f"Wrong live character toggle at {field}")
    for y,(a,b) in enumerate(zip(off,on)):
        if a==b:continue
        for j in range(0,len(a),3):
            if a[j:j+3]==b[j:j+3] or all(abs(a[k]-b[k])<=1 for k in range(j,j+3)):continue
            for i,(left,top,right,bottom) in enumerate(areas):
                if left<=j//3<right and top<=y<bottom:
                    changed[i]+=1
                    break
            else:
                raise RuntimeError(f"Change outside character bounds at {field}, pixel {j//3},{y}")
    require(changed[0]>3000 and min(changed[1:])>100,f"Missing character filtering at {field}: {changed}")


def check_environments(root, field, characters):
    # Compare the live switch on a paused scene against independent runs.
    # The two moving fields cover a full step and an intermediate pose.
    off, on = ("characters","both") if characters else ("walk","scenery")
    def frame(folder, prefix="gpu"):
        return rows(root/folder/f"{prefix}-{field}.png",1712,960)
    original, filtered = frame(off), frame(on)
    for expected,prefix in ((original,"switch"),(filtered,"back")):
        for a,b in zip(expected,frame(on,prefix)):
            require(a==b or all(abs(x-y)<=1 for x,y in zip(a,b)),f"Live environment toggle at {field}")

    def changed(x,y,right,bottom):
        return sum(abs(i-j)>1 for a,b in zip(original[y:bottom],filtered[y:bottom])
                   for i,j in zip(a[x*3:right*3],b[x*3:right*3]))
    require(changed(96,420,408,544)==0 and changed(850,402,874,454)==0 and changed(852,342,876,380)==0,
            f"Open water or Garian changed with environment filtering at {field}")
    require(changed(952,400,1344,680)>20000 and changed(410,665,720,943)>20000,
            f"Missing pier texture changes at {field}")


def check_hd2d(root, exe, state, scene):
    # Same held field for every combination. Check original Scale2x
    # decisions as well as the direct output path and the native HUD.
    field, scale, filter_id, controls = {
        "port": (1979,4,0,"1970:"),
        "counter": (24892,2,0,"24890:"),
        "street": (35377,2,2,"35367:"),
        "crew": (3082,2,0,"3010:PAD_A,3023:"),
    }[scene]
    out=root/("hd2d-"+scene)
    out.mkdir()
    shutil.copyfile(state,out/"state-1.dss")
    (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\naspect=5\nvsync=0\n"
        f"internal_resolution={scale}\nfilter={filter_id}\nmotion_rate=1\ntrue_transparency=1\nhd_dialogue=1\n")
    env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",DS_TEST_HD2D="1")
    if scene!="crew":env["DS_TEST_SLIDERS"]="1"
    with (out/"test.log").open("wb") as log:
        subprocess.run([exe,"--out",out,"--restore-slot","1","--input",controls,
                        "--vblanks",str(field+4),"--shot",str(field)],
                       check=True,stdout=log,stderr=log,timeout=60,env=env,creationflags=subprocess.CREATE_NO_WINDOW)
    def picture(name):
        return out/f"{name}-{field}.png"
    def digest(name):
        return hashlib.sha256(picture(name).read_bytes()).digest()
    original=digest("gpu")
    require(original==digest("zero")==digest("back"),f"Zero or Off changed the held {scene} picture")
    require(digest("custom")==digest("full") and len({original,digest("light"),digest("full")})==3,
            f"Unexpected HD-2D preset at {scene}")
    if scene in ("street","counter"):
        require(digest("hd2d_focus")==original,"Outdoor focus leaked into a fight or indoor scene")
        require(digest("hd2d_lights") not in {original,digest("hd2d_bloom")},
                f"Missing local light sources in {scene}")
    if scene=="port":
        channels=["shading","rim","contact","occlusion","bloom","haze","tone","focus","vignette"]
        require(len({original,*(digest("hd2d_"+k) for k in channels)})==1+len(channels),
                "Missing or duplicate HD-2D control")
        # Water shows through gaps in the sprite. Use the rim-only pass
        # to locate exposed character pixels, then sample the solid core,
        # the near walkway and the distant island separately.
        a,b,rim=(rows(picture(name),1712,960) for name in ("gpu","hd2d_focus","hd2d_rim"))
        edge=[(y,k) for y in range(304,645) for k in range(770*3,956*3,3)
              if a[y][k:k+3]!=rim[y][k:k+3]]
        require(len(edge)>100 and all(a[y][k:k+3]==b[y][k:k+3] for y,k in edge),
                "Distance blur touched Garian's silhouette")
        for x,y,r,bottom in ((840,380,880,560),(815,540,912,595),(610,662,950,729)):
            require(all(src[x*3:r*3]==dst[x*3:r*3] for src,dst in zip(a[y:bottom],b[y:bottom])),
                    "Distance blur touched Garian or the near walkway")
        require(sum(src[200*3:600*3]!=dst[200*3:600*3] for src,dst in zip(a[90:200],b[90:200]))>90,
                "Distant island stayed in focus")
        require(digest("hd2d_lights")==original,"Unexpected spill in an unlit area")
        # Replacing the hard oval brightens its old edge while the
        # feathered footprint darkens the floor beyond that edge.
        shadow=rows(picture("hd2d_contact"),1712,960)
        delta=[v-u for src,dst in zip(a[570:650],shadow[570:650])
               for u,v in zip(src[750*3:960*3],dst[750*3:960*3])]
        require(max(delta)>8 and min(delta)<-4,"Character shadow lost its feathered edge")
    elif scene=="counter":
        a,b=(rows(picture(name),856,480) for name in ("gpu","hd2d_lights"))
        def spill(x,y,r,bottom,channel):
            return sum(dst[k]-src[k] for src,dst in zip(a[y:bottom],b[y:bottom])
                       for k in range(x*3+channel,r*3,3))/((r-x)*(bottom-y))
        # The wall lamp is pink and the neon sign is blue. Check spill
        # on the bartender and an unlit part of the floor as well.
        require(spill(5,32,45,69,0)>12 and spill(590,36,740,98,2)>12 and
                spill(563,171,597,200,2)>2 and spill(315,405,415,465,0)==0,
                "Café lighting lost its colour, falloff or character receiver")
    else:
        size=scale*(2 if filter_id==2 else 1)
        a,b=(rows(picture(name),428*size,240*size) for name in ("gpu","full"))
        regions=([(260,104,336,180),(356,72,778,110),(950,74,1386,112),(1378,104,1448,184)]
                 if scene=="street" else [(128,52,164,88),(208,316,641,431)])
        for x,y,r,bottom in regions:
            require(all(src[x*3:r*3]==dst[x*3:r*3] for src,dst in zip(a[y:bottom],b[y:bottom])),
                    f"HD-2D changed a HUD or dialogue region at {scene}")
    print(f"PASS. HD-2D presets, live preview and original pixels restored at {scene}.",flush=True)


def check_port(root, exe, state):
    # Private J.Port field 1970 snapshot. These four fields share one
    # water texture and include a full step, its midpoint and a new step.
    fields = range(2004,2008)
    def sample(name, motion, distance, walk=True, characters=False, scenery=False):
        out = root/name
        out.mkdir()
        shutil.copyfile(state, out/"state-1.dss")
        (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\naspect=5\n"
            f"internal_resolution=4\nvsync=0\ncamera_distance={distance}\nmotion_rate={motion}\n")
        args = [exe,"--out",out,"--restore-slot","1","--vblanks","2013","--checkpoint-at","2011",
                "--shot",",".join(map(str,fields)),"--input","1970:UP" if walk else "1970:"]
        env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy")
        if characters:env["DS_TEST_FILTER_ACTORS"]="1"
        if scenery:env.update(DS_TEST_ENVIRONMENTS="1",DS_TEST_FILTER_WORLD="1")
        elif characters:env["DS_TEST_CHARACTERS"]="1"
        with (out/"test.log").open("wb") as log:
            subprocess.run(args, check=True, stdout=log, stderr=log, timeout=60,
                           env=env,
                           creationflags=subprocess.CREATE_NO_WINDOW)
        if walk:
            require(hashlib.sha256((out/"shot-2004.png").read_bytes()).hexdigest()[:16]=="08cf53955081b18d",
                    "Expected the US pier snapshot at field 1970")
        # Open water clear of Jack, the pier and the HUD at both distances.
        return [[r[96*3:408*3] for r in rows(out/f"gpu-{n}.png",1712,960)[420:544]] for n in fields]

    fast = sample("walk",1,2)
    require(len({b"".join(f) for f in fast})==4, "Water held on alternate moving refreshes")
    require(any(f[y]!=f[y+1] for f in fast for y in range(0,124,4)), "Water stuck at 1x resolution")
    # At +15% the four world units travelled per refresh project to
    # roughly (-11,+4) GPU pixels here. Follow the same ripples so that
    # unrelated motion, shimmer or a screen dissolve cannot pass.
    for a,b in zip(fast,fast[1:]):
        error = statistics.mean(abs(x-y) for j in range(36,100)
                                for x,y in zip(a[j][300:660], b[j+4][267:627]))
        require(error < 1.2, f"Water drift against the moving camera ({error:.2f})")
    slow = sample("original",0,2)
    require(fast[::2]==slow[::2] and slow[::2]==slow[1::2], "Original water cadence or full steps changed")
    require(sample("near",1,0)[0]!=fast[0], "Water ignored the camera distance")
    still = sample("idle",1,2,False)
    require(all(f==still[0] for f in still), "Stationary water drifted within a single texture cel")
    sample("characters",1,2,characters=True)
    sample("scenery",1,2,scenery=True)
    sample("both",1,2,characters=True,scenery=True)
    for n in (2004,2005):
        check_characters(root,n)
        for characters in (False,True):
            check_environments(root,n,characters)
    for folder in ("near","original","characters","scenery","both"):
        require((root/folder/"state-1.dss").read_bytes()==(root/"walk"/"state-1.dss").read_bytes(),
                f"{folder} presentation changed gameplay")
    print("PASS. J.Port water, experimental filter comparisons, camera distance and snapshots.")


def check_texture_motion(folder):
    # Follow fixed points on two textured faces through a half-step.
    # The trace is in half pixels. Project at 4x with the +15% lens.
    fields=(2024,2025,2026)
    poses={}
    for line in (folder/"poses.csv").read_text().splitlines():
        n,serial,half,key,src,ctrl,*xy=map(int,line.split(","))
        if n in fields:
            poses[n,key]=[(858+round((x-352)*200/115),482+round((y-240)*200/115))
                          for x,y in zip(xy[::2],xy[1::2])]
    def brightness(frame,x,y):
        i,j=int(x),int(y)
        def sample(r,c):
            red,green,blue=frame[r][3*c:3*c+3]
            return (red+2*green+blue)/4
        u,v=x-i,y-j
        return ((1-v)*((1-u)*sample(j,i)+u*sample(j,i+1))
                +v*((1-u)*sample(j+1,i)+u*sample(j+1,i+1)))
    pictures={p:[rows(folder/f"{p}-{n}.png",1712,960) for n in fields] for p in ("switch","gpu")}
    for name,key in (("wall",0x060E55400606E37C),("pier",0x060E55000606D144)):
        error=[0.,0.]
        for a in range(15,82,2):
            for b in range(30,70,2):
                u,v=a/100,b/100
                weights=((1-u)*(1-v),u*(1-v),u*v,(1-u)*v)
                points=[tuple(sum(c*w for c,w in zip(coord,weights)) for coord in zip(*poses[n,key]))
                        for n in fields]
                for i,prefix in enumerate(("switch","gpu")):
                    x,y,z=[brightness(frame,*point) for frame,point in zip(pictures[prefix],points)]
                    error[i]+=abs(x-y)+abs(y-z)
        require(error[1]<0.7*error[0],f"HD {name} texture instability: {error}")


def check_bridge(root, exe, state):
    # Walk along the bird bridge from the private US slot at field 1932.
    # At 2026 P002 starts submitting the building as its centre enters
    # range. Its side wall has been visible in the wider view for a while.
    fields = [2010,2024,2025,2026]
    def sample(name, aspect, distance, hd=False):
        out = root/name
        out.mkdir()
        shutil.copyfile(state,out/"state-1.dss")
        (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\n"
            f"aspect={aspect}\ninternal_resolution={4 if hd else 1}\nvsync=0\ncamera_distance={distance}\nmotion_rate=1\n")
        args = [exe,"--out",out,"--restore-slot","1","--vblanks","2041","--checkpoint-at","2039",
                "--shot",",".join(map(str,fields)),"--input","1932:UP,2000:LEFT"]
        env=dict(os.environ,DS_TEST_WINDOW="1",DS_MOTION_TRACE="1",SDL_AUDIO_DRIVER="dummy")
        if hd:env.update(DS_TEST_ENVIRONMENTS="1",DS_TEST_FILTER_WORLD="1")
        with (out/"test.log").open("wb") as log:
            subprocess.run(args, check=True, stdout=log, stderr=log, timeout=60,
                           env=env,
                           creationflags=subprocess.CREATE_NO_WINDOW)
        return out

    wide=sample("wide",5,2)
    wall={}
    for line in (wide/"poses.csv").read_text().splitlines():
        n,serial,half,key,src,ctrl,*xy=map(int,line.split(","))
        if n in fields and key==(0x060e5540<<32 | 0x0606e30c):
            wall[n]=xy
    require(set(wall)==set(fields), "Left building popped in at the bird bridge")
    require(all(a+c==2*b and abs(a-c)<=12 for a,b,c in zip(wall[2024],wall[2025],wall[2026])),
            "Discontinuity as the building entered the original draw list")
    for folder, width, edge in ((wide,428,45),(sample("sides",5,0),428,23),
                                (sample("distance",2,2),352,9)):
        for n in fields[1:]:
            image=rows(folder/f"gpu-{n}.png",width,240)
            # Light grey brick on the side wall, distinct from brown rock.
            brick=sum(row[i+2]>=32 and abs(row[i]-row[i+1])<=8
                      for row in image[4:24] for i in range(0,3*edge,3))
            require(brick>30, f"Missing side wall in {folder} at {n}")
        require((folder/"state-1.dss").read_bytes()==(wide/"state-1.dss").read_bytes(),
                "Camera selection changed the game state")
    hd=sample("hd-bridge",5,2,True)
    check_texture_motion(hd)
    for n in fields[1:]:
        image=rows(hd/f"gpu-{n}.png",1712,960)
        brick=sum(row[i+2]>=32 and abs(row[i]-row[i+1])<=8
                  for row in image[16:96] for i in range(0,3*180,3))
        require(brick>480,f"HD side wall missing at {n}")
    require((hd/"state-1.dss").read_bytes()==(wide/"state-1.dss").read_bytes(),"HD bridge changed gameplay")
    print("PASS. Bird bridge building stays visible through the original culling boundary at 1x and HD 4x.")


def check_planes(root, exe, deck=None):
    # Each rectangle contains only the background, even on the extra
    # refresh. This keeps the test independent of actor and HUD movement.
    if deck:
        name, state, keys = "sea", deck, remaining_inputs(BATTLE,2600)
        samples = [(2710,128,(10,57,155,122))]
    else:
        name, keys = "demo", ""
        samples = [(3172,128,(284,199,415,237)),(4747,256,(280,9,406,116))]
        start = root/"demo-start"
        start.mkdir()
        with (start/"test.log").open("wb") as log:
            subprocess.run([exe,"--headless","--out",start,"--checkpoint-at","3140","--vblanks","3143"],
                           check=True,stdout=log,stderr=log,timeout=90,creationflags=subprocess.CREATE_NO_WINDOW)
        state = start/"state-1.dss"
    fields = [n for first,_,_ in samples for n in range(first,first+8)]
    if not deck:
        fields.append(5187)
    def play(rate):
        out = root/f"{name}-{rate}"
        out.mkdir()
        shutil.copyfile(state,out/"state-1.dss")
        (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\naspect=5\n"
            f"internal_resolution=4\nvsync=0\ncamera_distance=2\nmotion_rate={rate}\ntrue_transparency=1\n")
        args = [exe,"--out",out,"--restore-slot","1","--vblanks",str(fields[-1]+6),
                "--checkpoint-at",str(fields[-1]+3),"--shot",",".join(map(str,fields))]
        if keys:
            args.extend(["--input",keys])
        with (out/"test.log").open("wb") as log:
            subprocess.run(args,check=True,stdout=log,stderr=log,timeout=150,
                           env=dict(os.environ,DS_TEST_WINDOW="1",DS_PLANE_TRACE="1",SDL_AUDIO_DRIVER="dummy"),
                           creationflags=subprocess.CREATE_NO_WINDOW)
        return out

    original, fast = play(0), play(1)
    for f in ["state-1.dss",*(f"shot-{n}.png" for n in fields)]:
        require((original/f).read_bytes()==(fast/f).read_bytes(),f"Background motion changed {f}")
    trace = {}
    for line in (fast/"planes.csv").read_text().splitlines():
        n,location,side,half,enhanced = map(int,line.split(","))
        trace[n] = (side,half,enhanced)
    for first,side,(left,top,right,bottom) in samples:
        def region(out,n):
            frame = rows(out/f"gpu-{n}.png",1712,960)
            return [r[left*12:right*12] for r in frame[top*4:bottom*4]]
        slow, quick = [[region(out,n) for n in range(first,first+8)] for out in (original,fast)]
        require(all(trace.get(first+i)==(side,i%2,1) for i in range(8)),f"Missing plane at {first}")
        require(quick[::2]==slow[::2]==slow[1::2],f"Original background cadence changed at {first}")
        require(len({b"".join(r) for r in quick})==8,f"Repeated moving background at {first}")
        require(any(quick[0][y]!=quick[0][y+1] for y in range(0,len(quick[0]),4)),
                f"Background stuck at native resolution at {first}")
    if not deck:
        require(all(trace.get(n,(0,))[0]==256 for n in range(5147,5188)),"Lost mist during camera tilt")
        image = rows(fast/"gpu-5187.png",1712,960)
        # At +15% the projected horizon crosses row 391. In the open
        # strip on the left, blue clouds give way to grey-green mist.
        def blue(y):
            return sum(image[y][2:600:3])-sum(image[y][1:600:3])
        require(blue(387)>1000 and blue(395)<-1000,"Tower sky and mist misplaced")
    print(f"PASS. {name} backgrounds at 4x, eight moving refreshes, original cadence and identical state.",flush=True)


def check_gate(root, exe, state):
    # US field 22708. Walking right brings the tile next to the gate
    # inside the original view. It shares the backdrop's depth bucket.
    fields = (22716,22728,22729,22730)
    floor, backdrop = 0x060E632006071260, 0x060E5F8006073210
    for aspect, margin in ((2,0),(5,38)):
        out = root/f"gate-{aspect}"
        out.mkdir()
        shutil.copyfile(state,out/"state-1.dss")
        (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\n"
            f"aspect={aspect}\ninternal_resolution=4\nvsync=0\ncamera_distance=2\nmotion_rate=1\n")
        args = [exe,"--out",out,"--restore-slot","1","--vblanks","22737",
                "--shot",",".join(map(str,fields)),"--input","22708:RIGHT","--checkpoint-at","22735"]
        with (out/"test.log").open("wb") as log:
            subprocess.run(args,check=True,stdout=log,stderr=log,timeout=60,
                           env=dict(os.environ,DS_TEST_WINDOW="1",DS_MOTION_TRACE="1",SDL_AUDIO_DRIVER="dummy"),
                           creationflags=subprocess.CREATE_NO_WINDOW)
        poses = {n:{} for n in fields}
        for line in (out/"poses.csv").read_text().splitlines():
            n,serial,half,key,src,ctrl,*xy = map(int,line.split(","))
            if n in poses and key in (floor,backdrop):
                poses[n][key] = (ctrl,xy)
        for n,faces in poses.items():
            require(set(faces)=={floor,backdrop},f"Missing gate geometry at {n}")
            ctrl,xy = faces[floor]
            require(bool(ctrl & 0x10000)==(n<=22728),f"Unexpected gate culling boundary at {n}")
            # Follow an interior patch near vertex D, clear of the guard.
            # Trace coordinates include half steps. Apply the 4x, +15% lens.
            x,y = [4*centre+2+round((0.15*a+0.15*c+0.70*d-2*centre)*200/115)
                   for (a,b,c,d),centre in zip((xy[::2],xy[1::2]),(176,120))]
            x += 4*margin
            picture = rows(out/f"gpu-{n}.png",4*(352+2*margin),960)
            require(all(min(row[3*(x-4):3*(x+5)])>80 for row in picture[y-3:y+4]),
                    f"Black gap in gate floor at {n}, aspect {aspect}")
            require(list(faces)==[backdrop,floor],f"Gate backdrop covers floor at {n}")
    require((root/"gate-2/state-1.dss").read_bytes()==(root/"gate-5/state-1.dss").read_bytes(),
            "Gate view changed gameplay")
    print("PASS. Gate floor stays visible across the culling boundary at both widths, identical game state.")


def overlap_frames(root,exe,state,name,fields,keys,*,distance=2,rate=1):
    out = root/name
    out.mkdir()
    shutil.copyfile(state,out/"state-1.dss")
    (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\naspect=5\n"
        f"internal_resolution=2\nvsync=0\ncamera_distance={distance}\nmotion_rate={rate}\n")
    args = [exe,"--out",out,"--restore-slot","1","--vblanks",str(max(fields)+4),
            "--shot",",".join(map(str,fields)),"--input",keys]
    with (out/"test.log").open("wb") as log:
        subprocess.run(args,check=True,stdout=log,stderr=log,timeout=90,
                       env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy"),
                       creationflags=subprocess.CREATE_NO_WINDOW)
    return [rows(out/f"gpu-{n}.png",856,480) for n in fields]


def check_cafe(root,exe,gate):
    # Walk from the gate into the café, finish the conversation and
    # compare the same countertop with and without the bartender behind it.
    talk = ",".join(f"{n}:Y,{n+3}:,{n+12}:A,{n+17}:" for n in range(23132,24572,24))
    keys = ("22708:DOWN,22858:UP+LEFT,23130:,"+talk+
            ",24574:UP+LEFT,24720:UP+RIGHT,24830:")
    behind,clear = overlap_frames(root,exe,gate,"cafe",[24892,25028],keys)
    require(behind!=clear,"Bartender did not walk")
    require(all(behind[y][528*3:538*3]==clear[y][528*3:538*3] for y in range(228,233)),
            "Bartender cuts through the counter")
    print("PASS. The counter stays solid while the bartender moves.")


def check_basin(root,exe,state):
    image, = overlap_frames(root,exe,state,"basin",[45534],"45525:")
    # The two rows immediately above this patch include the grey back rim.
    require(all(image[y][3*x+2]>image[y][3*x] for y in range(266,270) for x in range(418,425)),
            "Garian's legs cover the inside of the basin")
    print("PASS. Basin hides Garian's legs.")


def check_cabinet(root,exe,state):
    image, = overlap_frames(root,exe,state,"cabinet",[52738],"52729:")
    # On the bed, the shelf used to erase the left half of Garian's head.
    require(sum(image[y][3*x]>150 for y in range(178,199) for x in range(412,421))>30,
            "Wall cabinet covers Garian on the bed")
    print("PASS. Garian stays in front of the cabinet on the bed.")


def check_arch(root,exe,state):
    # Jump straight up in front of a multisection wall. The arch used to
    # hide the head on ascent and descent and cover the chest at the apex.
    fields=(55024,55028,55036,55040,55044)
    pictures=overlap_frames(root,exe,state,"arch",fields,"55011:B",distance=0,rate=0)
    for n,image in zip(fields,pictures):
        if n in (55024,55044):
            hair=sum(row[3*x]>=200 and row[3*x+1]>=120 and row[3*x+2]<100
                     for row in image[144:184] for x in range(394,447))
            require(hair>100,f"Arch covers Garian's head at {n} ({hair} hair pixels)")
        else:
            stone=sum(48<=rgb[1]<=152 and max(rgb)-min(rgb)<=28 for row in image[202:216]
                      for rgb in (row[3*x:3*x+3] for x in range(407,436)))
            require(stone<300,f"Arch covers Garian's chest at {n} ({stone} stone pixels)")
    print("PASS. Garian stays in front of the arch throughout the jump.")


def check_logs(root,exe,state):
    # This part of the moving platform stays above the water, even at
    # the bottom of the cycle. Both horizontal joints pass through it.
    fields=(59718,59729,59737,59754,59776)
    pictures=overlap_frames(root,exe,state,"logs",fields,"59697:",distance=0,rate=0)
    require(pictures[0]!=pictures[2],"Platform did not move")
    for n,image in zip(fields,pictures):
        water=sum(row[x*3+2]>row[x*3]+10 for row in image[234:315] for x in range(301,330))
        require(water==0,f"Water leaks between platform sections at {n} ({water} pixels)")
        if n==59729:
            require(all(row[x*3+2]<=row[x*3]+10 for row in image[200:230] for x in range(324,370)),
                    "Water visible just under the platform rim")
        require(any(row[x*3+2]>row[x*3]+50 for row in image[330:356] for x in range(301,330)),
                f"Lost the waterline at {n}")
    print("PASS. Moving platform stays joined above the waterline.")


def check_street(root,exe,state):
    def attacks(direction):
        return ",".join(f"{n}:{direction+'+' if direction else ''}A,{n+8}:{direction}"
                        for n in range(35367,36325,37))
    standing, = overlap_frames(root,exe,state,"street",[35565],attacks("RIGHT"))
    ko, = overlap_frames(root,exe,state,"knockout",[36324],attacks(""))
    # The support is grey. A fighter's clothing and skin have distinct
    # colours in both poses, even where the pole used to cross the sprite.
    for picture,x,y,w,h in ((standing,485,135,18,59),(ko,501,245,12,27)):
        grey = sum(max(rgb)-min(rgb)<=10 for row in picture[y:y+h]
                   for rgb in (row[3*i:3*i+3] for i in range(x,x+w)))
        require(grey<w*h//8,"Café post in front of a fighter")
    print("PASS. Fighters stay visible beside the café post through knockout.")


def check_dma(root,exe,state):
    # A real snapshot made in the stuck display-list upload before Bios.
    # Verify that the game's event runs and combat starts without a skip.
    out=root/"dma"
    out.mkdir()
    shutil.copyfile(state,out/"state-1.dss")
    (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\nvsync=0\n"
                                    "internal_resolution=1\naspect=5\nmotion_rate=0\n")
    args=[exe,"--out",out,"--restore-slot","1","--shot","76592,76815,76899,77029,77115",
          "--vblanks","77120","--input","76850:PAD_A,76856:,76878:PAD_A,76884:"]
    with (out/"test.log").open("wb") as log:
        subprocess.run(args,check=True,stdout=log,stderr=log,timeout=60,creationflags=subprocess.CREATE_NO_WINDOW,
                       env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",DS_PLANE_TRACE="1"))
    log=(out/"test.log").read_text(errors="replace")
    require(log.count("Restoring completed VDP1 DMA0 interrupt")==1,"Missing or repeated completion")
    frames=[int(row.split(",")[1]) for row in (out/"planes.csv").read_text().splitlines()]
    require(frames[0]==0x400000 and any(n>>16==0x40 and n&255 for n in frames),"Bios battle never started")
    pictures=[(out/f"gpu-{n}.png").read_bytes() for n in (76592,76815,76899,77029,77115)]
    require(len(set(pictures))==5,"Display list stalled again")
    print("PASS. The frozen checkpoint resumes, plays the introduction and reaches the Bios fight.")


def check_crossing(root, exe, state):
    # The plank bridge spans two coordinate systems. Capture both sides
    # of the handoff so a late pop cannot pass as a correct final frame.
    fields=(69486,69491,69492,69495,69514,69543,69560,69569,69570,69572)
    out=root/"crossing"
    out.mkdir()
    shutil.copyfile(state,out/"state-1.dss")
    (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\nvsync=0\nmotion_rate=0\n"
                                    "aspect=5\ninternal_resolution=2\ntrue_transparency=1\n")
    args=[exe,"--out",out,"--restore-slot","1","--input","69479:UP+RIGHT,69518:,69521:DOWN+LEFT,69582:",
          "--vblanks","69588","--checkpoint-at","69585","--shot",",".join(map(str,fields))]
    with (out/"test.log").open("wb") as log:
        subprocess.run(args,check=True,stdout=log,stderr=log,timeout=60,creationflags=subprocess.CREATE_NO_WINDOW,
                       env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",
                                DS_GPU_TRACE="1",DS_PLANE_TRACE="1"))
    check_crossing_frames(out,fields)


def check_crossing_frames(out,fields):
    maps={int(f):int(loc)>>16 for f,loc,*_ in
          (line.split(",") for line in (out/"planes.csv").read_text().splitlines())}
    logs={}
    for n in fields:
        require(maps.get(n)==(0x10c if 69492<=n<69570 else 0x10e),f"Unexpected bridge map at {n}")
        image=rows(out/f"gpu-{n}.png",856,480)
        wall=sum(row[x:x+3]==bytes((40,40,0)) for row in image[:150] for x in range(660*3,856*3,3))
        require(wall<100,f"Visible map edge on bridge at {n} ({wall} dark pixels)")
        birds=sum(r[x]>144 and r[x]>2*r[x+1] and r[x+2]<48
                  for r in image[:145] for x in range(480*3,780*3,3))
        require(birds>40,f"Missing red bird at {n}")
        # The platform ends can be outside the viewport at normal zoom.
        # Follow the projected top faces through both coordinate changes.
        if n in (69491,69492,69569,69570):
            tops=[min(int(p.split(",")[0]) for p in parts[5:9])
                  for parts in (line.split() for line in (out/f"list-{n}.txt").read_text().splitlines())
                  if parts[2]=="3b700" and parts[4]=="24x48"]
            require(len(tops)==2 and min(tops)<0 and max(tops)>350,f"Missing log at {n}")
            logs[n]=sorted(tops)
    for n in (69492,69570):
        require(max(abs(a-b) for a,b in zip(logs[n-1],logs[n]))<=12,f"Log jumps at {n}")
    print("PASS. Both crossings keep the bank, red bird and moving logs in view.")


def check_dialogue(root, exe, states):
    # Use the ship snapshots produced by verify_actions. Test the paused
    # switch in both directions and compare against a separate process.
    cases=[
        ("crew", "3010:PAD_A,3023:", (3018,3032,3082,3180), 3018, 4),
        ("offer", "1712:,1820:RIGHT,1834:,1910:PAD_A,1920:", (1726,1810,1840,1920,1990), 1920, 0)
    ]
    # Optional private field 1938 state at Kaiser's report. This prompt
    # uses a shorter cursor. Exercise both blink phases on both labels.
    if (states/"kaiser/state-1.dss").is_file():
        cases.append(("kaiser","1942:PAD_A,1950:,2115:RIGHT,2125:",
                      (2050,2088,2114,2132,2168,2192),None,2))
    for name, keys, fields, blank, scale in cases:
        paths=[]
        for hd in (0,1):
            out=root/f"dialogue-{name}-{hd}"
            out.mkdir()
            paths.append(out)
            shutil.copyfile(states/name/"state-1.dss", out/"state-1.dss")
            (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\nvsync=0\nmotion_rate=0\n"
                f"aspect={5 if scale else 1}\ninternal_resolution={scale}\nhd_dialogue={hd}\n")
            args=[exe,"--out",out,"--restore-slot","1","--input",keys,"--shot",",".join(map(str,fields)),
                  "--vblanks",str(max(fields)+6),"--checkpoint-at",str(max(fields)+3)]
            with (out/"test.log").open("wb") as log:
                subprocess.run(args,check=True,stdout=log,stderr=log,timeout=75,creationflags=subprocess.CREATE_NO_WINDOW,
                    env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",DS_TEST_DIALOGUE="1"))
        original,modern=paths
        for f in ["state-1.dss",*(f"shot-{n}.png" for n in fields)]:
            require((original/f).read_bytes()==(modern/f).read_bytes(),f"Font changed {name} {f}")
        width=1712 if scale else 1408
        for n in fields:
            for a,b in ((original,modern),(modern,original)):
                expected=(a/f"text-{n}.png").read_bytes()
                require((a/f"return-{n}.png").read_bytes()==expected==(b/f"toggle-{n}.png").read_bytes(),
                        f"Font preview or restoration mismatch at {n}")
            before,after=(rows(p/f"text-{n}.png",width,960) for p in paths)
            require((before==after)==(n==blank),f"Incorrect dialogue visibility at {n}")
            require(before[:592]==after[:592] and before[880:]==after[880:],f"Font changed the scene at {n}")
            if n in (1810,1840) or name=="kaiser":
                margin=38 if scale else 0
                top=768 if name=="kaiser" else 800
                for x in (97,209):
                    left=(x+margin)*4*3
                    require(all(a[left:left+13*4*3]==b[left:left+13*4*3]
                                for a,b in zip(before[top:top+32],after[top:top+32])),
                            f"Choice cursor changed at {n}")
                    label=left+16*4*3
                    require(any(a[label:label+16*4*3]!=b[label:label+16*4*3]
                                for a,b in zip(before[top:top+32],after[top:top+32])),
                            f"Choice label reverted to native at {n}")
    print("PASS. Dialogue reveal, choice cursor, panel close, live preview and unchanged saves on GPU and software.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dialogue-states",type=Path,help="Check dialogue and choices with a verify_actions folder")
    parser.add_argument("--crossing-state",type=Path,help="Check both maps at the plank bridge from a US field 69479 state")
    parser.add_argument("--dma-state",type=Path,help="Test the frozen US checkpoint before Bios at field 76585")
    parser.add_argument("--port-state",type=Path,help="Run just the J.Port check with a private US field 1970 state")
    parser.add_argument("--bridge-state",type=Path,help="Run the bird bridge check with a private US field 1932 state")
    parser.add_argument("--gate-state",type=Path,help="Check the gate floor with a private US field 22708 state")
    parser.add_argument("--counter-state",type=Path,help="Check café lights using a private US counter checkpoint")
    parser.add_argument("--basin-state",type=Path,help="Check the basin with a private US field 45525 state")
    parser.add_argument("--bed-state",type=Path,help="Check the wall cabinet with a private US field 52729 state")
    parser.add_argument("--arch-state",type=Path,help="Jump at the doorway with a private US field 55011 state")
    parser.add_argument("--log-state",type=Path,help="Check moving platforms with a private US field 59697 state")
    parser.add_argument("--street-state",type=Path,help="Check the café street fight with a private US field 35367 state")
    parser.add_argument("--backgrounds",action="store_true",help="Check the glass walkway and tower in the US title demo")
    parser.add_argument("--deck-state",type=Path,help="Check the sea using a US ship battle route field 2600 state")
    args = parser.parse_args()
    os.chdir(HOME)
    root = Path(tempfile.mkdtemp(prefix="gpu-test-", dir="build"))
    print(root, flush=True)
    compile_pc.PC = root/"player"
    compile_pc.build(gpu_test=True)
    exe = compile_pc.PC/"DarkSavior.exe"
    shutil.copy2("PC/disc.txt", compile_pc.PC)
    if args.dialogue_states:
        check_hd2d(root,exe,args.dialogue_states/"crew"/"state-1.dss","crew")
        check_dialogue(root,exe,args.dialogue_states)
    if args.crossing_state:
        check_crossing(root,exe,args.crossing_state)
    if args.dma_state:
        check_dma(root,exe,args.dma_state)
    if args.bridge_state:
        check_bridge(root,exe,args.bridge_state)
    if args.gate_state:
        check_gate(root,exe,args.gate_state)
        check_cafe(root,exe,args.gate_state)
    if args.counter_state:
        check_hd2d(root,exe,args.counter_state,"counter")
    if args.basin_state:
        check_basin(root,exe,args.basin_state)
    if args.bed_state:
        check_cabinet(root,exe,args.bed_state)
    if args.arch_state:
        check_arch(root,exe,args.arch_state)
    if args.log_state:
        check_logs(root,exe,args.log_state)
    if args.street_state:
        check_hd2d(root,exe,args.street_state,"street")
        check_street(root,exe,args.street_state)
    if args.port_state:
        check_hd2d(root,exe,args.port_state,"port")
        check_port(root,exe,args.port_state)
    if args.backgrounds:
        check_planes(root,exe)
    if args.deck_state:
        check_planes(root,exe,args.deck_state)
    if any(vars(args).values()):
        return
    seed = 7400

    def play(name, scale, limit, shots=(), resume=False, paced=False, motion=0, compare=False,
             alpha=False, demo=False, hd=False, original=False):
        out = root/name
        out.mkdir()
        # Only the private GPU host can disable automatic corrections.
        baseline="map_crossings=0\nsmooth_backgrounds=0\n" if original else ""
        (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\n"
            f"aspect={5 if scale else 2}\ninternal_resolution={scale}\nvsync=0\n"
            f"camera_distance={2 if scale and (paced or compare or (alpha and motion)) else 0}\n"
            f"motion_rate={motion}\ntrue_transparency={int(alpha or (paced and scale > 0))}\n"+baseline)
        args = [exe, "--out", out, "--vblanks", str(limit), "--scale", "6"]
        if shots:
            args.extend(["--shot", ",".join(map(str, shots))])
        if resume:
            shutil.copyfile(root/"wide"/"state-1.dss", out/"state-1.dss")
            args.extend(["--restore-slot", "1", "--input", remaining_inputs(SHIP, seed)])
        elif not demo:
            args.extend(["--input", SHIP, "--checkpoint-at", str(seed)])
        env = dict(os.environ, DS_TEST_WINDOW="1", SDL_AUDIO_DRIVER="dummy")
        if hd:
            env.update(DS_TEST_FILTER_ACTORS="1",DS_TEST_FILTER_WORLD="1")
        if original:
            env.update(DS_TEST_ORIGINAL_DEPTH="1",DS_TEST_LOCAL_WATER="1")
        if name=="detail":
            env["DS_TEST_DISTANCE"]="1"
        if paced:
            env["DS_PACED"] = "1"
        if alpha:
            env["DS_TEST_TRANSPARENCY"]="1"
        if resume and (compare or alpha):
            args.extend(["--checkpoint-at",str(limit-2)])
        if compare:
            env["DS_MOTION_TRACE"]="1"
        log = out/"test.log"
        with log.open("wb") as f:
            p = subprocess.run(args, stdout=f, stderr=f, env=env, timeout=180,
                               creationflags=subprocess.CREATE_NO_WINDOW)
        body = log.read_text(errors="replace")
        require(not p.returncode and "D3D11 maximum frame latency: 1" in body, f"Check {log}")
        if scale:
            require("GPU: D3D11 compute " in body, f"Missing D3D11 compute output. See {log}")
        return out

    frames = sorted(SHIP_FRAMES)
    wide = play("wide", 1, frames[-1]+4, [120, 2040, 5020, *frames], original=True)
    require(not (wide/"gpu-120.png").exists(), "High-resolution logo must use original output")
    for n in frames:
        original = rows(wide/f"shot-{n}.png", 352, 240)
        extended = rows(wide/f"gpu-{n}.png", 428, 240)
        require(original == [r[114:-114] for r in extended], f"Changed native pixels at {n}")
    print("PASS. Native centre matches throughout the ship route.", flush=True)
    high = play("detail", 4, frames[-1]+4, frames[1:], resume=True)
    for n in frames[1:]:
        original = (wide/f"shot-{n}.png").read_bytes()
        require(original == (high/f"shot-{n}.png").read_bytes(), f"Simulation changed at {n}")
        detail = rows(high/f"gpu-{n}.png", 1712, 960)
        far = rows(high/f"far-{n}.png", 1712, 960)
        require(rows(high/f"back-{n}.png", 1712, 960)==detail, f"Original distance changed at {n}")
        require(far!=detail, f"Live distance preview missing at {n}")
        require(any(detail[y] != detail[y+1] for y in range(0,960,4)), f"No subpixel detail at {n}")
    print("PASS. 4x widescreen, live distance preview and reset after a state load, native frames unchanged.", flush=True)

    # Measure an active walk. A changing counter or a repeated background
    # cannot stand in for motion of actual scene vertices. Save after a jump.
    walk = range(7783,7790)
    old,fast = [play(f"walk-{rate}",4,8222,walk,resume=True,motion=rate,compare=True) for rate in (0,1)]
    for f in ["state-1.dss",*(f"shot-{n}.png" for n in walk)]:
        require((old/f).read_bytes()==(fast/f).read_bytes(),f"Motion changed simulation at {f}")
    def hashes(path):
        return [hashlib.sha256((path/f"gpu-{n}.png").read_bytes()).digest() for n in walk]
    a,b=hashes(old),hashes(fast)
    require(len(set(a))==4 and len(set(b))==7 and a[::2]==b[::2],"Unexpected moving scene cadence")
    poses={n:{} for n in walk}
    for line in (fast/"poses.csv").read_text().splitlines():
        n,serial,half,key,src,ctrl,*p=map(int,line.split(","))
        if n in poses and key and (ctrl&15)==2:
            poses[n][key]=p
    for n in walk[1::2]:
        common=poses[n-1].keys() & poses[n].keys() & poses[n+1].keys()
        moving=[k for k in common if poses[n-1][k]!=poses[n+1][k]]
        require(len(moving)>10,f"Too few moving surfaces at {n}")
        for k in moving:
            require(all(x+z==2*y for x,y,z in zip(poses[n-1][k],poses[n][k],poses[n+1][k])),
                    f"Incorrect placement of face {k:x} at {n}")
    print("PASS. Seven moving refreshes, seven GPU pictures, exact surface midpoints, identical post-jump snapshot.",flush=True)

    glass = play("glass", 1, 3305, [3300], alpha=True, demo=True, original=True)
    check_transparency(glass, 3300, 1)
    for hd in (False,True):
        lights = play("lights-hd" if hd else "lights", 4, 8222, [8065,8066],
                      resume=True, motion=1, alpha=True, hd=hd)
        for field in (8065,8066):
            check_transparency(lights, field, 4)
        require((lights/"state-1.dss").read_bytes() == (fast/"state-1.dss").read_bytes(),
                f"Transparency changed post-jump state (HD {hd})")
    print("PASS. Glass at 1x and deck lights at 4x blend exactly with HD off and on. Original mesh and state preserved.", flush=True)

    # Readbacks and frame files are deliberately excluded from timing runs.
    for scale,rate in ((0,0),(4,0),(4,1)):
        out = play(f"paced-{scale}-{rate}", scale, seed+660, resume=True, paced=True,motion=rate)
        data = [[int(s) for s in line.split(",")] for line in (out/"cost.csv").read_text().splitlines()][15:-4]
        require(len(data) >= 290 and all(r[2]==1 and r[7]>=0 for r in data), f"Check input or D3D11 samples at {out}")
        require(all(bool(r[1]) == bool(scale) for r in data), f"Unexpected rendering path at {out}")
        intervals = sorted(r[5]*1e-6 for r in data)
        if scale:
            changes=sum(a[8]!=b[8] for a,b in zip(data,data[1:]))
            halves=sum(r[9] for r in data)
            require(bool(halves)==bool(rate),"Missing or unexpected extra poses")
            print(f"GPU 4x with +15% view. {changes} new scenes and {halves} intermediate poses in {len(data)-1} NTSC refreshes.",flush=True)
        print(f"{'GPU 4x' if scale else 'Native'} over {len(data)} fields. Input latch to present return "
              f"{statistics.mean(intervals):.2f} ms mean, {intervals[int(.95*len(data))]:.2f} ms p95. "
              f"Prior draws still pending at {sum(r[7] for r in data)} latches.", flush=True)


if __name__ == "__main__":
    main()
