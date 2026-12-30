"""Compare stair camera settings from private Seabandits and J.Port saves."""
import argparse
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import zlib

from verify import HOME, PLAYER, require
from verify_checkpoints import BATTLE, COMBAT_FRAMES, remaining_inputs


def rows(png):
    # The headless player writes 352x240 RGB, one IDAT and no row filters.
    pixels = zlib.decompress(png[png.index(b"IDAT")+4:])
    stride = 352*3+1
    require(len(pixels)==240*stride and not any(pixels[::stride]), "Unexpected frame format")
    return [pixels[i+1:i+stride] for i in range(0,len(pixels),stride)]


def check_step(original, smoothed, moving, label):
    if not moving:
        require(original==smoothed, f"Unexpected change at {label}")
        return
    a,b = rows(original),rows(smoothed)
    require(a!=b,f"Missing stair smoothing at {label}")
    def timer(frame):
        return {(x,y) for y in range(198,220) for x in range(278,331)
                if frame[y][x*3]>195 and frame[y][x*3+1]<30}
    require(timer(a) and timer(a)==timer(b),f"Timer moved at {label}")


def bridge_motion(shots, columns):
    # Follow the grey underside of the overhead walkway against the brown
    # cliff. Perspective makes its movement very different from the wall.
    heights = []
    for n,x in zip(sorted(shots),columns):
        rgb = rows(shots[n])
        y = max((y for y in range(48,180)
                 if rgb[y][3*x:3*x+3]==bytes((72,72,72)) and
                 all(rgb[k][3*x]>=rgb[k][3*x+2]+30 for k in range(y+1,y+5))),default=0)
        require(y,f"Missing bridge edge at {n}")
        heights.append(y)
    return [b-a for a,b in zip(heights,heights[1:])]


def check_island(root, run, port):
    # Slot saved beside the J.Port pier. Use a private copy and reach
    # the same turn before each ascent, even when testing other settings.
    (root/"pier").mkdir()
    shutil.copyfile(port,root/"pier/state-1.dss")
    # Wait until the two walking NPCs clear the turn on the US route.
    path = "2142:RIGHT,2282:UP,2352:LEFT,2448:"
    run("landing",path,[],2347,"pier",1932)
    # Track the corner from the last level update through the first rise.
    # Running reaches the tread one camera update earlier.
    for sprint,first,columns in ((False,2364,(274,287,303,320,336)),(True,2362,(258,273,291,310))):
        script = path.replace("LEFT","LEFT+C") if sprint else path
        prefix = "run" if sprint else "walk"
        fields = range(first,first+2*len(columns),2)
        states, motion = [], {}
        for level in ("off","normal","full"):
            name = f"port-{prefix}-{level}"
            frames = run(name,script,fields,2440,"landing",2347,level)
            motion[level] = bridge_motion(frames,columns)
            states.append((root/name/"state-1.dss").read_bytes())
        require(states[0]==states[1]==states[2],f"Changed island state after {prefix}")
        require(max(motion["full"]) < max(motion["normal"]) < max(motion["off"]),
                f"Unexpected stair strength {motion}")
        require(max(motion["full"])-min(motion["full"])<=4,f"Uneven camera {motion}")
        print(f"PASS. Island {prefix}, bridge movement in pixels {motion}",flush=True)


