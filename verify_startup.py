"""Compare PC and Saturn startup presentations of the same US fields."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import compile_pc
from verify import HOME, require
from verify_gpu import rows


def check(root, exe, bank=None):
    def run(name, fields, keys, width, backup=None, seed=None, cfg="", checkpoint=0):
        out=root/name
        out.mkdir()
        if backup:
            shutil.copyfile(backup,out/"backup.bin")
        if seed:
            shutil.copyfile(seed,out/"state-1.dss")
        (out/"settings.ini").write_text(cfg)
        command=[exe,"--out",out,"--input",keys,"--vblanks",str(max(fields)+2),
                 "--shot",",".join(map(str,fields))]
        if seed:
            command.extend(["--restore-slot","1"])
        if checkpoint:
            command.extend(["--slot","1","--checkpoint-at",str(checkpoint)])
        env=dict(os.environ,DS_TEST_WINDOW="1",DS_TEST_STARTUP=f"{width}x720",SDL_AUDIO_DRIVER="dummy")
        with (out/"log.txt").open("wb") as log:
            subprocess.run(command,stdout=log,stderr=log,env=env,check=True,timeout=150,
                           creationflags=subprocess.CREATE_NO_WINDOW)
        for n in fields:
            for style in ("startup","original"):
                rows(out/f"{style}-{n}.png",width,720)
        return out

    def changed(out, n):
        return (out/f"startup-{n}.png").read_bytes()!=(out/f"original-{n}.png").read_bytes()

    def shot(out,n):
        return (out/f"startup-{n}.png").read_bytes()

    # Save a private title checkpoint for other paths. No live .dss is opened.
    keys="257:START,271:,650:START,660:,810:A,820:,1220:DOWN,1234:,1320:A,1332:"
    main=run("new",[320,620,705,813,850,1190,1280,1400],keys,1280,checkpoint=590)
    require(not changed(main,320) and not changed(main,1400),"Unexpected intro or game overlay")
    require(all(changed(main,n) for n in (620,705,813,850,1190,1280)),"Missing title or empty files")
    require(shot(main,813)==shot(main,850),"Loading screen changed during the title handoff")
    require(shot(main,1190)!=shot(main,1280),"File selection failed to move")
    source=main/"state-1.dss"
    sound=run("sound",[620,705,754,810,1350],
              "650:START,660:,730:DOWN,744:,801:A,813:",960,seed=source)
    require(all(changed(sound,n) for n in (620,705,754,810)),"Missing title or Sound Test selection")
    require(shot(sound,705)!=shot(sound,754),"Sound Test did not take focus")
    require(not changed(sound,1350),"Title replaced Sound Test")
    off=run("off",[620,705],"650:START,660:",1280,seed=source,cfg="startup_style=0\n")
    for n in (620,705):
        require(not changed(off,n),"Original mode intercepted the title")
        require(shot(off,n)==(main/f"original-{n}.png").read_bytes(),"Original mode changed the picture")
        require((off/f"shot-{n}.png").read_bytes()==(main/f"shot-{n}.png").read_bytes(),
                "Native picture changed with startup style")
    if bank:
        # Highlight the Erase command and move the cursor. Never confirm a file.
        files=run("saved",[1180,1280,1360,1420],
                  "650:START,660:,810:A,820:,1240:DOWN,1251:,1300:A,1310:,1390:UP,1400:",
                  960,backup=bank,seed=source)
        require(all(changed(files,n) for n in (1180,1280,1360,1420)),"Missing populated menu")
        require(shot(files,1180)!=shot(files,1280) and shot(files,1280)!=shot(files,1360),"Begin and Erase focus")
        require((files/"backup.bin").read_bytes()==bank.read_bytes(),"Selecting a command wrote a save")
    print(f"PASS. Startup, original mode, file navigation and Sound Test at {root}",flush=True)


def main():
    os.chdir(HOME)
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bank",type=Path,help="Existing populated US backup.bin to copy into the private test")
    args=p.parse_args()
    root=Path(tempfile.mkdtemp(prefix="startup-",dir="build"))
    print(root,flush=True)
    compile_pc.PC=root/"player"
    compile_pc.build(gpu_test=True)
    shutil.copyfile("PC/disc.txt",compile_pc.PC/"disc.txt")
    check(root,compile_pc.PC/"DarkSavior.exe",args.bank)


if __name__=="__main__":
    main()
