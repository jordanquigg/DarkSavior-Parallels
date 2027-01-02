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


# Widths before subpixel trimming at presentation.
WIDE = 472
MARGIN = (WIDE - 352) // 2
WIDTHS = {5: WIDE, 6: 616, 7: 940}


def write_video(out, settings):
    """Keep reference captures independent of the player's first-run presentation."""
    values = dict(fullscreen="0", camera_distance="0", hd_dialogue="0", hd2d="0")
    values.update(line.split("=", 1) for line in settings.splitlines() if "=" in line)
    (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\n" +
                                    "".join(f"{k}={v}\n" for k, v in values.items()))


def rows(path, width, height):
    data = path.read_bytes()
    require(struct.unpack_from(">II", data, 16) == (width, height), f"Unexpected resolution at {path}")
    pixels = zlib.decompress(data[data.index(b"IDAT")+4:])
    stride = 3*width + 1
    require(len(pixels) == stride*height and not any(pixels[::stride]), str(path))
    return [pixels[i+1:i+stride] for i in range(0, len(pixels), stride)]


def fixture_rows(path, scale):
    """Keep measured scene regions anchored to the same 428-column test window."""
    frame = rows(path, WIDE * scale, 240 * scale)
    offset = (WIDE - 428) // 2 * scale * 3
    return [line[offset:offset+428*scale*3] for line in frame]


