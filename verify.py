"""Replay the opening from a fresh save, then launch again to check backup reads."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile

HOME = Path(__file__).resolve().parent
PLAYER = HOME / "PC/DarkSavior.exe"
MENU = "1810:START,1820:,2050:A,2060:,2200:A,2210:,2460:START,2470:,2770:A,2780:"
PROLOGUE = MENU + ",3020:A,3030:,3250:A,3260:,3480:A,3490:,3870:START,3880:"
DIALOGUE = ",".join(f"{i}:A,{i+9}:" for i in range(4160, 10500, 32))
WALK = "10530:RIGHT,10630:,10680:DOWN,10780:,10830:LEFT,10940:,11010:UP,11130:,11200:DOWN+LEFT,11400:"
SCRIPT = ",".join((PROLOGUE, DIALOGUE, WALK))
SHORT_DIALOGUE = ",".join(f"{i}:A,{i+9}:" for i in range(4160, 7050, 32))
SHIP = ",".join((PROLOGUE, SHORT_DIALOGUE,
    "7110:UP+LEFT,7380:,7390:A,7400:,7480:DOWN+RIGHT,7680:,7750:UP,7910:LEFT",
    "8040:DOWN,8120:LEFT,8150:LEFT+B,8210:LEFT,8370:,8400:A,8410:"))
SOUND_TEST = ("1810:START,1820:,1980:DOWN,1995:,2050:A,2060:,2400:START,2410:,2670:RIGHT,2680:,"
              "2710:START,2720:,3050:LEFT,3060:,3080:LEFT,3090:,3120:START,3130:,3600:B,3610:")

# US disc regression baselines from a visually checked run on Windows x64. These
# identify our rendered PNGs, not an assertion of original hardware parity.
FRAMES = {
    120: "c4c494bf52146f9a",   # interlaced logo
    2040: "cfb5438e81d5b157",  # title, START and SOUND TEST
    2420: "20c6b6720b3b6419",  # backup menu
    5020: "0ff846b77caca1ed",  # dialogue
    7400: "ac4f3bb2d80955cb",  # alarm before the timer starts
    10500: "da1cb01ce962fcc8", # cabin before input
    10780: "b2040cb9bf0f1bb2", # next cabin
    11400: "ff52d152b7850044", # movement
}
SHIP_FRAMES = {
    7400: "d523c297014e52d7", 7620: "a2cdd750911dddc1", 7740: "e9d1645d90a58dc4",
    7900: "3927650622b43f1b", 8065: "803b0668627d5d6e", 8140: "61b71fa6d9aeac5e",
    8415: "3e38e0ba32f00f7c",
}
DEMO_FRAMES = {
    3000: "3288a33598d64881", 4000: "7ed9f8c9bedf5ef3", 5000: "694e5c7a5bf25bbe",
    6300: "ef4b4f203e5579b7", 7600: "0965be7d285d6fdf", 9350: "e2f0d02b9beeefb0",
}


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def play(image, out, limit, shots, inputs, name):
    out.mkdir(exist_ok=True)
    cmd = [PLAYER, "--cue", image, "--headless", "--out", out,
           "--vblanks", str(limit), "--shot", ",".join(map(str, shots))]
    if inputs:
        cmd.extend(["--input", inputs])
    log = out / f"{name}.log"
    with log.open("wb") as dest:
        p = subprocess.run(cmd, stderr=dest, stdout=dest, timeout=180)
    body = log.read_text(errors="replace")
    require(p.returncode == 0 and f"after {limit} VBlanks" in body, f"Run incomplete. See {log}")
    require("FATAL" not in body and "fallback " not in body, f"Untranslated call or failure. See {log}")
    if shots is FRAMES or shots is DEMO_FRAMES:
        check_jack(out / ("shot-5020.png" if shots is FRAMES else "shot-4000.png"), shots is DEMO_FRAMES)
    if isinstance(shots, dict):
        for n, expected in shots.items():
            actual = hashlib.sha256((out / f"shot-{n}.png").read_bytes()).hexdigest()[:16]
            require(actual == expected, f"Frame {n} changed at {out}, got {actual}. Inspect it.")
    return body


def check_jack(path, demo=False):
    import zlib
    # The native PNG writer stores RGB rows with filter zero in one IDAT.
    data = path.read_bytes()
    pitch = 3 * int.from_bytes(data[16:20], "big") + 1
    pixels = zlib.decompress(data[data.index(b"IDAT") + 4:])
    # The blue body must be continuous across the wing and tail here.
    counts = []
    x, y0 = (235, 48) if demo else (200, 62)
    for y in range(y0, y0+8):
        start = y * pitch + 1 + 3 * x
        counts.append(sum(b > r + 35 and b > g + 8 for r, g, b in
                          zip(pixels[start:start+36:3], pixels[start+1:start+36:3], pixels[start+2:start+36:3])))
    require(min(counts) >= 3, f"Missing rows on Jack at {path}, blue pixels per row {counts}")


def check_movie_skip(image, out, full):
    # Exercise the opening movie skip on the US boot program. The hook
    # should honour even a one-field tap during the open movie transfer.
    cases = [(257, 14)]
    if full:
        cases += [(n, 1) for n in range(254, 260)]
    for press, duration in cases:
        inputs = (f"{press}:START,{press + duration}:,650:START,660:,810:A,820:,"
                  "980:A,990:,1270:START,1280:")
        folder = out / f"skip-{press}-{duration}"
        body = play(image, folder, 1360, {800: FRAMES[2040], 1170: "d6d7a6f09ba821e8"},
                    inputs, "skip")
        require("overlay 1: P506" in body and "BUP: wrote DARKSAVE_01" in body,
                f"Opening skip did not reach the backup screen. See {folder}")
    print(f"PASS. Reached Start and the save menu in {len(cases)} of {len(cases)} opening skip tests.", flush=True)


def check_file_erase(image, root, empty):
    # The US game keeps three files in a single BUP record. Give each a
    # distinct play time in a private copy of the game's own empty bank.
    bank = bytearray(empty)
    require(len(bank)==2016 and bank[0x44:0x47]==bytes(3), "Expected an empty US file bank")
    bank[0x44:0x48] = bytes([1,1,1,2])
    slots = [slice(0x120+i*0x240,0x120+(i+1)*0x240) for i in range(3)]
    for i,slot in enumerate(slots):
        bank[slot.start+0x1be] = i+1
    bank[32:36] = sum(bank[36:]).to_bytes(4,"big")
    start = "257:START,271:,650:START,660:,810:A,820:"
    choose = start + ",1240:DOWN,1251:,1300:A,1310:"
    confirm = ",1410:A,1435:"
    folder = root/"erase"
    folder.mkdir()
    save = folder/"backup.bin"
    save.write_bytes(bank)
    play(image,folder,1510,[1450],choose+confirm+",1470:A,1482:","no")
    require(save.read_bytes()==bank, "Default No unexpectedly changed a save")
    # Selecting the current file directly and navigating to another file
    # have different timing. A held confirm must never also select No.
    for index,moves in [(2,""),(1,",1360:UP,1370:"),(0,",1340:UP,1350:,1380:UP,1390:")]:
        save.write_bytes(bank)
        keys = choose + moves + confirm + ",1470:UP,1482:,1530:A,1542:"
        play(image,folder,1590,[1450,1500,1580],keys,f"yes-{index+1}")
        erased = save.read_bytes()
        expected = bytes(i!=index for i in range(3))
        require(erased[0x44:0x47]==expected, f"Erase did not clear only file {index+1}")
        require(all(erased[s]==bank[s] for i,s in enumerate(slots) if i!=index),
                "Erase changed a neighbouring file")
    body = play(image,folder,1210,[1190],start,"reopen")
    require("BUP: read DARKSAVE_01" in body and "BUP: wrote" not in body and save.read_bytes()==erased,
            "Erased file bank did not survive restart")
    print("PASS. Erase defaults to No, deletes only the selected file on Yes and survives restart.",flush=True)


def extended(image, out, save):
    play(image, out / "ship", 8520, SHIP_FRAMES, SHIP, "ship")
    print("PASS. Cabin, corridor, cargo bay and movement.", flush=True)
    sound_log = play(image, out / "sound-test", 4300, [2510, 3320, 4220], SOUND_TEST, "menu")
    require("overlay 1: P439" in sound_log, "Sound test menu not reached.")
    print("PASS. Sound test entered and exited.", flush=True)
    demo = play(image, out / "attract", 24000, DEMO_FRAMES, "", "demo")
    require(demo.count(": BOOT at 06010000 (r4 ") == 3, "Demo failed to return to the title loop.")
    print("PASS. Three demo loops completed.", flush=True)
    for length in (10, 2000):
        short = out / f"damaged-{length}"
        short.mkdir()
        data = save.read_bytes()[:length]
        backup = short / "backup.bin"
        backup.write_bytes(data)
        p = subprocess.run([PLAYER, "--headless", "--cue", image, "--out", short, "--vblanks", "2450",
                            "--input", MENU], capture_output=True, timeout=60)
        require(p.returncode == 1 and b"backup.bin" in p.stderr and data == backup.read_bytes(),
                "Did not protect the test backup.")
    print("PASS. Bad backup header and partial record both left untouched.", flush=True)


def verify(image, full=False):
    root = Path("build")
    root.mkdir(exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="check-", dir=root))
    print(f"Test saves, log and pictures go to {out}", flush=True)
    # Reject a short image and a CUE referring to a missing file before boot.
    broken = out / "truncated.iso"
    broken.write_bytes(bytes(2048))
    missing = out / "missing.cue"
    missing.write_text('FILE "absent.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n')
    for bad in [broken, missing]:
        result = subprocess.run([PLAYER, "--check", bad], capture_output=True, timeout=10)
        require(result.returncode == 2, f"Unexpected status with {bad.name}")
    check_movie_skip(image, out, full)
    log = play(image, out, 11500, FRAMES, SCRIPT, "play")
    elapsed = re.search(r"after 11500 VBlanks, ([0-9.]+) s", log)
    require(elapsed and abs(float(elapsed[1])-11500*0.01668335)<0.017,
            "US runtime is not running at NTSC timing")
    for marker in ("program start 1: P001", "program start 2: P002", "overlay 1: P506",
                   "overlay 2: P442", "BUP: wrote DARKSAVE_01"):
        require(marker in log, f"Missing {marker} in {out}")
    sound = re.search(r"sound: \d+ samples, (\d+) not silent", log)
    require(sound and int(sound[1]) > 1000000, "Sound output missing")
    save = out / "backup.bin"
    require(save.read_bytes().startswith(b"DARKSAVE_01") and save.stat().st_size == 2016,
            "Missing or unexpected backup record")
    original = save.read_bytes()
    reload = play(image, out, 2600, [2550], MENU, "reload")
    require("BUP: read DARKSAVE_01" in reload and "BUP: wrote" not in reload,
            "The next process did not read back the backup record cleanly.")
    require(original == save.read_bytes(), "Backup changed during readback.")
    check_file_erase(image,out,original)
    print(f"PASS. Rejected bad inputs. All {len(FRAMES)} frames matched, audio active, "
          "two rooms, no SH-2 fallback, save file reopened.", flush=True)
    if full:
        extended(image, out, save)
    return out


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", nargs="?", type=Path)
    parser.add_argument("--full", action="store_true", help="Add cargo bay, sound test, demo and bad saves")
    args = parser.parse_args()
    image = args.image or Path((HOME / "PC/disc.txt").read_text(encoding="utf-8").strip())
    # GetFinalPathNameByHandle can be denied on otherwise readable Windows
    # volumes. Preserve the user's path and check the actual file instead.
    image = image.absolute()
    if not image.is_file():
        parser.error(f"Disc image not found at {image}")
    os.chdir(HOME)
    verify(image, args.full)
