"""Exercise the pack loader and F12 texture guide with synthetic RGBA swatches."""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

import compile_pc
from verify import HOME, require
from verify_gpu import WIDE, rows


def swatch(w,h):
    # Binary PNG fixture. Different halves expose mirrors and UV drift.
    def chunk(tag,data):
        return struct.pack(">I",len(data))+tag+data+struct.pack(">I",zlib.crc32(tag+data))
    head=struct.pack(">IIBBBBB",w,h,8,6,0,0,0)
    scan=b"\0"+b"\xff\0\0\xff"*(w//2)+b"\0\xff\0\xff"*(w-w//2)
    return (b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",head)+chunk(b"IDAT",zlib.compress(scan*h))
            +chunk(b"IEND",b""))


def guide(out,n):
    require((out/f"display-{n}.png").is_file(),"Missing F12 image")
    text=(out/f"textures-{n}.html").read_text(encoding="utf-8")
    data=text.split("const surfaces=[\n")[1].split("];")[0]
    return [json.loads(line.rstrip(",")) for line in data.splitlines() if line]


def check(root,exe,source):
    pack=exe.parent/"Textures"
    # Only a dedicated test build may receive these swatches.
    require(exe.resolve().is_relative_to(root.resolve()) and not pack.exists(),"Use a fresh private player")
    pack.mkdir()
    def run(name,mode=1,hd=0,walk=False,capture=True):
        out=root/name
        out.mkdir()
        shutil.copyfile(source,out/"state-1.dss")
        (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\nvsync=0\nmotion_rate=0\n"
            f"internal_resolution=4\naspect=5\ntexture_pack={mode}\nscreenshot=1\n")
        shots="1979,1990,2002" if walk else "1979"
        args=[exe,"--out",out,"--restore-slot","1","--vblanks","2006" if walk else "1983",
              "--checkpoint-at","1981","--shot",shots,"--input","1981:UP,2004:"]
        env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy")
        env["DS_TEST_PACK" if capture else "DS_TEST_F12"]="1"
        if hd:
            env.update(DS_TEST_FILTER_ACTORS="1",DS_TEST_FILTER_WORLD="1")
        if name=="animation":
            env["DS_TEST_PACK_CYCLE"]="1"
        with (out/"test.log").open("wb") as log:
            subprocess.run(args,check=True,stdout=log,stderr=log,env=env,timeout=60,
                           creationflags=subprocess.CREATE_NO_WINDOW)
        return out

    def frame(out,prefix="gpu",n=1979):
        return rows(out/f"{prefix}-{n}.png",4*WIDE,960)

    base=run("original",0,capture=False)
    require((base/"display-1979.png").exists() and not (base/"textures-1979.html").exists(),
            "Ordinary F12 should save just a screenshot")
    clean=run("guide")
    require(frame(base)==frame(clean),"Empty pack altered the picture")
    seen=guide(clean,1979)
    require(guide(run("no-pack",0),1979)==seen,"Shift+F12 should work without a pack")
    actors=[s for s in seen if s[0].startswith("actor-")]
    stand=next(s for s in actors if s[3]<2*WIDE<s[5] and s[4]>150)
    flip=next(s for s in actors if s[1]==1 and s[8]>80)
    floor=next(s for s in seen if s[0].startswith("world-48x48-") and s[3:5]==[2*WIDE+6,690])
    def generate(surface,sharp=False):
        w,h=map(int,surface[0].split("-")[1].split("x"))
        path=pack/(surface[0]+(".sharp" if sharp else "")+".png")
        path.write_bytes(swatch(w*2,h*2))
        return path

    def mirror_check(image,s,reverse):
        x0,x1=sorted((s[3],s[5]))
        # Jack crosses the top of the mirrored sprite. Keep the samples
        # on the lower third and verify his foreground pixel separately.
        y=s[8]-20
        left=image[y][3*(x0+16):3*(x0+17)]
        right=image[y][3*(x1-16):3*(x1-15)]
        if reverse:
            left,right=right,left
        require(left[0]>left[1]+150 and right[1]>right[0]+150,
                f"Incorrect orientation at {s[0]} {left.hex()} {right.hex()}")

    # Short files, a wrong aspect and a valid file with a different CLUT.
    (pack/(flip[0]+".png")).write_bytes(b"short")
    (pack/(stand[0]+".png")).write_bytes(swatch(47,82))
    other=stand[0][:-1]+("0" if stand[0][-1]!="0" else "1")
    (pack/(other+".png")).write_bytes(swatch(48,82))
    invalid=run("invalid")
    require(frame(invalid)==frame(base) and not any(s[2] for s in guide(invalid,1979)),"Bad files matched")
    tile=generate(floor,sharp=True)
    animation=run("animation")
    require(frame(animation)!=frame(base) and frame(animation)==frame(animation,"animated-restored") and
            frame(animation,"animated-native")==frame(animation,"animated")!=frame(animation),
            "Stale world tile at a reused texture address")
    tile.rename(root/"tile.png")
    generate(stand)
    generate(flip)
    sprites=run("sprites",walk=True)
    image=frame(sprites)
    mirror_check(image,stand,False)
    mirror_check(image,flip,True)
    x=flip[3]-16
    require(image[30][3*x:3*x+3]==frame(base)[30][3*x:3*x+3],"Replacement hid foreground actor")
    require(all(sum(s[2] for s in guide(sprites,n))==0 and frame(sprites,n=n)==frame(sprites,"unpacked",n)
                for n in (1990,2002)),"Stale replacement on another animation cel")
    require(frame(sprites,"unpacked")==frame(base) and frame(sprites,"reloaded")==image,
            "Preview did not restore original or replacement")
    (root/"tile.png").rename(tile)
    both=run("both")
    require(frame(both)!=image and frame(both)==frame(both,"reloaded"),"World replacement missing")
    legacy=run("enabled",2,capture=False)
    require(not (legacy/"textures-1979.html").exists(),"Legacy Inspect still intercepts F12")
    require(frame(legacy)==frame(both) and frame(run("disabled",0))==frame(base),"On/off mismatch")
    for out in (clean,invalid,sprites,both):
        for file in ("state-1.dss","shot-1979.png"):
            require((out/file).read_bytes()==(base/file).read_bytes(),f"Pack altered {file}")
    sharp=run("sharp",hd=1)
    (pack/(floor[0]+".sharp.png")).rename(pack/(floor[0]+".png"))
    smooth=run("smooth",hd=1)
    require(frame(sharp)!=frame(smooth),"Per-file sharp override ignored")
    require(frame(sharp,"unpacked")==frame(smooth,"unpacked"),"Original changed")
    print("PASS. F12 screenshot, Shift+F12 guide with and without packs, legacy Inspect, palette matching, mirrored and animated sprites, scenery, sharp override, invalid files, unchanged state.")


def main():
    os.chdir(HOME)
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port-state",required=True,type=Path,help="Private US field 1970 snapshot")
    args=p.parse_args()
    root=Path(tempfile.mkdtemp(dir="build",prefix="packs-")).resolve()
    print(root,flush=True)
    compile_pc.PC=root/"player"
    compile_pc.build(gpu_test=True)
    shutil.copyfile("PC/disc.txt",compile_pc.PC/"disc.txt")
    check(root,compile_pc.PC/"DarkSavior.exe",args.port_state)


if __name__=="__main__":
    main()
