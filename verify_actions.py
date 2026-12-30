"""Check the Modern Layout against Saturn inputs using private US saves."""
from pathlib import Path
import argparse
import hashlib
import os
import shutil
import subprocess
import tempfile

from verify import HOME, PLAYER, require
from verify_checkpoints import LOAD, BATTLE, COMBAT_FRAMES, remaining_inputs


def modern_route():
    # Attack at the foot of the stairs, jump the crates, open the notebook
    # and use the key. Only the combat presses after READY are attacks.
    actions = []
    for event in BATTLE.split(","):
        if not event:
            continue
        field,buttons = event.split(":")
        attack = int(field)==1620 or int(field)>4750
        bindings = {"A":"PAD_X" if attack else "PAD_A", "B":"PAD_A", "X":"PAD_Y"}
        actual = "+".join(bindings.get(b,b) for b in buttons.split("+"))
        actions.append(f"{field}:{actual}")
    return ",".join(actions)


def dialogue(run,root):
    # Compare wrapped rows with the same text left to finish by itself.
    talk="3010:PAD_A,3023:"
    natural=run("plain",talk,[3052,3180],start="crew")
    for key in ("PAD_X","Y"):
        tap=run("tap-"+key,talk+f",3046:{key},3047:",[3052,3110,3180],start="crew")
        require(natural[3052]!=natural[3180] and set(tap.values())=={natural[3180]},
                f"{key} did not fill the current box and stay there")

    # Jack's healing offer automatically brings up Yes/No. Check the
    # visible cursor, move it to No and leave it there until Talk.
    run("offer",LOAD+"1540:PAD_Y,1550:,1600:PAD_A,1610:,1695:PAD_A,1705:",[1712],1712)
    prompt=run("wait","1712:",[1726,1810],start="offer")
    require(prompt=={1726:"1d4bf86f38dae66c",1810:"a80e30f42a7b00a7"},"Talk or prompt changed")
    fields=[1726,1810,1840,1890,1920,1990]
    press="1720:PAD_X,1732:,1820:RIGHT,1834:,1910:PAD_A,1920:"
    mash=press.replace("1834:,","1834:,1840:PAD_X,1856:,1860:PAD_X,1880:,")
    held="1720:PAD_X,1820:RIGHT+PAD_X,1834:PAD_X,1910:PAD_A+PAD_X,1920:PAD_X"
    expected=run("select",press,fields,1900,"offer")
    require(expected[1726]==expected[1810]==prompt[1810] and
            expected[1840]==expected[1890]=="7c086c0cbb38d4f6" and
            expected[1990]=="5388089eee61accf","Jack's offer or deliberate No changed")
    require(run("repeat",mash,fields,1900,"offer")==expected and
            (root/"repeat/state-1.dss").read_bytes()==(root/"select/state-1.dss").read_bytes(),
            "Repeated Attack changed the choice or machine state")
    require(run("hold",held,fields,1810,"offer")==expected,"Held Attack affected the choice or reply")
    later=[n for n in fields if n>1810]
    require(run("restore",remaining_inputs(held,1810),later,start="hold")=={n:expected[n] for n in later},
            "Held reveal leaked through a load")
    print("PASS. Wrapped text, single-field taps, Jack's Yes/No, repeated input and held restore.",flush=True)

    # The captain pauses *within* a script message. Stop at the first
    # arrow even when held, and only reveal the next part on a fresh press.
    run("cabin",remaining_inputs(BATTLE,2790),[3600],3600,"crates")
    first=run("captain","3614:LEFT,3729:",[3708,3990],start="cabin")
    hold="3614:LEFT,3690:LEFT+PAD_X,3729:PAD_X,3960:PAD_X+PAD_A,3968:PAD_X"
    two="3614:LEFT,3690:LEFT+PAD_X,3696:LEFT,3729:,3960:PAD_A,3968:,4000:PAD_X,4005:"
    fields=[3708,3760,3840,3910,3990,4010]
    a=run("pause",hold,fields,start="cabin")
    b=run("second",two,fields,start="cabin")
    require(first[3708]!=first[3990] and all(a[n]==b[n]==first[3990] for n in fields[:4]) and
            a[3990]==b[3990]!=first[3990] and a[4010]!=b[4010],"Attack crossed a page break")
    entry=remaining_inputs(BATTLE,3600).split("4407:")[0]
    hold=entry+"4407:PAD_X,4436:PAD_X+PAD_A,4444:PAD_X,4473:PAD_X+PAD_A,4481:PAD_X,4780:"
    tap=entry+"4407:PAD_X,4418:,4436:PAD_A,4444:,4473:PAD_A,4481:"
    shots=[4750,4760,4770,4790,4830]
    require(run("combat-hold",hold,shots,4820,"cabin")==run("combat-tap",tap,shots,4820,"cabin") and
            (root/"combat-hold/state-1.dss").read_bytes()==(root/"combat-tap/state-1.dss").read_bytes(),
            "Held reveal became a combat action")
    print("PASS. Captain's page boundary and held Attack through combat entry.",flush=True)


