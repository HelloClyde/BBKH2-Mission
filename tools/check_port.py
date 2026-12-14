"""Replay taps on V3.20 and check observations. Use --logs to check an existing run."""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]
CASES={
    "empty": ["8:240,174", 24, "4"],
    "intro": [
        "120:399,97 142:365,245 9460:437,263 9480:238,140 9510:410,223",
        9550,"60,165,3000,6000,9200,9300,9410"
    ],
    "idle": [
        "120:399,97 142:365,245 181:247,125 355:437,263 375:238,140 401:410,223",
        430,"4,90,165,195,225,249,275,320"
    ],
    "busy": [
        "1200:399,97 1420:365,245 1810:247,125 3550:437,263 3750:238,140 4010:410,223",
        4300,"40,900,1650,1950,2250,2490,2750,3200"
    ],
    "save": [
        "8:399,97 23:365,245 50:247,125 130:336,120 160:437,263 169:238,97 187:400,143 196:84,74 203:370,245 290:330,141 320:437,263 332:238,97 351:400,143 360:84,74 367:370,245 485:437,263 496:230,138 516:410,223",
        526,
        "4,17,125,151,165,182,192,201,315,330,347,356,446,489,513"
    ],
    "field": [
        "8:399,97 23:365,245 50:247,125 130:236,242/100 240:245,240/110 370:272,246/80 553:24,28 623:24,28/49 740:L 835:E 923:437,263 942:237,140 975:408,228",
        1000,
        "4,17,125,305,552,556,565,614,664,675,744,756,841,849,935,958"
    ],
    "touch": [
        "8:399,97 16:101,80 24:223,233 30:50,63 36:103,65 42:404,233 49:137,140 55:138,195 63:365,245 97:241,122 178:43,263 201:350,26 222:70,262 245:376,25 270:98,263 296:405,25 321:380,262 340:372,25 365:437,263 382:240,142 407:414,221",
        430,
        "19,46,60,92,170,192,235,285,330,374,395"
    ],
    "overview": [
        "8:399,97 23:365,245 50:247,125 215:434,44/13 245:461,12 277:455,65 315:461,12 337:420,42 358:417,42 399:462,12 439:437,263 454:238,140 476:410,223",
        500, "57,198,210,222,238,264,305,331,352,385,425,448"
    ]
}

# Swap attack and magic, save, then play the same route with reversed keys.
route,ticks,snap=CASES["field"]
CASES["remap"]=[
    "8:410,186 22:73,155 36:226,87 64:369,245 "+
    " ".join(f"{int(t)+80}:{key}" for t,key in
             (item.split(":") for item in route.replace("740:L 835:E","740:E 835:L").split())),
    ticks+80,"31,44,"+",".join(str(int(t)+80) for t in snap.split(","))]

