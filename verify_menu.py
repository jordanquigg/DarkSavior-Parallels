"""Exercise the native settings loop and in-place save state loads in isolation."""
import argparse
import configparser
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib
import compile_pc
from verify import HOME, SCRIPT, require


def compare_loads(player, root, first, other, env, modes=("control", "switch", "reject", "rollback")):
    """Advance a fixed interval, including a round trip to a different slot or a failed load."""
    reference=None
    for mode in modes:
        work=root/mode
        work.mkdir()
        settings=work/"settings.ini"
        settings.write_text("[Video]\ninternal_resolution=4\naspect=5\nmotion_rate=1\n")
        data=bytearray(other.read_bytes())
        if mode=="reject":
            data[-1]^=1  # fails file checksum before any guest state changes
        if mode=="rollback":
            # Valid envelope and checksum, but an extra byte at the end
            # makes the device visitor fail AFTER both CPUs have changed.
            data.append(0)
            struct.pack_into("<I",data,24,len(data)-32)
            struct.pack_into("<I",data,0,zlib.crc32(memoryview(data)[4:]))
        shutil.copyfile(first,work/"state-1.dss")
        (work/"state-2.dss").write_bytes(data)
        log=work/"run.log"
        with log.open("wb") as stream:
            result=subprocess.run([player,"--restore-slot","1","--out",work,"--scale","1"],
                stdout=stream,stderr=stream,env=dict(env,DS_TEST_SWITCH=mode),
                timeout=20,creationflags=subprocess.CREATE_NO_WINDOW)
        trace=log.read_text(errors="replace")
        count={"control":0,"switch":2,"reject":0,"rollback":1}[mode]
        require(result.returncode==0 and "comparison complete" in trace and
                trace.count("In-place restore")==count, f"Restore check failed. See {log}")
        require((work/"state-1.dss").read_bytes()==first.read_bytes() and
                (work/"state-2.dss").read_bytes()==data,f"Load changed a slot in {work}")
        observed=(work/"state-3.dss").read_bytes()
        if mode=="control":
            reference=observed
        else:
            require(reference==observed,f"Full machine state mismatch after {mode}. See {work}")
            print(f"PASS. Full machine state matched after {mode}.",flush=True)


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
    p.add_argument("--pause-on-load",action="store_true",help="Wait for controller A at the restored frame")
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
    # A legacy install has prepare_load but no pause preference.
    settings.write_text("[Game]\nprepare_load=1\n[Video]\ninterpolate=1\nstair_camera=1\n"
                        "hd_characters=1\nhd_environments=1\nscenery_depth=0\ncontinuous_water=0\n")
    env=dict(os.environ,DS_TEST_WINDOW="1",DS_TEST_RESTORE="1",SDL_AUDIO_DRIVER="dummy")
    if args.pause_on_load:
        env["DS_TEST_PAUSE"]="1"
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
    # Keep this test binary distinct from the player.
    player=compile_pc.PC/"DarkSavior-menu-test.exe"
    (compile_pc.PC/"DarkSavior.exe").rename(player)
    cmd=[player,"--interp","--input",SCRIPT,"--out",root,
         "--scale",str(args.scale),"--vblanks","5104"]
    with log.open("wb") as stream:
        result=subprocess.run(cmd,stdout=stream,stderr=stream,env=env,
                              timeout=90,creationflags=subprocess.CREATE_NO_WINDOW)
    body=log.read_text(errors="replace")
    require(result.returncode==0 and "PASS: F1" in body and "PASS: Same window" in body and
            "PASS: Undo load" in body and "FATAL" not in body, f"Menu checks failed. See {log}")
    defaults=configparser.ConfigParser(interpolation=None)
    defaults.read(root/"defaults.ini",encoding="utf-8")
    for setting in json.loads(Path("recomplauncher.json").read_bytes())["settings"]:
        for path,value in setting["defaults"].items():
            section,key=path.split("/",1)
            require(defaults.get(section,key)==value,f"Launcher and game disagree on {path}")
    print("PASS. First launch, launcher defaults, Video reset and saved preferences.")
    saved = settings.read_text(encoding="utf-8")
    require(f"pause_on_load={int(args.pause_on_load)}\n" in saved and "prepare_load=" not in saved,
            "Legacy preparation or pause preference error")
    require((root/"paused.png").is_file()==args.pause_on_load,"Wrong pause behaviour")
    require(body.count("Snapshot resumed at field")==2 and body.count("In-place restore")==2 and
            body.count("SDL renderer:")==1 and body.count("data CRC")==1,
            f"Expected just one load and one undo with one disc check and one renderer. See {log}")
    if args.profiles:
        require("save_profile=1\n" in saved and "profile_name_2=Caf\u00e9 / A\n" in saved,
                "Named profile failed to persist")
        for name in ("state-1.dss","state-2.dss","state-2.bak.dss","backup.bin"):
            require((root/name).read_bytes()==b"unchanged",f"Original profile changed {name}")
        require((bank/"backup.bin").stat().st_size>32 and (bank/"state-2.dss").stat().st_size>0x200000,
                "Game files and states did not use the same profile")
        if args.backup:
            require((bank/"state-2.bak.dss").stat().st_size>0x200000,"Missing profile backup")
        print("PASS. Named profile, save bank isolation and in-place restore.")
    require("startup_style=0" in saved and (root/"original-title.png").is_file(),
            "Original startup style did not persist")
    require("interpolate=" not in saved and "stair_camera=" not in saved and "stair_smoothing=1" in saved,
            "Legacy video settings did not migrate")
    require("motion_rate="+("1" if "internal_resolution=4" in saved else "0") in saved,
            "Motion setting did not persist with the renderer")
    require("true_transparency="+("1" if "internal_resolution=4" in saved else "0") in saved,
            "Transparency setting did not persist with the renderer")
    require(all(key+"=" not in saved for key in ("hd_characters","hd_environments","scenery_depth","continuous_water")),
            "Retired settings were saved")
    save_options=saved.split("[Saves]\n")[-1].split("[Save profiles]")[0]
    require("[Saves]\n" in saved and all(k+"=" in save_options for k in ("quick_slot","pause_on_load","save_profile")),
            "Save options were not kept together")
    require("hd_dialogue=1" in saved and (root/"dialogue.png").is_file(),
            "Dialogue font setting did not persist")
    require("colour_preset=4" in saved and (root/"colours.png").is_file(),
            "Colour preset did not persist")
    require("hd2d=0\n" in saved and (root/"hd2d-off.png").is_file() and
            (root/"hd2d.png").is_file()==("internal_resolution=4" in saved),
            "HD-2D preset navigation or renderer fallback failed")
    require("texture_pack=" not in saved and not (player.parent/"Textures").exists(),
            "Unexpected development settings or folder in player")
    # GPU-only switches keep their previous values when disabled.
    scenery = "0" if "internal_resolution=4" in saved else "1"
    require(all(f"{key}={scenery}" in saved for key in ("map_crossings","smooth_backgrounds")),
            "World rendering options did not persist")
    require((root/"shot-5020.png").is_file() and (root/"display-5020.png").is_file(),
            "Capture menu must save both original and displayed screenshots")
    for name in ("game","capture","shortcuts","quit","more","modern","original","listening","conflict","controller","scroll","video","effects","stairs","distance","transparency","save-settings","profile-locked","audio","preview","slots","confirm","backup","resumed","loaded","continued","undo","undone"):
        require((root/f"{name}.png").is_file(),f"Missing {name} image at {root}")
    if args.backup:
        require((root/"previous.png").is_file(),"Missing gamepad backup confirmation")
    for line in body.splitlines():
        if any(word in line for word in ("PASS:", "Mean delay", "SDL renderer", "Snapshot resumed", "In-place restore")):
            print(line)
    print(f"PASS. Saved and continued from slot 2. Inspect {root} for screenshots.")
    compare_loads(player,root,bank/"state-2.dss",bank/"state-1.dss",env)
    if args.states:
        check=root/"existing"
        check.mkdir()
        compare_loads(player,check,args.states/"state-1.dss",args.states/"state-3.dss",env)


if __name__=="__main__":
    main()