def bios_combat(run,root,state):
    # The same pre-Bios snapshot as verify_gpu --dma-state. Play through
    # the encounter using only controller inputs, including the lost round.
    seed=root/"swamp"
    seed.mkdir()
    shutil.copyfile(state,seed/"state-1.dss")
    approach="76850:PAD_A,76856:,76878:PAD_A,76884:,"
    # In combat Modern Talk is Saturn B. Compare in the air, during
    # another jump, and back on the ground after letting go.
    jumps={77225:"7f72451f139857cb",77325:"c9c976e0c66595a9",77400:"47833ff06b363ba5"}
    for button in ("B","PAD_A"):
        shots=run("jump-"+button,approach+f"77135:{button},77320:",jumps,start="swamp")
        require(shots==jumps,f"Held jump or release changed for {button}")
    print("PASS. Held Jump and release match Saturn B.",flush=True)

    attacks="77100:A,77108:,77137:A,77145:,"+",".join(
        f"{n}:A,{n+8}:" for n in range(77165,83809,22))
    # Hold through two hits to charge. Release and tap while Bios is down.
    attacks+=",83809:A,84022:,84030:A,84170:,84180:A,84190:"
    frames={83890:"851b3964da4d26e4",  # Capture Chance, still charging
            84169:"5848adeb6ff16ab2",  # full meter, enemy down
            84300:"d541aed781b53889",  # CAPTURED
            84650:"f6d6f37d9b7e8db8"}  # 50-point capture bonus
    for name,button in (("saturn-capture","A"),("modern-capture","PAD_X")):
        shots=run(name,approach+attacks.replace(":A",":"+button),frames,84650,"swamp")
        require(shots==frames,f"Bios capture or result changed for {button}. See {root/name}")
    require((root/"saturn-capture/state-1.dss").read_bytes()==(root/"modern-capture/state-1.dss").read_bytes(),
            "Capture result differs between Saturn A and Modern Attack")
    print("PASS. Bios captured with both layouts. Bonus and complete result state match.",flush=True)


