"""Test the new viewports and the two colour paths with private US snapshots."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from functools import lru_cache
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import compile_pc
from verify import HOME, require
from verify_gpu import WIDE, WIDTHS, rows

FIELDS = dict(port=1979, bridge=1943, street=35381, gate=22716, arch=55023, log=59712,
              crossing=69492, basin=45536, bed=52742, edges=164926, crew=3082)


def grade(picture, i):
    # Independent check using the luminance contribution of each channel.
    @lru_cache(None)
    def pixel(rgb):
        r,g,b=rgb
        light=14*r+45*g+5*b
        if i<=2:
            values=(256*r,246*g,223*b) if i==1 else (225*r,246*g,256*b)
        else:
            sign=1 if i==3 else -1
            values=[v*256+sign*(64*v-light) for v in rgb]
        return bytes(max(0,min(255,(v+128)//256)) for v in values)
    return [b"".join(pixel(line[x:x+3]) for x in range(0,len(line),3)) for line in picture]


def check(root,exe,states,actions=None):
    def render(label,room="port",aspect=7,scale=1,colour=0,screen=None,hide=False,hd=False):
        n=FIELDS[room]
        out=root/label
        out.mkdir()
        src=actions/"crew/state-1.dss" if room=="crew" else states/f"{room}.dss"
        shutil.copyfile(src,out/"state-1.dss")
        (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\nvsync=0\nmotion_rate=0\n"
            f"aspect={aspect}\ninternal_resolution={scale}\ncolour_preset={colour}\nhd_dialogue={int(hd)}\n")
        cmd=[exe,"--out",out,"--restore-slot","1","--shot",str(n),"--vblanks",str(n+2)]
        env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",SATURNKIT_VDP2_HIDE="4" if hide else "0")
        if screen:
            env["DS_TEST_STARTUP"]=screen
        if room=="crew":
            cmd.extend(["--input","3010:PAD_A,3023:"])
            if hd:
                env["DS_TEST_DIALOGUE"]="1"
        with (out/"test.log").open("wb") as log:
            subprocess.run(cmd,stdout=log,stderr=log,check=True,env=env,timeout=45,
                           creationflags=subprocess.CREATE_NO_WINDOW)
        return out

    def centre(room):
        n=FIELDS[room]
        original=None
        for a,w in WIDTHS.items():
            out=render(f"{room}-{a}",room,a)
            frame=rows(out/f"gpu-{n}.png",w,240)
            off=(w-WIDE)*3//2
            core=[line[off:off+WIDE*3] for line in frame]
            native=(out/f"shot-{n}.png").read_bytes()
            if original is None:
                original=(core,native)
            require((core,native)==original,f"Viewport changed original scene at {room}/{w}")
        if room in ("street","crew"):
            blank=render(f"{room}-no-hud",room,hide=True)
            hidden=rows(blank/f"gpu-{n}.png",WIDTHS[7],240)
            require(hidden!=frame,f"Missing HUD test at {room}")
            end=(WIDTHS[7]-352)*3//2
            for a,b in zip(hidden,frame):
                require(a[:end]==b[:end] and a[-end:]==b[-end:],f"Wrapping HUD at {room}")

    rooms=[r for r in FIELDS if r!="edges" and (r!="crew" or actions)]
    with ThreadPoolExecutor(2) as pool:
        list(pool.map(centre,rooms))
    print(f"PASS. Unchanged centres in {len(rooms)} scenes at 16:9, 21:9 and 32:9. HUD bounds verified.",flush=True)
    if actions:
        out=render("font","crew",hd=True)
        modern,original,restored=[rows(out/f"{prefix}-3082.png",4*WIDTHS[7],960) for prefix in ("text","toggle","return")]
        require(modern==restored and modern!=original,"Dialogue switch")
        end=(WIDTHS[7]-352)*3*2
        changes=[y for y,(a,b) in enumerate(zip(modern,original)) if a!=b]
        require(changes[0]>=592 and changes[-1]<880 and
                all(a[:end]==b[:end] and a[-end:]==b[-end:] for a,b in zip(modern,original)),
                "HD font escaped the centre panel")
        print("PASS. Native and HD dialogue on the ship.",flush=True)

    # Compare the actual SDL output as well as the enlarged GPU buffers.
    # At 1080p the 4:3 region must occupy exactly 1440 screen pixels.
    for scale in (1,4):
        def presented(aspect,width):
            out=render(f"shape-{scale}-{aspect}","street",aspect,scale,screen=f"{width}x1080")
            frame=rows(out/f"original-{FIELDS['street']}.png",width,1080)
            edge=(width-1440)*3//2
            centre=[r[edge:-edge] for r in frame]
            for side in (slice(None,edge),slice(-edge,None)):
                visible=sum(any(r[side]) for r in frame)
                require((visible==0 if aspect==1 else visible>500),f"Side coverage at {aspect}/{scale}")
            return centre
        core=presented(1,1920)
        for aspect,width in ((5,1920),(6,2560),(7,3840)):
            wide=presented(aspect,width)
            require(core==wide,f"Changed 4:3 proportions or HUD at {aspect}/{scale}")
    print("PASS. Original 4:3 display proportions at 1x and 4x with new scenery on both sides.",flush=True)

    out=render("monitor",aspect=6,screen="1720x720")
    rows(out/"gpu-1979.png",632,240)
    view=rows(out/"original-1979.png",1720,720)
    require(all(all(any(line[x:x+3]) for line in view) for x in (0,5157)),"21:9 monitor margins")
    out=render("dense","edges",scale=4)
    rows(out/"gpu-164926.png",4*WIDTHS[7],960)
    require(all(line.split(",")[1]=="1" for line in (out/"cost.csv").read_text().splitlines()
                if int(line.split(",")[0])>=164900),"32:9 dense capture dropped a frame")
    print("PASS. 3440:1440 display ratio and dense 32:9 GPU 4x.",flush=True)

    for gpu in (False,True):
        for tone in range(5):
            if gpu:
                out=render(f"gpu-{tone}",colour=tone)
                image=rows(out/"gpu-1979.png",WIDTHS[7],240)
            else:
                out=render(f"software-{tone}",aspect=2,scale=0,colour=tone,screen="704x480")
                image=rows(out/"original-1979.png",704,480)
            if not tone:
                ref=image
                if not gpu:
                    native=rows(out/"shot-1979.png",352,240)
                    require(all(row==b"".join(line[i:i+3]*2 for i in range(0,len(line),3))
                                for row,line in zip(image[::2],native)),"Original RGB changed")
            else:
                require(image==grade(ref,tone) and image!=ref,f"Colour {tone}, GPU={gpu}")
    print("PASS. Original palette and four colour presets on software and GPU.",flush=True)


def main():
    os.chdir(HOME)
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--states",required=True,type=Path,help="Directory of US renderer test snapshots")
    p.add_argument("--actions",type=Path,help="Include the crew conversation from verify_actions")
    args=p.parse_args()
    root=Path(tempfile.mkdtemp(dir="build",prefix="wide-")).resolve()
    print(root,flush=True)
    compile_pc.PC=root/"player"
    compile_pc.build(gpu_test=True)
    shutil.copyfile("PC/disc.txt",compile_pc.PC/"disc.txt")
    check(root,compile_pc.PC/"DarkSavior.exe",args.states,args.actions)


if __name__=="__main__":
    main()