def check_transparency(path, field, scale):
    def read(prefix):
        return rows(path/f"{prefix}-{field}.png", WIDE*scale, 240*scale)

    on, off, solid, under, restored = map(read, ("gpu", "mesh", "solid", "under", "restored"))
    require(on == restored, f"Toggling transparency changed the held scene at {field}")
    if scale == 1:
        native = rows(path/f"shot-{field}.png", 352, 240)
        require(native == [line[3*MARGIN:-3*MARGIN] for line in off], f"Mesh differs from native at {field}")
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
        return fixture_rows(root/folder/f"{prefix}-{field}.png",4)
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
        return fixture_rows(root/folder/f"{prefix}-{field}.png",4)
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
    write_video(out, "aspect=5\nvsync=0\n"
        f"internal_resolution={scale}\nfilter={filter_id}\nmotion_rate=1\ntrue_transparency=1\nhd_dialogue=1\n")
    env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",DS_TEST_HD2D="1",DS_TEST_SLIDERS="1")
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
    # The rim-only pass identifies actual sprite edges, including holes
    # between limbs where the scenery behind a character should soften.
    size=scale*(2 if filter_id==2 else 1)
    a,b,rim=(fixture_rows(picture(name),size) for name in ("gpu","hd2d_focus","hd2d_rim"))
    actors,far={
        "port": ([(770,304,956,645)],(200,90,600,200)),
        "counter": ([(365,150,482,323),(531,123,630,242)],(310,20,535,84)),
        "street": ([(596,332,710,735),(967,191,1130,566)],(36,8,232,195)),
        "crew": ([(248,122,596,323)],(190,40,530,170)),
    }[scene]
    for x,y,r,bottom in actors:
        edge=[(j,k) for j in range(y,bottom) for k in range(x*3,r*3,3)
              if a[j][k:k+3]!=rim[j][k:k+3]]
        require(len(edge)>100 and all(a[j][k:k+3]==b[j][k:k+3] for j,k in edge),
                f"Depth of field changed a character at {scene}")
    x,y,r,bottom=far
    require(sum(src[x*3:r*3]!=dst[x*3:r*3] for src,dst in zip(a[y:bottom],b[y:bottom]))>.8*(bottom-y),
            f"Distant scenery stayed in focus at {scene}")
    if scene in ("street","counter"):
        require(digest("hd2d_lights") not in {original,digest("hd2d_bloom")},
                f"Missing local light sources in {scene}")
    if scene=="port":
        channels=["shading","rim","contact","occlusion","bloom","haze","tone","focus","vignette"]
        require(len({original,*(digest("hd2d_"+k) for k in channels)})==1+len(channels),
                "Missing or duplicate HD-2D control")
        for x,y,r,bottom in ((840,380,880,560),(815,540,912,595),(610,662,950,729)):
            require(all(src[x*3:r*3]==dst[x*3:r*3] for src,dst in zip(a[y:bottom],b[y:bottom])),
                    "Distance blur touched Garian or the near walkway")
        require(digest("hd2d_lights")==original,"Unexpected spill in an unlit area")
        # Replacing the hard oval brightens its old edge while the
        # feathered footprint darkens the floor beyond that edge.
        shadow=fixture_rows(picture("hd2d_contact"),4)
        delta=[v-u for src,dst in zip(a[570:650],shadow[570:650])
               for u,v in zip(src[750*3:960*3],dst[750*3:960*3])]
        require(max(delta)>8 and min(delta)<-4,"Character shadow lost its feathered edge")
    elif scene=="counter":
        b=fixture_rows(picture("hd2d_lights"),2)
        def spill(x,y,r,bottom,channel):
            return sum(dst[k]-src[k] for src,dst in zip(a[y:bottom],b[y:bottom])
                       for k in range(x*3+channel,r*3,3))/((r-x)*(bottom-y))
        # The wall lamp is pink and the neon sign is blue. Check spill
        # on the bartender and an unlit part of the floor as well.
        require(spill(5,32,45,69,0)>12 and spill(590,36,740,98,2)>12 and
                spill(563,171,597,200,2)>2 and spill(315,405,415,465,0)==0,
                "Café lighting lost its colour, falloff or character receiver")
    else:
        full=fixture_rows(picture("full"),size)
        regions=([(260,104,336,180),(356,72,778,110),(950,74,1386,112),(1378,104,1448,184)]
                 if scene=="street" else [(128,52,164,88),(208,316,641,431)])
        for x,y,r,bottom in regions:
            require(all(src[x*3:r*3]==dst[x*3:r*3] for frame in (b,full)
                        for src,dst in zip(a[y:bottom],frame[y:bottom])),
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
        write_video(out, "aspect=5\n"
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
        return [[r[96*3:408*3] for r in fixture_rows(out/f"gpu-{n}.png",4)[420:544]] for n in fields]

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
    pictures={p:[fixture_rows(folder/f"{p}-{n}.png",4) for n in fields] for p in ("switch","gpu")}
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
        write_video(out,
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
    for folder, width, edge in ((wide,WIDE,45),(sample("sides",5,0),WIDE,23),
                                (sample("distance",2,2),352,9)):
        for n in fields[1:]:
            image=fixture_rows(folder/f"gpu-{n}.png",1) if width==WIDE else rows(folder/f"gpu-{n}.png",width,240)
            # Light grey brick on the side wall, distinct from brown rock.
            brick=sum(row[i+2]>=32 and abs(row[i]-row[i+1])<=8
                      for row in image[4:24] for i in range(0,3*edge,3))
            require(brick>30, f"Missing side wall in {folder} at {n}")
        require((folder/"state-1.dss").read_bytes()==(wide/"state-1.dss").read_bytes(),
                "Camera selection changed the game state")
    hd=sample("hd-bridge",5,2,True)
    check_texture_motion(hd)
    for n in fields[1:]:
        image=fixture_rows(hd/f"gpu-{n}.png",4)
        brick=sum(row[i+2]>=32 and abs(row[i]-row[i+1])<=8
                  for row in image[16:96] for i in range(0,3*180,3))
        require(brick>480,f"HD side wall missing at {n}")
    require((hd/"state-1.dss").read_bytes()==(wide/"state-1.dss").read_bytes(),"HD bridge changed gameplay")
    print("PASS. Bird bridge building stays visible through the original culling boundary at 1x and HD 4x.")


def check_lava(root, exe, state):
    """Compare a still view and successive camera positions at the mine entrance."""
    fields = (403740,403764,403765,403766)
    def play(smooth):
        out = root/f"mine-{smooth}"
        out.mkdir()
        shutil.copyfile(state,out/"state-1.dss")
        write_video(out, "aspect=5\n"
            f"vsync=0\ninternal_resolution=4\nmotion_rate=1\nsmooth_backgrounds={smooth}\n")
        with (out/"test.log").open("wb") as log:
            subprocess.run([exe,"--out",out,"--restore-slot","1","--input","403750:LEFT",
                            "--shot",",".join(map(str,fields)),"--checkpoint-at","403768","--vblanks","403772"],
                           env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",
                                    DS_PLANE_TRACE="1",DS_TEST_BACKGROUNDS="1"),
                           check=True,stdout=log,stderr=log,timeout=60,creationflags=subprocess.CREATE_NO_WINDOW)
        trace = {int(f):int(side) for f,_,side,_,_ in
                 (row.split(",") for row in (out/"planes.csv").read_text().splitlines())}
        require(all(trace.get(n)==40*smooth for n in range(403738,403769)),"Lost a mine animation page")
        return out

    off,on = play(0),play(1)
    for file in ["state-1.dss",*(f"shot-{n}.png" for n in fields)]:
        require((off/file).read_bytes()==(on/file).read_bytes(),f"Mine rendering changed {file}")
    moving = set()
    for n in fields:
        for a,b in ((on,off),(off,on)):
            original = (a/f"gpu-{n}.png").read_bytes()
            require(original==(a/f"return-{n}.png").read_bytes()==(b/f"toggle-{n}.png").read_bytes(),
                    f"Paused background preview differs at {n}")
        before,after = (fixture_rows(out/f"gpu-{n}.png",4) for out in (off,on))
        # A patch of exposed lava on the left, away from the bridge and Jack.
        def patch(frame):
            return [row[48:432] for row in frame[240:352]]
        old,new = patch(before),patch(after)
        require(all(old[y]==old[y+1] for y in range(0,len(old),4)) and
                any(new[y]!=new[y+1] for y in range(0,len(new),4)),f"Lava sampling at {n}")
        if n==fields[0]:
            require(all(a[2160:3120]==b[2160:3120] for a,b in zip(before[456:620],after[456:620])),
                    "Mine walkway or player changed")
            require(not any(before[936][4980:5040]) and min(after[936][4980:5040:3])>170,
                    "Missing lava at the edge of the widescreen view")
        else:
            moving.add(b"".join(new))
    require(len(moving)==3,"Lava stalled on a moving refresh")
    print("PASS. Mine lava at 4x, widescreen edge, motion, paused toggle and identical state.",flush=True)


def check_dragon_faces(old, new, n, first):
    owners=range(first,first+7*256,256)
    def commands(folder):
        out=[]
        for d,q in zip((folder/f"depth-{n}.csv").read_text().splitlines(),
                       (folder/f"list-{n}.txt").read_text().splitlines(),strict=True):
            actor,face,overlap,ctrl,*depths=map(int,d.split(","))
            # The depth control also turns off wall/actor overlap flags in
            # the chamber. Keep comparing their geometry and relative order.
            if actor not in owners:
                overlap=0
                ctrl&=~0x06000000
                q=f"{ctrl:x} "+q.split(" ",1)[1]
            out.append(((actor,face,overlap,ctrl,*depths),q))
        return out
    before,after=commands(old),commands(new)
    original=set(before)
    require([cmd for cmd in after if cmd in original]==before,f"Reordered original draw at {n}")
    added=[cmd for cmd in after if cmd not in original]
    require(len(added)>=90 and len({a[:2] for a,_ in added})==len(added)
            and all(a[0] in owners and not a[3]&0x10000 for a,_ in added),
            f"Missing, duplicated or misplaced interior faces at {n}")
    return [q for _,q in added]


def check_drizzit(root, exe, state):
    """Check both held buffers, then the live model after dismissing the Warden's line."""
    fields=(437739,437741,437744,437763,437775)
    def play(original):
        out=root/f"drizzit-{original}"
        out.mkdir()
        shutil.copyfile(state,out/"state-1.dss")
        write_video(out, "aspect=5\nvsync=0\n"
            "internal_resolution=4\ncamera_distance=2\nmotion_rate=1\nfilter=2\nhd2d=2\nhd_dialogue=1\n")
        env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",DS_TEST_DIALOGUE="1",DS_GPU_TRACE="1")
        if original:
            env["DS_TEST_ORIGINAL_DEPTH"]="1"
        with (out/"test.log").open("wb") as log:
            subprocess.run([exe,"--out",out,"--restore-slot","1","--input","437747:PAD_A,437753:",
                            "--shot",",".join(map(str,fields)),"--checkpoint-at","437817","--vblanks","437819"],
                           env=env,check=True,stdout=log,stderr=log,timeout=60,creationflags=subprocess.CREATE_NO_WINDOW)
        sides={int(row[0]):int(row[3]) for row in
               (line.split(",") for line in (out/"geometry.csv").read_text().splitlines())}
        require(all(sides.get(n)==sides[437763]>0 for n in range(437739,437776)),
                "Widescreen geometry dropped during dialogue or on the first live draw")
        return out
    old,new=play(True),play(False)
    for file in ["state-1.dss",*(f"shot-{n}.png" for n in fields)]:
        require((old/file).read_bytes()==(new/file).read_bytes(),f"Drizzit rendering changed {file}")
    for n in fields:
        before,after=(fixture_rows(out/f"text-{n}.png",4) for out in (old,new))
        def ground(frame):
            return sum(r>110 and g>155 and b>50 for row in frame[324:376]
                       for r,g,b in zip(row[2784:3030:3],row[2785:3030:3],row[2786:3030:3]))
        require(ground(before)>500 and ground(after)==0,f"Opening behind the horns at {n}")
        # The collar must cover the far eye as well as the original hole.
        scales=sum(r<13 and g>=75 and b>30 for line in after[335:355]
                   for r,g,b in zip(line[2865:2949:3],line[2866:2949:3],line[2867:2949:3]))
        require(scales>510,f"Far eye showing through the collar at {n}")
        # The back of the elbow is also open in this shot. Check the entire
        # frame against the actual added surfaces, including the old collar.
        patches=[]
        for q in check_dragon_faces(old,new,n,0x060e0500):
            x,y=zip(*(map(int,p.split(",")) for p in q.split()[5:]))
            patches.append((4*(min(x)+38)-8,4*(max(x)+38)+8,4*min(y)-8,4*max(y)+8))
        elbow=0
        for y,(a,b) in enumerate(zip(before,after)):
            if a==b:
                continue
            for k,(u,v) in enumerate(zip(a,b)):
                if abs(u-v)<=1:
                    continue
                x=k//3
                require(any(l<=x<=r and t<=y<=bottom for l,r,t,bottom in patches),
                        f"Non-dragon change at {n}, {x},{y}")
                elbow+=245<=x<280 and 308<=y<405
        require(elbow>150,f"Open elbow at {n}")
    print("PASS. Big Drizzit, both held buffers, live cutscene, widescreen edges and unchanged state.",flush=True)


def dragon_comparison(root, exe, state, name, fields):
    checkpoint=max(fields)+3
    def play(original):
        out=root/f"{name}-{original}"
        out.mkdir()
        shutil.copyfile(state,out/"state-1.dss")
        write_video(out,"aspect=5\nvsync=0\ninternal_resolution=4\ncamera_distance=2\nmotion_rate=1\nfilter=0\nhd2d=2\n")
        env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",DS_TEST_DIALOGUE="1",DS_GPU_TRACE="1")
        if original:
            env["DS_TEST_ORIGINAL_DEPTH"]="1"
        with (out/"test.log").open("wb") as log:
            subprocess.run([exe,"--out",out,"--restore-slot","1","--shot",",".join(map(str,fields)),
                            "--checkpoint-at",str(checkpoint),"--vblanks",str(checkpoint+2)],env=env,check=True,
                           stdout=log,stderr=log,timeout=100,creationflags=subprocess.CREATE_NO_WINDOW)
        return out
    old,new=play(True),play(False)
    for file in ["state-1.dss",*(f"shot-{n}.png" for n in fields)]:
        require((old/file).read_bytes()==(new/file).read_bytes(),f"Changed simulation or native frame in {file}")
    return old,new


def check_chamber(root, exe, states):
    """A private posed model and the untouched room with that same model hidden."""
    n=69730
    first=0x060e0d00
    old,new=dragon_comparison(root,exe,states/"posed.dss","chamber",(n,))
    check_dragon_faces(old,new,n,first)
    a,b=(rows(out/f"text-{n}.png",WIDE*4,960) for out in (old,new))
    changed=sum(abs(i-j)>10 for x,y in zip(a,b) if x!=y for i,j in zip(x,y))
    require(changed>500,"Missing chamber dragon coverage")
    old,new=dragon_comparison(root,exe,states/"hidden.dss","hidden",(n,))
    for folder in (old,new):
        owners={int(line.split(",")[0]) for line in (folder/f"depth-{n}.csv").read_text().splitlines()}
        require(owners.isdisjoint(range(first,first+7*256,256)),"Hidden dragon appeared")
    print("PASS. Torture chamber, posed model and hidden control.",flush=True)


def check_final_drizzit(root, exe, state):
    """The same pose from the side, behind and below during the rotating shot."""
    fields=(248763,248971,249147)
    old,new=dragon_comparison(root,exe,state,"final-drizzit",fields)
    for n in fields:
        check_dragon_faces(old,new,n,0x060dfd00)
    # Real GPU pixels inside the old gaps. A widescreen-only command can
    # appear in the geometry trace without filling the centre of the frame.
    for n,patches in [(248971,[(1448,387),(1398,831),(847,574)]),(249147,[(821,274),(901,362)])]:
        a,b=(rows(out/f"text-{n}.png",WIDE*4,960) for out in (old,new))
        for x,y in patches:
            changed=sum(sum(abs(i-j) for i,j in zip(a[r][c:c+3],b[r][c:c+3]))>16
                        for r in range(y,y+12) for c in range(3*x,3*(x+12),3))
            require(changed>110,f"Unfilled joint or muzzle at {n}, {x},{y}")
    print("PASS. Final Drizzit pan, original draw order, native frames and saved state.",flush=True)


def check_movie_planes(root, exe, states):
    """Private US checkpoints during P512 playback and before P531's end title."""
    for name,fields in [("level",(264420,264480)),("ending",(270335,270879,270911,270959))]:
        def play(hidden):
            out=root/f"movie-{name}-{hidden}"
            out.mkdir()
            shutil.copyfile(states/f"{name}.dss",out/"state-1.dss")
            write_video(out,"aspect=5\ninternal_resolution=4\n")
            env=dict(os.environ,SDL_AUDIO_DRIVER="dummy",SATURNKIT_VDP2_HIDE=str(int(hidden)))
            with (out/"test.log").open("wb") as log:
                subprocess.run([exe,"--out",out,"--headless","--restore-slot","1",
                                "--shot",",".join(map(str,fields)),"--vblanks",str(fields[-1]+1)],
                               env=env,check=True,stdout=log,stderr=log,timeout=60,
                               creationflags=subprocess.CREATE_NO_WINDOW)
            return [(out/f"shot-{n}.png").read_bytes() for n in fields]
        picture,bitmap=play(False),play(True)
        require(picture[0]!=picture[1],f"Movie did not advance in {name}")
        require(picture[:2]==bitmap[:2],f"Sprite plane visible through the {name} movie")
        if name=="ending":
            require(all(a!=b for a,b in zip(picture[2:],bitmap[2:])), "Missing end title or fade")
    print("PASS. Movie-only frames match the clean bitmap and the ending title fades in.",flush=True)


def check_lift(root, exe, state):
    """Ride the lift, switch camera distance and walk along the bunk at the bottom."""
    fields=(489337,489468,489538,489666,489806,489963,490011)
    walk=(490035,490043,490051,490077,490111)
    out=root/"shaft"
    out.mkdir()
    shutil.copyfile(state,out/"state-1.dss")
    write_video(out, "aspect=5\nvsync=0\n"
        "internal_resolution=1\ncamera_distance=0\nmotion_rate=1\nfilter=0\nhd2d=0\n")
    with (out/"test.log").open("wb") as log:
        subprocess.run([exe,"--out",out,"--restore-slot","1","--input","488864:UP,488948:,490016:RIGHT+DOWN,490068:",
                        "--shot",",".join(map(str,fields+walk)),"--vblanks","490115"],
                       env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",
                                DS_TEST_ROUTE="1",DS_TEST_DISTANCE="1"),
                       check=True,stdout=log,stderr=log,timeout=90,creationflags=subprocess.CREATE_NO_WINDOW)
    height={int(row[0]):int(row[5]) for row in
            (line.split(",") for line in (out/"route.csv").read_text().splitlines())}
    require(height[488856]==1760 and height[489963]==height[490011]==752,"Lift did not reach the lower stop")
    for n in fields:
        require((out/f"gpu-{n}.png").read_bytes()==(out/f"back-{n}.png").read_bytes(),
                f"Changing camera distance altered the original lift view at {n}")
        for name in ("gpu","far"):
            frame=fixture_rows(out/f"{name}-{n}.png",1)
            # The backdrop is supposed to be black. Sample only Garian, the bunks and the moving floor.
            for x,y,w,h in ((198,91,29,52),(250,58,66,77),(216,153,69,20)):
                lit=sum(max(row[i:i+3])>24 for row in frame[y:y+h] for i in range(3*x,3*(x+w),3))
                require(lit>w*h*.8,f"Lift obscured at {x},{y} on {name} field {n}")
    # The near edge of the upper bunk used to slice through Garian's
    # hair even when his entire collision box was outside the bed.
    for name in ("gpu","far"):
        for n in walk:
            frame=fixture_rows(out/f"{name}-{n}.png",1)
            gold=sum(r>=208 and g>=128 and b<120 for row in frame[74:96]
                     for r,g,b in zip(row[600:690:3],row[601:690:3],row[602:690:3]))
            require(gold>=40,f"Bunk obscures Garian at {n} ({name}, {gold} gold pixels)")
    print("PASS. Lift descent, landing and bunk walk at both camera distances.",flush=True)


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
        write_video(out, "aspect=5\n"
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
            frame = fixture_rows(out/f"gpu-{n}.png",4)
            return [r[left*12:right*12] for r in frame[top*4:bottom*4]]
        slow, quick = [[region(out,n) for n in range(first,first+8)] for out in (original,fast)]
        require(all(trace.get(first+i)==(side,i%2,1) for i in range(8)),f"Missing plane at {first}")
        require(quick[::2]==slow[::2]==slow[1::2],f"Original background cadence changed at {first}")
        require(len({b"".join(r) for r in quick})==8,f"Repeated moving background at {first}")
        require(any(quick[0][y]!=quick[0][y+1] for y in range(0,len(quick[0]),4)),
                f"Background stuck at native resolution at {first}")
    if not deck:
        require(all(trace.get(n,(0,))[0]==256 for n in range(5147,5188)),"Lost mist during camera tilt")
        image = fixture_rows(fast/"gpu-5187.png",4)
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
    for aspect, margin in ((2,0),(5,MARGIN)):
        out = root/f"gate-{aspect}"
        out.mkdir()
        shutil.copyfile(state,out/"state-1.dss")
        write_video(out,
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
    check_gate_doors(root,exe,state)


def check_gate_doors(root,exe,state):
    # Start beside the columns, then walk both ways past the projection
    # limit. A rejected far corner used to remove an entire door panel.
    fields=(22724,22754,22755,22758,22762,22802,22830)
    reference=None
    for aspect in (7,5,6):
        width=2*WIDTHS[aspect]
        out=root/f"doors-{aspect}"
        out.mkdir()
        shutil.copyfile(state,out/"state-1.dss")
        (out/"positions.txt").write_text("22714 260 384 382\n")
        write_video(out,
            f"aspect={aspect}\ninternal_resolution=2\nvsync=0\ncamera_distance=2\nmotion_rate=1\nhd2d=2\n")
        args=[exe,"--out",out,"--restore-slot","1","--vblanks","22834","--checkpoint-at","22832",
              "--input","22730:LEFT,22764:,22774:RIGHT,22822:","--shot",",".join(map(str,fields))]
        with (out/"test.log").open("wb") as log:
            subprocess.run(args,check=True,stdout=log,stderr=log,timeout=60,creationflags=subprocess.CREATE_NO_WINDOW,
                           env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",
                                    DS_TEST_ROUTE="1",DS_MOTION_TRACE="1"))
        panels=check_door_panels(out,width,fields,reference)
        if reference is None:
            reference=panels
            saved=(out/"state-1.dss").read_bytes()
            require(saved!=state.read_bytes(),"Missing gate checkpoint")
        else:
            require((out/"state-1.dss").read_bytes()==saved,"Gate panel recovery changed the game state")
    print("PASS. Gate panels stay visible walking out and back at 16:9, 21:9 and 32:9.")


def check_door_panels(out,width,fields,reference=None):
    panels={0x060e050006073f30,0x060e060006073f4c,0x060e030006073f00,0x060e040006073f1c}
    found={n:{} for n in range(fields[0],fields[-1]+1)}
    with (out/"poses.csv").open() as trace:
        for line in trace:
            parts=line.split(",")
            n,key=int(parts[0]),int(parts[3])
            if n in found and key in panels:
                require(key not in found[n],f"Duplicate gate panel at {n}")
                found[n][key]=min(map(int,parts[6::2]))
    # Only the widest view sees all four panels throughout. Compare the
    # leftmost corner in half pixels with the right edge at +15% distance.
    edge=352+width*1.15/2
    for n,seen in found.items():
        expected=panels if reference is None else {k for k,x in reference[n].items() if x<edge}
        require(expected<=seen.keys(),f"Missing visible gate panel at {n}, width {width}")
    start=width//2+368
    for n in fields:
        image=rows(out/f"gpu-{n}.png",width,480)
        gap=sum(max(row[x:x+3])<8 for row in image[25:330] for x in range(start*3,(start+59)*3,3))
        require(gap<50,f"Black gap beside gate at {n} ({gap} pixels)")
    return found


def overlap_frames(root,exe,state,name,fields,keys,*,distance=2,rate=1):
    out = root/name
    out.mkdir()
    shutil.copyfile(state,out/"state-1.dss")
    write_video(out, "aspect=5\n"
        f"internal_resolution=2\nvsync=0\ncamera_distance={distance}\nmotion_rate={rate}\n")
    args = [exe,"--out",out,"--restore-slot","1","--vblanks",str(max(fields)+4),
            "--shot",",".join(map(str,fields)),"--input",keys]
    with (out/"test.log").open("wb") as log:
        subprocess.run(args,check=True,stdout=log,stderr=log,timeout=90,
                       env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy"),
                       creationflags=subprocess.CREATE_NO_WINDOW)
    return [fixture_rows(out/f"gpu-{n}.png",2) for n in fields]


def check_copper(root,exe,state):
    """Let the ladder drop, then climb out of the drained pool across the map change."""
    fields=(528157,528167,528168,528177,528202,528344,528345,528379,528554,528555)
    frames=overlap_frames(root,exe,state,"copper",fields,"528257:UP+LEFT")
    # The rungs are grey. The pillar is blue-green and the climber's
    # clothes use a separate palette. Check both halves of a motion tick.
    def rung(row,x):
        r,g,b=row[3*x:3*x+3]
        return r==g==b and r>=48
    for n,frame in zip(fields,frames):
        if n<528257:
            # Every column through the middle crosses several rungs and
            # also has transparent gaps where the pillar must stay visible.
            counts=[sum(rung(row,x) for row in frame[22:68]) for x in range(230,272)]
            require(min(counts)>=10 and max(counts)<40,f"Broken rungs over the pillar at {n}")
        else:
            # Sample the solid torso, clear of the gap under the raised arm.
            require(not any(rung(row,x) for row in frame[234:262] for x in range(418,422)),
                    f"Ladder across Garian's back at {n}")
    print("PASS. Copper Castle ladder descent and climb through both maps.",flush=True)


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


def check_arrival(root,exe,state):
    # Jump at the recessed opening on the ship. At the top of the jump
    # the hull's angled lintel used to erase Garian's hair completely.
    fields=(4160,4164,4168)
    for distance,rate in ((0,0),(2,1)):
        frames=overlap_frames(root,exe,state,f"arrival-{distance}",fields,
                              "4132:LEFT+C,4146:LEFT+B+C,4180:LEFT+C",distance=distance,rate=rate)
        for n,image in zip(fields,frames):
            hair=sum(row[x*3]>=200 and row[x*3+1]>=120 and row[x*3+2]<100
                     for row in image[130:199] for x in range(399,454))
            require(hair>55,f"Hull covers Garian at {n}, camera {distance} ({hair} hair pixels)")
    print("PASS. Garian stays visible at the recessed ship opening during a jump.")


def check_port_door(root,exe,state):
    # The model includes the walls and both railings. Jump just outside
    # the threshold, inside the model bounds but in front of the lintel.
    fields=(2220,2224,2228,2232)
    for distance,rate in ((0,0),(2,1)):
        frames=overlap_frames(root,exe,state,f"port-door-{distance}",fields,
                              "2204:B,2244:",distance=distance,rate=rate)
        for n,image in zip(fields,frames):
            hair=sum(row[x*3]>=200 and row[x*3+1]>=120 and row[x*3+2]<100
                     for row in image[137:193] for x in range(398,454))
            require(hair>160,f"Door covers Garian at {n}, camera {distance} ({hair} hair pixels)")
    print("PASS. Garian clears the brickwork above the port doorway.")


def check_port_pipes(root,exe,state):
    # Jump from the ship's grate beside the upright pipes. Their orange
    # caps used to erase the dark outline on the left side of the head.
    fields=(2204,2206,2208,2210)
    for distance,rate in ((0,0),(2,1)):
        frames=overlap_frames(root,exe,state,f"port-pipes-{distance}",fields,
                              "2162:UP+RIGHT+C,2188:RIGHT+B+C,2238:",distance=distance,rate=rate)
        for n,image in zip(fields,frames):
            outline=sum(tuple(row[x*3:x*3+3])==(32,24,24)
                        for row in image[137:193] for x in range(398,430))
            require(outline>110,f"Pipe cap covers Garian at {n}, camera {distance} ({outline} pixels)")
    print("PASS. The pipe cap stays behind Garian during the jump off the grate.")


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
    write_video(out, "vsync=0\n"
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
    write_video(out, "vsync=0\nmotion_rate=0\n"
                                    "aspect=5\ninternal_resolution=2\ntrue_transparency=1\n")
    walk=["--restore-slot","1","--input","69479:UP+RIGHT,69518:,69521:DOWN+LEFT,69582:",
          "--vblanks","69588","--checkpoint-at","69585"]
    args=[exe,"--out",out,*walk,"--shot",",".join(map(str,fields))]
    with (out/"test.log").open("wb") as log:
        subprocess.run(args,check=True,stdout=log,stderr=log,timeout=60,creationflags=subprocess.CREATE_NO_WINDOW,
                       env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",
                                DS_GPU_TRACE="1",DS_PLANE_TRACE="1"))
    check_crossing_frames(out,fields)
    # A map handoff can hold the outgoing VDP1 list for 3 or 4 fields.
    # Check the intervening refreshes too, without screenshot readbacks.
    moving=root/"crossing-motion"
    moving.mkdir()
    shutil.copyfile(state,moving/"state-1.dss")
    (moving/"settings.ini").write_text((out/"settings.ini").read_text().replace("motion_rate=0","motion_rate=1"))
    with (moving/"test.log").open("wb") as log:
        subprocess.run([exe,"--out",moving,*walk],check=True,stdout=log,stderr=log,
                       timeout=60,creationflags=subprocess.CREATE_NO_WINDOW,
                       env=dict(os.environ,DS_TEST_WINDOW="1",DS_PLANE_TRACE="1",SDL_AUDIO_DRIVER="dummy"))
    check_held_motion(moving)
    require(out.joinpath("state-1.dss").stat().st_size>0 and
            (out/"state-1.dss").read_bytes()!=state.read_bytes(),"Missing bridge checkpoint")
    require((out/"state-1.dss").read_bytes()==(moving/"state-1.dss").read_bytes(),
            "Bridge motion altered gameplay")
    print("PASS. Both map changes preserve motion and the full gameplay state.")


def check_held_motion(folder):
    samples={}
    for line in (folder/"cost.csv").read_text().splitlines():
        n,enhanced,*_,serial,half=map(int,line.split(","))
        if enhanced:
            samples[n]=(serial,half)
    water={}
    for line in (folder/"steps.csv").read_text().splitlines():
        n,phase,u,v=line.split(",")
        water[int(n)]=(int(phase),float(u),float(v))
    for start,end in ((69487,69490),(69564,69568)):
        serial=samples[start][0]
        require(samples[end][0]==serial+1,f"Unexpected update timing at {end}")
        for n in range(start+1,end):
            require(samples.get(n)==(serial,1),f"Motion stepped back while holding the same scene at {n}")
            phase=water[n][0]
            require(water[n-1][0]<phase<8,f"Stopped or reversed bridge motion at {n}")
            for axis in (1,2):
                expected=water[start][axis]+phase/8*(water[end][axis]-water[start][axis])
                require(abs(water[n][axis]-expected)<.01,f"Water lagged behind the bridge at {n}")


def check_crossing_frames(out,fields):
    maps={int(f):int(loc)>>16 for f,loc,*_ in
          (line.split(",") for line in (out/"planes.csv").read_text().splitlines())}
    logs={}
    for n in fields:
        require(maps.get(n)==(0x10c if 69492<=n<69570 else 0x10e),f"Unexpected bridge map at {n}")
        image=fixture_rows(out/f"gpu-{n}.png",2)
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
            # The extended view can also collect a distant log above the
            # bank. Track the innermost platform on each side of the bridge.
            left=max((x for x in tops if x<176),default=None)
            right=min((x for x in tops if x>=176),default=None)
            require(left is not None and left<0 and right is not None and right>350,
                    f"Missing log at {n}")
            require(tops.count(left)==tops.count(right)==1,f"Duplicate log at {n}")
            logs[n]=(left,right)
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
            write_video(out, "vsync=0\nmotion_rate=0\n"
                f"aspect={5 if scale else 1}\ninternal_resolution={scale}\nhd_dialogue={hd}\n")
            args=[exe,"--out",out,"--restore-slot","1","--input",keys,"--shot",",".join(map(str,fields)),
                  "--vblanks",str(max(fields)+6),"--checkpoint-at",str(max(fields)+3)]
            with (out/"test.log").open("wb") as log:
                subprocess.run(args,check=True,stdout=log,stderr=log,timeout=75,creationflags=subprocess.CREATE_NO_WINDOW,
                    env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",DS_TEST_DIALOGUE="1"))
        original,modern=paths
        for f in ["state-1.dss",*(f"shot-{n}.png" for n in fields)]:
            require((original/f).read_bytes()==(modern/f).read_bytes(),f"Font changed {name} {f}")
        width=4*WIDE if scale else 1408
        for n in fields:
            for a,b in ((original,modern),(modern,original)):
                expected=(a/f"text-{n}.png").read_bytes()
                require((a/f"return-{n}.png").read_bytes()==expected==(b/f"toggle-{n}.png").read_bytes(),
                        f"Font preview or restoration mismatch at {n}")
            before,after=(rows(p/f"text-{n}.png",width,960) for p in paths)
            require((before==after)==(n==blank),f"Incorrect dialogue visibility at {n}")
            require(before[:592]==after[:592] and before[880:]==after[880:],f"Font changed the scene at {n}")
            if n in (1810,1840) or name=="kaiser":
                margin=MARGIN if scale else 0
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
    parser.add_argument("--gate-state",type=Path,help="Check the gate floor and moving doors with a private US field 22708 state")
    parser.add_argument("--counter-state",type=Path,help="Check café lights using a private US counter checkpoint")
    parser.add_argument("--basin-state",type=Path,help="Check the basin with a private US field 45525 state")
    parser.add_argument("--bed-state",type=Path,help="Check the wall cabinet with a private US field 52729 state")
    parser.add_argument("--arch-state",type=Path,help="Jump at the doorway with a private US field 55011 state")
    parser.add_argument("--arrival-state",type=Path,help="Jump at the ship exit with a private US field 4130 state")
    parser.add_argument("--port-door-state",type=Path,help="Jump at the blue shutters with a private US field 2201 state")
    parser.add_argument("--port-pipes-state",type=Path,help="Jump from the ship grate with a private US field 2160 state")
    parser.add_argument("--log-state",type=Path,help="Check moving platforms with a private US field 59697 state")
    parser.add_argument("--street-state",type=Path,help="Check the café street fight with a private US field 35367 state")
    parser.add_argument("--backgrounds",action="store_true",help="Check the glass walkway and tower in the US title demo")
    parser.add_argument("--mine-state",type=Path,help="Check lava using a US mine entrance state at field 403733")
    parser.add_argument("--drizzit-state",type=Path,help="Check Big Drizzit using the US dialogue state at field 437739")
    parser.add_argument("--chamber-states",type=Path,help="Check the hidden and posed room 446 models from field 69718")
    parser.add_argument("--final-drizzit-state",type=Path,help="Check the rotating US Final Drizzit shot from field 248757")
    parser.add_argument("--movie-states",type=Path,help="Check level.dss at field 264400 and ending.dss at field 270315")
    parser.add_argument("--lift-state",type=Path,help="Ride the bunk-room lift using a US state at field 488856")
    parser.add_argument("--copper-state",type=Path,help="Climb the Copper Castle ladder using a US state at field 528117")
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
    if args.arrival_state:
        check_arrival(root,exe,args.arrival_state)
    if args.port_door_state:
        check_port_door(root,exe,args.port_door_state)
    if args.port_pipes_state:
        check_port_pipes(root,exe,args.port_pipes_state)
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
    if args.mine_state:
        check_lava(root,exe,args.mine_state)
    if args.drizzit_state:
        check_drizzit(root,exe,args.drizzit_state)
    if args.chamber_states:
        check_chamber(root,exe,args.chamber_states)
    if args.final_drizzit_state:
        check_final_drizzit(root,exe,args.final_drizzit_state)
    if args.movie_states:
        check_movie_planes(root,exe,args.movie_states)
    if args.lift_state:
        check_lift(root,exe,args.lift_state)
    if args.copper_state:
        check_copper(root,exe,args.copper_state)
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
        write_video(out,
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
        extended = rows(wide/f"gpu-{n}.png", WIDE, 240)
        require(original == [r[3*MARGIN:-3*MARGIN] for r in extended], f"Changed native pixels at {n}")
    print("PASS. Native centre matches throughout the ship route.", flush=True)
    high = play("detail", 4, frames[-1]+4, frames[1:], resume=True)
    for n in frames[1:]:
        original = (wide/f"shot-{n}.png").read_bytes()
        require(original == (high/f"shot-{n}.png").read_bytes(), f"Simulation changed at {n}")
        detail = rows(high/f"gpu-{n}.png", WIDE*4, 960)
        far = rows(high/f"far-{n}.png", WIDE*4, 960)
        require(rows(high/f"back-{n}.png", WIDE*4, 960)==detail, f"Original distance changed at {n}")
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