def verify(player,ship=None,dma_state=None):
    root=Path(tempfile.mkdtemp(prefix="actions-",dir="build"))
    print(root,flush=True)

    def run(name,script,shots,save=0,start=None):
        d=root/name
        d.mkdir()
        args=[player,"--headless","--out",d,"--input",script,
              "--shot",",".join(map(str,shots)),"--vblanks",str(max(shots)+3)]
        if start:
            shutil.copyfile(root/start/"state-1.dss",d/"state-1.dss")
            args.extend(["--restore-slot","1"])
        else:
            shutil.copyfile(ship,d/"backup.bin")
            args.extend(["--initial-clock","1801000000"])
        if save:
            args.extend(["--checkpoint-at",str(save)])
        with (d/"test.log").open("wb") as f:
            subprocess.run(args,check=True,timeout=120,stdout=f,stderr=f)
        return {n:hashlib.sha256((d/f"shot-{n}.png").read_bytes()).hexdigest()[:16] for n in shots}

    if dma_state:
        bios_combat(run,root,dma_state)
    if not ship:
        return

    # The same pickup must be reachable with X while stationary or walking.
    # A must still jump here, even with no direction on the stick.
    run("crates",BATTLE.split("2794:")[0],[2790],2790)
    for key,reference,expected in (("PAD_X","A","0826eb8beddf498b"),("PAD_A","B","2144c93b0c206f0c"),
            ("RIGHT+PAD_X","RIGHT+A","0826eb8beddf498b"),("RIGHT+PAD_A","RIGHT+B","61cc43107eb0d48e")):
        press=f"2794:{key},2807:"
        baseline=run("original-"+key,f"2794:{reference},2807:",[2810,2850,2910],start="crates")
        actual=run(key,press,list(baseline),2802,"crates")
        require(actual==baseline and actual[2850]==expected,f"Crate action changed for {key}")
        restored=run("held-crates-"+key,remaining_inputs(press,2802),list(actual),start=key)
        require(restored==actual,f"Held pickup or jump changed after loading {key}")
    print("PASS. X picks up and A jumps, standing still, moving and after a mid-press save.",flush=True)

    approach=BATTLE.split("2933:")[0]+"2925:,2935:UP,3001:"
    run("crew",approach,[3008],3008)
    for key,expected in (("PAD_A","5be83f90adf612f8"),("PAD_X","89a85d29c9927b7f")):
        # Also save in the middle of the physical press, after it was
        # classified. A fresh process must preserve the choice.
        press=f"3010:{key},3023:"
        live=run("crew-"+key,press,[3024,3032,3070],3016,"crew")
        require(live[3024]==expected,f"Wrong action by crew for {key}")
        restored=run("held-"+key,remaining_inputs(press,3016),list(live),start="crew-"+key)
        require(restored==live,"Held action changed across a save")
    print("PASS. Talk and slash from the same location, including mid-press loads.",flush=True)
    dialogue(run,root)

    route=run("route",modern_route(),[3370,3520,3630,4750,10800,11500])
    require(route[3520]=="795e48c8111df785" and route[4750]==COMBAT_FRAMES[4750] and
            route[11500]=="d55e9023ac485381",f"Notebook, key or combat changed. See {root}")
    print("PASS. Notebook, cabin key, F-Bilan and dialogue after the fight.",flush=True)

    run("ready",BATTLE,[4750],4750)
    # End the attack comparison on the US results screen, before P004
    # owns the attack button for the next conversation.
    victory=10270
    shots=[*range(4750,victory+1,80)]
    attack=remaining_inputs(BATTLE,4750)
    normal=run("saturn",attack,shots,victory,"ready")
    pad=run("modern",attack.replace(":A",":PAD_X"),shots,victory,"ready")
    require(normal==pad and pad[victory]==COMBAT_FRAMES[victory],"F-Bilan attack changed")
    require((root/"saturn/state-1.dss").read_bytes()==(root/"modern/state-1.dss").read_bytes(),
            "Victory state changed from identical combat entry")
    print(f"PASS. All {len(shots)} combat frames and the complete victory state match.",flush=True)


if __name__=="__main__":
    os.chdir(HOME)
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ship-save",type=Path,help="Seabandits save for dialogue, items and F-Bilan")
    parser.add_argument("--dma-state",type=Path,help="US field 76585 snapshot for the Bios capture")
    args=parser.parse_args()
    if not args.ship_save and not args.dma_state:
        parser.error("Provide --ship-save, --dma-state or both")
    verify(PLAYER,args.ship_save,args.dma_state)
