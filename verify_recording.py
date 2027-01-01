"""Exercise the in-game MP4 recorder on a private player, using FFmpeg only for verification."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import compile_pc
from verify import HOME, require


def check_movie(file):
    result=subprocess.check_output(["ffprobe","-v","error","-show_streams","-of","json",file])
    streams=json.loads(result)["streams"]
    video,=[s for s in streams if s["codec_type"]=="video"]
    audio,=[s for s in streams if s["codec_type"]=="audio"]
    frames=int(video["nb_frames"])
    seconds=frames*1001/60000
    require((video["codec_name"],video["width"],video["height"])==("h264",1920,1080),str(video))
    require(audio["codec_name"]=="aac" and audio["channels"]==2 and int(audio["sample_rate"])==44100,str(audio))
    require(abs(float(video["duration"])-seconds)<.002 and abs(float(audio["duration"])-seconds)<.06,
            f"Audio and picture lengths disagree in {file}")
    subprocess.run(["ffmpeg","-nostdin","-v","error","-xerror","-i",file,"-f","null","NUL"],check=True)
    print(f"PASS. {file.name}  {frames} frames, {seconds:.3f} s, stereo AAC.",flush=True)
    return frames


def run(player,root,state=None,script=None,software=False,effects=False):
    out=root/"capture"
    out.mkdir()
    args=[player,"--out",out,"--vblanks","1000000","--wav",out/"reference.wav"]
    if state:
        shutil.copyfile(state,out/"state-1.dss")
        args.extend(["--restore-slot","1"])
    if script:
        args.extend(["--input",script])
    (out/"settings.ini").write_text("[Game]\npause_inactive=0\n[Video]\nfullscreen=0\naspect=5\nvsync=0\n"
        f"[Audio]\nrecording_audio={int(effects)}\n[Saves]\npause_on_load={int(effects and bool(state))}\n")
    env=dict(os.environ,DS_TEST_WINDOW="1",SDL_AUDIO_DRIVER="dummy",DS_TEST_RECORD="0" if state else "120",DS_PACED="1")
    if state:
        env["DS_TEST_RECORD_LOAD"]="1"
    if software:
        env.update(SDL_RENDER_DRIVER="software",SDL_VIDEO_DRIVER="dummy")
    log=out/"test.log"
    with log.open("wb") as output:
        rc=subprocess.run(args,env=env,stdout=output,stderr=output,timeout=45,creationflags=subprocess.CREATE_NO_WINDOW)
    text=log.read_text(errors="replace")
    print("\n".join(line for line in text.splitlines() if "Recording" in line or "Capture test" in line),flush=True)
    require(rc.returncode==0 and "4 paused redraws" in text and "stopped (Quit game)" in text,f"Recording failed. See {log}")
    files=list((out/"Recordings").glob("*.mp4"))
    expected=[30,40,60,240] if state else [40,60,240]
    require(sorted(check_movie(f) for f in files)==expected,f"Lost or extra fields. See {out}")
    if state:
        require((out/"state-1.dss").read_bytes()==state.read_bytes(),"Source state changed")


def main():
    os.chdir(HOME)
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--state",type=Path,help="Optional existing state to copy for a gameplay test")
    parser.add_argument("--input",help="Optional game input sequence")
    parser.add_argument("--software",action="store_true",help="Check the SDL fallback on a dummy display")
    parser.add_argument("--effects",action="store_true",help="Record effects only. A supplied state starts paused for F8.")
    options=parser.parse_args()
    require(shutil.which("ffmpeg") and shutil.which("ffprobe"),"Verification requires ffmpeg and ffprobe")
    root=Path(tempfile.mkdtemp(prefix="recording-",dir="build"))
    print(root,flush=True)
    compile_pc.PC=root/"player"
    compile_pc.build(gpu_test=True)
    shutil.copyfile("PC/disc.txt",compile_pc.PC/"disc.txt")
    run(compile_pc.PC/"DarkSavior.exe",root,options.state,options.input,options.software,options.effects)


if __name__=="__main__":
    main()