def check(board, case, lab, logs):
    actions, ticks, snap = CASES[case]
    log = ROOT / "build" / f"final-{board}-{case}.log"
    if not logs:
        with log.open("wb") as stream:
            subprocess.run([sys.executable,"-B","-X","utf8",str(ROOT/"tools/verify.py"),
                            "--lab",str(lab),"--board",str(board),"--actions",actions,
                            "--ticks",str(ticks),"--snap",snap,
                            *(["--empty-data"] if case=="empty" else []),
                            *(["--busy-clock"] if case=="busy" else [])],stdout=stream,
                           stderr=subprocess.STDOUT,check=True)
    raw = log.read_bytes()
    text = raw.decode("utf-16" if raw.startswith(b"\xff\xfe") else "utf-8-sig")
    digest = hashlib.sha256((ROOT/"dist/程序/使命.bda").read_bytes()).hexdigest()
    assert digest in text and "returned 0 ticks" in text, log
    assert " prompt " not in text and "unmapped" not in text, log
    if case=="empty":
        assert "Created B:\\应用\\数据\\使命\\" in text.splitlines() and "world_session_run" not in text,log
        print(board,case,"OK")
        return
    assert "nonzero PCM True" in text,log
    expected=r"Data B:\应用\数据\使命\ MISSION.PAK SMH2.CFG"
    if case=="save":
        expected+=" SMH201.SAV"
    assert expected in text.splitlines(), (log,expected)
    rows = {}
    for row in re.finditer(r"^(\d+) frames \d+ world (\d+) map (\d+) xy \((\d+), (\d+)\) combat \((\d+), (\d+), (\d+)\)", text, re.M):
        tick,world,scene,x,y,mode,skill,error = map(int,row.groups())
        assert not error, (log,tick)
        rows[tick]=(world,scene,x,y,mode,skill)
    metrics=re.search(r"TitlePCM (\d+) load (\d+) unique (\d+) worldFrames (\d+) LCD (\d+) delays (\d+)",text)
    pcm,loaded,distinct,frames,lcd,delays=map(int,metrics.groups())
    assert pcm>0 and distinct>=10 and (delays>0)==(case=="busy"),log
    if case=="intro":
        assert pcm>=22050 and loaded==10 and frames>=45 and lcd>=3,log
        assert rows[3000][:2]==(0,0) and rows[6000][:2]==(0,0),log
        assert all(rows[t][:2]==(1,742) for t in (9300,9410,9460)),log
    elif case in ("idle","busy"):
        divisor=10 if case=="busy" else 1
        assert pcm>=22050 and loaded==10 and frames>=45 and lcd>=3,log
        assert all(rows[t*divisor][:2]==(1,742) for t in (195,225,249,275,320))
        assert rows[195*divisor][2:4]==rows[320*divisor][2:4]
    elif case=="save":
        assert loaded==30 and text.count(" savegame_load ")==2 and text.count(" system_menu_run ")==3,log
        assert rows[290][2:4] != rows[485][2:4]
        for start, restored in [(160,290),(320,485)]:
            assert rows[restored][:2] == (1,742)
            assert max(abs(rows[start][i]-rows[restored][i]) for i in (2,3))<=8
    elif case in ("field","remap"):
        if case=="remap":
            assert "Physical keys 0xa8" in text,log
        for t,action in [(556,1),(664,2),(744,1),(841,2)]:
            if case=="remap":
                t+=80
            assert rows[t][:2]==(1,408) and rows[t][-2:]==(1,action), (t,rows[t])
    elif case=="overview":
        # A held touch on the overview must not send the hero walking.
        for tick in (198,210,222,238,264,305,331,352):
            assert rows[tick][:4]==(1,742,1984,1192), (tick,rows[tick])
        assert rows[385][2:4]!=rows[198][2:4],log
        assert rows[425][:2]==(1,742) and rows[425][2:4]!=rows[198][2:4],log
        assert rows[448][:2]==(0,742) and " system_menu_run " in text,log
        if not logs:
            from PIL import Image
            def crop(tick, box=(378,4,476,69)):
                with Image.open(ROOT/"build"/f"test-{board}"/f"{tick:04d}.png") as image:
                    return image.crop(box).tobytes()
            # The gold frame and location stay steady while rain animates.
            assert crop(198)==crop(210)==crop(264)==crop(331),log
            tab=(436,4,476,26)
            assert crop(222,tab)==crop(238,tab)==crop(305,tab)==crop(352,tab),log
            assert crop(222,tab)!=crop(198,tab),log
            assert crop(425)!=crop(352) and crop(425,tab)==crop(331,tab),log
            grass=(90,50,190,140)
            assert crop(198,grass)!=crop(238,grass),log
    else:
        assert " mission_keyboard " in text and " system_menu_run " in text
        assert all(rows[t][:2]==(0,742) for t in [192,235,285,330,374])
        assert all(rows[t][:2]==(1,742) for t in [178,222,270,321,365])
    print(board,case,"OK")

if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--lab",type=Path,default=Path.cwd())
    parser.add_argument("--logs",action="store_true")
    parser.add_argument("--full-intro",action="store_true",help="Wait for the entire opening story, without skipping")
    args=parser.parse_args()
    for board in (4720,4750):
        for case in CASES:
            if case=="intro" and not args.full_intro:
                continue
            check(board,case,args.lab,args.logs)
