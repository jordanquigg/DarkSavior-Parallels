"""Exercise the native settings loop and keyboard save state handoff in isolation."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import compile_pc
from verify import HOME, SCRIPT, require


def main():
    os.chdir(HOME)
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--native",action="store_true",help="Use a hidden native window instead of SDL's dummy video driver")
    p.add_argument("--scale",type=int,choices=range(1,11),default=3)
    p.add_argument("--states",type=Path,help="seed the test folder with copies of three existing slots")
    p.add_argument("--backup",action="store_true",help="load the previous version through the F1 menu")
    p.add_argument("--profiles",action="store_true",help="switch to a named profile at the title before playing")
    p.add_argument("--confirm-ms",type=int,choices=range(0,4501),metavar="MS",default=0,
                   help="Wait between load prompts in the test host. Use 300 for a typical confirmation.")
    p.add_argument("--no-preparation",action="store_true",help="Start the new player only after confirming")
    p.add_argument("--cancel-first",action="store_true",help="Cancel an F9 load before testing the confirmed one")
    args=p.parse_args()
    if not args.backup and args.confirm_ms>=3400:
        p.error("Use --backup for a long confirmation. The F9 prompt expires after 3.5 seconds.")
    root=Path(tempfile.mkdtemp(prefix="menu-",dir="build"))
    print(root,flush=True)
    compile_pc.PC=root/"player"
    compile_pc.build(menu_test=True)
    shutil.copyfile("PC/disc.txt",compile_pc.PC/"disc.txt")
    settings=root/"settings.ini"
    settings.write_text(f"[Game]\nprepare_load={int(not args.no_preparation)}\n[Video]\ninterpolate=1\nstair_camera=1\n")
    env=dict(os.environ,DS_TEST_WINDOW="1",DS_TEST_RESTORE="1",SDL_AUDIO_DRIVER="dummy")
    if args.confirm_ms:
        env["DS_TEST_CONFIRM_MS"]=str(args.confirm_ms)
    if args.cancel_first:
        env["DS_TEST_CANCEL"]="1"
    bank=root
    if args.profiles:
        env["DS_TEST_PROFILES"]="1"
        bank=root/"profile-2"
        bank.mkdir()
        # Stand-ins in the default folder must be neither decoded nor replaced.
        for name in ("state-1.dss","state-2.dss","state-2.bak.dss","backup.bin"):
            (root/name).write_bytes(b"unchanged")
    if args.states:
        for n in range(1,4):
            name=f"state-{n}.dss"
            shutil.copy2(args.states/name,bank/name)
        env["DS_TEST_SEEDED"]="1"
    if args.backup:
        env["DS_TEST_BACKUP"]="1"
    if not args.native:
        env.update(SDL_VIDEO_DRIVER="dummy",SDL_RENDER_DRIVER="software")
    log=root/"menu.log"
    # Make a hardcoded launcher name fail instead of silently using another build.
    player=compile_pc.PC/"DarkSavior-menu-test.exe"
    (compile_pc.PC/"DarkSavior.exe").rename(player)
    cmd=[player,"--interp","--input",SCRIPT,"--out",root,
         "--scale",str(args.scale),"--vblanks","5104"]
    with log.open("wb") as stream:
        result=subprocess.run(cmd,stdout=stream,stderr=stream,env=env,
                              timeout=90,creationflags=subprocess.CREATE_NO_WINDOW)
    # The restored process acknowledges the handoff before testing resume.
    end=time.monotonic()+5
    while not (root/"continued.png").exists() and time.monotonic()<end:
        time.sleep(.05)
    body=log.read_text(errors="replace")
    require(result.returncode==0 and "PASS: F1" in body and "save state loaded in new player" in body,
            f"Menu checks failed. See {log}")
    saved = settings.read_text(encoding="utf-8")
    require(f"prepare_load={int(not args.no_preparation)}\n" in saved,"Preparation option not retained")
    if args.no_preparation or args.confirm_ms>=3500 or args.confirm_ms<3000:
        require(("Confirmed prepared state load" in body)==(not args.no_preparation and args.confirm_ms<3500),
                f"Unexpected load preparation path. See {log}")
    require(body.count("Snapshot resumed at field")==1,f"Cancelled load resumed the game. See {log}")
    if args.profiles:
        require("save_profile=1\n" in saved and "profile_name_2=Caf\u00e9 / A\n" in saved,
                "Named profile failed to persist")
        for name in ("state-1.dss","state-2.dss","state-2.bak.dss","backup.bin"):
            require((root/name).read_bytes()==b"unchanged",f"Original profile changed {name}")
        require((bank/"backup.bin").stat().st_size>32 and (bank/"state-2.dss").stat().st_size>0x200000,
                "Game files and states did not use the same profile")
        if args.backup:
            require((bank/"state-2.bak.dss").stat().st_size>0x200000,"Missing profile backup")
        print("PASS. Named profile, save bank isolation and state handoff.")
    require("startup_style=0" in saved and (root/"original-title.png").is_file(),
            "Original startup style did not persist")
    require("interpolate=" not in saved and "stair_camera=" not in saved and "stair_smoothing=1" in saved,
            "Legacy video settings did not migrate")
    require("motion_rate="+("1" if "internal_resolution=4" in saved else "0") in saved,
            "Motion setting did not persist with the renderer")
    require("true_transparency="+("1" if "internal_resolution=4" in saved else "0") in saved,
            "Transparency setting did not persist with the renderer")
    require("hd_characters="+("1" if "internal_resolution=4" in saved else "0") in saved,
            "Character setting did not persist with the renderer")
    require("hd_environments="+("1" if "internal_resolution=4" in saved else "0") in saved,
            "Environment setting did not persist with the renderer")
    require("hd_dialogue=1" in saved and (root/"dialogue.png").is_file(),
            "Dialogue font setting did not persist")
    require("colour_preset=4" in saved and (root/"colours.png").is_file(),
            "Colour preset did not persist")
    require("texture_pack=0" in saved and (root/"textures.png").is_file(),
            "Texture pack did not switch off")
    require(all(key+"=0" in saved for key in ("map_crossings","scenery_depth","continuous_water","smooth_backgrounds")),
            "Independent world rendering options did not persist")
    for name in ("game","modern","original","listening","conflict","controller","scroll","video","effects","stairs","distance","transparency","characters","environments","audio","preview","slots","confirm","backup","resumed","loaded","continued"):
        require((root/f"{name}.png").is_file(),f"Missing {name} image at {root}")
    if args.backup:
        require((root/"previous.png").is_file(),"Missing gamepad backup confirmation")
    for line in body.splitlines():
        if any(word in line for word in ("PASS:", "Mean delay", "SDL renderer", "Snapshot resumed", "State handoff")):
            print(line)
    print(f"PASS. Saved and continued from slot 2. Inspect {root} for screenshots.")


if __name__=="__main__":
    main()