def verify(player, ship, port=None):
    root = Path(tempfile.mkdtemp(prefix="stairs-",dir="build"))
    print(root,flush=True)
    start = 1830
    def run(name, script, shots, save=0, source="seed", field=start, level="full"):
        d = root/name
        d.mkdir()
        args = [player,"--headless","--out",d,"--vblanks",str(max([save,*shots])+3)]
        if source:
            shutil.copyfile(root/source/"state-1.dss",d/"state-1.dss")
            args.extend(["--restore-slot","1"])
            script = remaining_inputs(script,field)
        else:
            shutil.copyfile(ship,d/"backup.bin")
            args.extend(["--initial-clock","1801000000"])
        args.extend(["--input",script])
        if shots:
            args.extend(["--shot",",".join(map(str,shots))])
        if save:
            args.extend(["--checkpoint-at",str(save)])
        if level=="off":
            args.append("--no-stair-camera")
        elif level=="normal":
            args.append("--normal-stair-camera")
        with (d/"run.log").open("wb") as log:
            subprocess.run(args,check=True,stdout=log,stderr=log,timeout=120)
        if source:
            require(f"Snapshot resumed at field {field}" in (d/"run.log").read_text(errors="replace"),
                    f"Snapshot did not resume in {d}")
        return {n:(d/f"shot-{n}.png").read_bytes() for n in shots}

    def pair(name,script,shots,save=0):
        off = run(name+"-off",script,shots,save,level="off")
        on = run(name+"-on",script,shots,save)
        if save:
            def state(mode):
                return (root/(name+"-"+mode)/"state-1.dss").read_bytes()
            require(state("off")==state("on"),f"Machine state changed after {name}")
        return off,on

    if port:
        check_island(root,run,port)
    run("seed",BATTLE,[],start,source=None)
    fields = [*range(1848,1904,2),*range(2064,2096,2),2096,2098,2160]
    off,on = pair("walk",BATTLE,fields,2162)
    rises = (1856,1864,1872,1880,1888,2070,2080,2088,2096)
    for n in fields:
        check_step(off[n],on[n],any(0<=n-first<6 for first in rises),f"walk {n}")
        if 1872<=n<=1892:
            # The unobstructed top of Garian's hair should follow the
            # native animation, without the old 12-pixel upward bounce.
            def hair(png):
                return min(y for y,row in enumerate(rows(png)) if 55<y<100
                           for x in range(153,198) if row[3*x]>=225 and
                           row[3*x+1]>=155 and row[3*x+2]<=120)
            require(hair(off[n])==hair(on[n]),f"Player bounced at {n}")
    print("PASS. Both flights, stationary HUD, identical state on deck.",flush=True)

    approach = "1830:UP,1834:RIGHT,1844:UP"
    for name,tail,first,last in (
        ("jump","+B,1853:UP",1848,1875),
        ("step-jump",",1853:UP+B,1860:UP",1860,1885),
        ("look",",1853:R+DOWN,1894:",1860,1900),
        ("stop",",1853:",1862,1890),
        ("descend",",1871:DOWN,1909:",1878,1910),
    ):
        a,b = pair(name,approach+tail,[1856,*range(first,last+1)])
        require(all(a[n]==b[n] for n in range(first,last+1)),f"Camera changed during {name}")
        if name!="jump":
            check_step(a[1856],b[1856],True,name)
    a,b = pair("run",approach+",1848:UP+C,1904:",range(1854,1884,2))
    for n in a:
        check_step(a[n],b[n],n in (1856,1858,1860,1862,1864,1868,1870,1872,1874,1878,1880),f"run {n}")
    print("PASS. Running, stopping, descending, manual camera and both jumps.",flush=True)

    shots = range(1854,1899)
    live = run("mid",BATTLE,shots,1854)
    resumed = run("mid-load",BATTLE,shots,source="mid",field=1854)
    require(live==resumed,"Mid-step resume changed")
    print("PASS. Mid-step load.",flush=True)

    a,b = pair("fight",BATTLE,[1856,*COMBAT_FRAMES],11502)
    require(a[1856]!=b[1856] and all(a[n]==b[n] for n in COMBAT_FRAMES),
            "Expected only the stair capture to change")
    print("PASS. F-Bilan frames and full state after combat match.",flush=True)


if __name__=="__main__":
    os.chdir(HOME)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ship-save",required=True,type=Path)
    parser.add_argument("--port-state",type=Path,help="J.Port pier test snapshot at field 1932")
    args=parser.parse_args()
    verify(PLAYER,args.ship_save,args.port_state)
