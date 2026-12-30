"""Test native snapshots in fresh processes, using private copies of in-game saves."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import zlib
from verify import HOME, PLAYER, SCRIPT, FRAMES, require

# These optional routes assume specific slot positions and inventories. They
# are input traces only. No save data or screenshots are part of the builder.
LOAD = "257:START,271:,650:START,660:,810:A,820:,980:A,990:,1150:A,1158:,1187:A,1195:,"
PORT = LOAD + "1550:DOWN,1580:,1588:RIGHT,1830:,1840:DOWN,2150:"
BATTLE = (LOAD +
    "1550:LEFT,1590:DOWN,1620:LEFT+A,1674:LEFT,1714:UP,1834:RIGHT,1844:UP,2024:,2038:RIGHT,2176:,"
    "2186:UP,2414:,2424:LEFT,2554:,2564:UP,2658:UP+B,2670:UP,2687:UP+B,2699:UP,2716:UP+B,2728:UP,"
    "2745:UP+B,2757:UP,2774:UP+B,2778:,2794:RIGHT+B,2839:RIGHT,2933:,2943:UP,3033:,3043:LEFT,3123:,"
    "3143:UP,3167:,3177:LEFT,3277:,3302:X,3312:,3377:DOWN,3387:,3405:A,3415:,3480:RIGHT,3488:,"
    "3513:A,3522:,3572:A,3581:,3614:LEFT,3729:," + ",".join(f"{n}:A,{n+8}:" for n in range(3770,11501,37)))
COMBAT_FRAMES = {
    4750:"6af1a92b9480772b", 4950:"93b465254e61674e", 5140:"940ec0c9fa407ce3",
    6100:"4c11b2d4a5db6c4e", 7410:"94b8469d8d93edf3",
    10270:"ebfa8454a55ed9d3", 10800:"e0f87ea8de343351", 11500:"2fd912612fdcce22",
}
PORT_FRAMES = {1700:"f51812efabbe2e78", 1970:"0ccf58926ba396eb", 2050:"deb0a19f3ef80dc7", 2110:"d520a0ee59ecbb7f"}
PIER_WALK = range(1920, 2111, 10)


def check_pier(path):
    # The runtime's headless PNG writer emits one IDAT, RGB with filter 0.
    # Measure only the inside of the diagonal pier beside the player's feet.
    # The old renderer exposed 36 to 147 water pixels here as the camera moved.
    png = path.read_bytes()
    pixels = zlib.decompress(png[png.index(b"IDAT")+4:])
    stride = 352*3 + 1
    require(len(pixels) == 240*stride and not any(pixels[::stride]), f"Unexpected capture format at {path}")
    for y in range(64,180):
        for x in range(200,296):
            if 460 < 2*y+x < 560:
                i = y*stride + 1 + 3*x
                if pixels[i+2] > 110 and pixels[i+2] > pixels[i]+40:
                    raise RuntimeError(f"Blue streak at ({x}, {y}) in {path}")


def remaining_inputs(script, field):
    # Only new input after the snapshot is supplied. At the boundary the
    # virtual controller can start with a button already held.
    actions = [(int(n), keys) for n, keys in (part.split(":") for part in script.split(",") if part)]
    held = next((keys for n, keys in reversed(actions) if n <= field), "")
    return ",".join([f"{field}:{held}"] + [f"{n}:{keys}" for n, keys in actions if n > field])


def check(player, out, slot, source, script, target, frames):
    scene = out / ("slot-" + str(slot))
    scene.mkdir()
    sandbox = scene / "backup.bin"
    if source:
        shutil.copyfile(source, sandbox)
    def run(name, args, status=0, work=scene):
        log = scene / (name + ".log")
        with log.open("wb") as dest:
            p = subprocess.run([player, "--headless", "--out", work, *args],
                               stderr=dest, stdout=dest, timeout=150)
        body = log.read_text(errors="replace")
        require(p.returncode == status and "fallback " not in body, f"Check {log}")
        if status == 0 and "--restore-slot" in args:
            require("Snapshot restored directly" in body and "boot: " not in body and "IP.BIN:" not in body,
                    f"Load re-entered the boot program. Check {log}")
        return body

    last = max(frames)
    clock = str(int(time.time()))
    shots = sorted(set(frames).union(PIER_WALK if script == PORT else ()))
    run("record", ["--initial-clock",clock,"--slot", str(slot), "--checkpoint-at", str(target), "--input", script,
                   "--vblanks", str(max(shots)+4), "--dump", str(last), "--shot", ",".join(map(str, shots))])
    if script == PORT:
        for n in PIER_WALK:
            check_pier(scene / f"shot-{n}.png")
    for n, expected in frames.items():
        shot = scene / f"shot-{n}.png"
        actual = hashlib.sha256(shot.read_bytes()).hexdigest()[:16]
        require(actual == expected, f"Different frame {n} in {scene}. Got {actual}. Check starting save.")
    captured = {n:(scene / f"shot-{n}.png").read_bytes() for n in shots}
    dump = scene / f"dump-{last}.bin"
    video_memory = dump.read_bytes()
    dump.rename(scene / "original-video.bin")
    original = scene / f"shot-{target}.png"
    recorded = scene / "recorded.png"
    original.rename(recorded)
    state = scene / f"state-{slot}.dss"
    # A load should never rewrite an unrelated in-game save.
    marker = b"Unrelated backup must stay byte-for-byte identical."
    sandbox.write_bytes(marker)
    restore = ["--restore-slot", str(slot), "--vblanks", str(target+3), "--shot", str(target)]
    start = time.perf_counter()
    loaded = run("load", restore)
    duration = time.perf_counter()-start
    require(f"Snapshot resumed at field {target}" in loaded and original.read_bytes() == recorded.read_bytes(),
            f"Restored frame mismatch at {scene}")
    data = state.read_bytes()
    try:
        # Save again after continuing from a loaded state. For F-Bilan this
        # captures the winner screen, then loads it with no fight inputs.
        later = 10270 if script == BATTLE else next(n for n in sorted(frames) if n > target)
        def continue_from(start, name, extra):
            wanted = [n for n in shots if n >= start]
            for n in wanted:
                (scene / f"shot-{n}.png").rename(scene / f"{name}-before-{n}.png")
            args = ["--restore-slot", str(slot), "--vblanks", str(last+4),
                    "--shot", ",".join(map(str, wanted)), "--dump", str(last),
                    "--input", remaining_inputs(script,start)]
            body = run(name,args+extra)
            require(f"Snapshot resumed at field {start}" in body, f"Incorrect resume point at {scene}")
            for n in wanted:
                require((scene / f"shot-{n}.png").read_bytes() == captured[n],
                        f"Different frame at {n} after {name}")
            require(dump.read_bytes() == video_memory, f"Video memory mismatch after {name}")
            dump.rename(scene / f"{name}-video.bin")
        if script == BATTLE:
            # At 6100 Garian and F-Bilan have 64 and 49 HP. Save in combat,
            # finish from that state, then open the win with no input at all.
            continue_from(target, "continue", ["--checkpoint-at", "6100"])
            continue_from(6100, "combat", ["--checkpoint-at", str(later)])
            cold = scene / "victory"
            cold.mkdir()
            shutil.copyfile(state, cold / state.name)
            run("victory", ["--restore-slot", str(slot), "--vblanks", str(later+3),
                            "--shot", str(later)], work=cold)
            require((cold / f"shot-{later}.png").read_bytes() == captured[later],
                    f"Victory did not load directly in {cold}")
        else:
            continue_from(target, "continue", ["--checkpoint-at", str(later)])
        continue_from(later, "reload", ["--checkpoint-at",str(last+2)])
        # Byte comparison includes timing counters and unobservable random
        # state. A picture alone would miss a shifted slave CPU poll budget.
        reference = scene / "uninterrupted"
        reference.mkdir()
        if source:
            shutil.copyfile(source,reference / "backup.bin")
        run("reference",["--initial-clock",clock,"--slot",str(slot),"--input",script,
                         "--checkpoint-at",str(last+2),"--vblanks",str(last+4)],work=reference)
        require(state.read_bytes()==(reference / state.name).read_bytes(),
                f"Machine state changed through repeated restores. Check {scene}")
        state.write_bytes(data[:-1])
        run("truncated", restore, 1)
        state.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        run("damaged", restore, 1)
        state.write_bytes(b"legacy replay, not a snapshot")
        run("invalid-format", restore, 1)
    finally:
        state.write_bytes(data)
    require(sandbox.read_bytes() == marker, f"Unexpected save overwrite in {scene}")
    sandbox.unlink()
    print(f"PASS slot {slot} at field {target}, {len(shots)} images, restored in {duration:.2f}s, "
          "full state matched after repeated loads, corrupt states rejected, normal saves protected.", flush=True)


def check_rotation(player,root,source,field):
    # Seed with any compatible slot, including a pre-browser v2 file.
    scene=root/"rotation"
    scene.mkdir()
    current=scene/"state-1.dss"
    previous=scene/"state-1.bak.dss"
    shutil.copy2(source,current)
    def advance(backup,start,save=0):
        args=[player,"--headless","--out",scene,"--restore-backup" if backup else "--restore-slot",
              "1","--vblanks",str((save or start)+3),"--shot",str(start)]
        if save:
            args.extend(["--checkpoint-at",str(save)])
        result=subprocess.run(args,capture_output=True,timeout=30)
        require(result.returncode==0 and f"Snapshot resumed at field {start}" in result.stderr.decode(errors="replace"),
                f"Rotation failed at {start} in {scene}. {result.stderr[-200:]}")
    for start in (field,field+10):
        original=current.read_bytes()
        timestamp=current.stat().st_mtime_ns
        advance(False,start,start+10)
        require(previous.read_bytes()==original and previous.stat().st_mtime_ns==timestamp,
                f"Incorrect backup or timestamp in {scene}")
        latest=current.read_bytes()
        require(latest!=original,"Save failed to advance")
        advance(True,start)
        require(current.read_bytes()==latest and previous.read_bytes()==original,"Loading modified a slot")
    current.write_bytes(latest[:-1])
    advance(True,field+10,field+25)
    require(previous.read_bytes()==original,"Damaged file displaced valid backup")
    advance(False,field+25)
    print("PASS. Two overwrites, backup timestamps, direct backup loads and damaged-slot recovery.",flush=True)


def main():
    os.chdir(HOME)
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--ship-save", type=Path)
    p.add_argument("--port-save", type=Path)
    args = p.parse_args()
    root = Path(tempfile.mkdtemp(prefix="checkpoints-",dir="build"))
    print(root,flush=True)
    check(PLAYER,root,1,None,SCRIPT,5020,{n:FRAMES[n] for n in (5020,7400)})
    check_rotation(PLAYER,root,root/"slot-1/state-1.dss",5020)
    if args.ship_save:
        check(PLAYER,root,2,args.ship_save,BATTLE,4750,COMBAT_FRAMES)
    if args.port_save:
        check(PLAYER,root,3,args.port_save,PORT,1970,PORT_FRAMES)


if __name__ == "__main__":
    main()
