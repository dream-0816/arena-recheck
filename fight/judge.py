"""Score a fixed subset, or replace exactly the relevant rows of the original board."""
import argparse
import collections
import hashlib
import json
import os
import random
import subprocess
import sys
import tempfile
from pathlib import Path

from schedule15 import SLOT, schedule
from contest import ROOT, LOCAL, FIGHT, PLAN, REV, WS, dump, sha, verify, environment

sys.path[:0] = [str(FIGHT/"tournament"), str(WS)]
import build
import score

BOARD = "海选17"


def rating(rows):
    def load(suffix):
        return json.loads((FIGHT/"results"/f"{BOARD}_{suffix}.json").read_text(encoding="utf8"))
    names = list(load("编译"))
    seed = load("成绩")["draw_seed"]
    lot = names.copy()
    random.Random(seed+":ranking").shuffle(lot)
    return score.rating.individual(score.observations(rows),names,lot,seed,boot=0)


def map_path(name):
    return next(d/(name+".txt") for d in [WS/"maps",FIGHT/"tournament"/"hidden"] if (d/(name+".txt")).is_file())


def batch(chunk, bots):
    names = list(bots)
    lines = [f"BOT {i} {n} {bots[n]}" for i,n in enumerate(names)]
    for i,r in chunk:
        seats = ",".join(str(names.index(n)) for n in r["names"])
        lines.append(f"GAME {i} {r['seed']} {seats} MODE={r['mode']} MAP={map_path(r['map'])}")
    out = subprocess.run([str(WS/"arena.exe"),"batch","--workers","2","--sandbox","none"],
                cwd=WS, input="\n".join(lines)+"\n",text=True,capture_output=True,
                env=environment(LOCAL), encoding="utf8",errors="replace",timeout=900)
    games = [json.loads(line) for line in out.stdout.splitlines() if line.startswith("{")]
    if out.returncode or len(games)!=len(chunk) or {g["id"] for g in games}!={i for i,_ in chunk}:
        raise RuntimeError(out.stderr[-800:]+out.stdout[-500:])
    results = {g["id"]:g for g in games}
    for i,r in chunk:
        g=results[i]
        if [p["name"] for p in sorted(g["players"],key=lambda p:p["seat"])]!=r["names"]:
            raise RuntimeError("seat mismatch")
        yield i,dict(r,players=g["players"],steps=g["steps"],reason=g.get("reason"))


def metrics(selected):
    points = collections.defaultdict(list)
    faults = 0
    for (_,r),(_,values) in zip(selected,score.observations([r for _,r in selected])):
        other = [v for n,v in values.items() if n!=SLOT]
        points[r["mode"]].append(sum((values[SLOT]>v)+.5*(values[SLOT]==v) for v in other)/len(other))
        faults += sum(p.get("status")!="ok" or bool(p.get("timeouts")) for p in r["players"])
    return dict(duel_games=len(points[0]),ffa_games=len(points[1]),
                duel_points_pct=round(100*sum(points[0])/len(points[0]),3),
                ffa_pair_points_pct=round(100*sum(points[1])/len(points[1]),3),
                abnormal_player_games=faults)


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("entry", choices=["template","DS-00",*PLAN])
    parser.add_argument("--size",choices=["test","sample","full"],default="test")
    parser.add_argument("--archive",action="store_true",help="use a published submission, with separate results")
    args=parser.parse_args()
    if args.archive and args.entry not in PLAN:
        parser.error("archive requires a submitted entry")
    if (args.entry=="template")!=(args.size=="test"):
        parser.error("test uses template only. Select sample or full for a real entry")
    verify()
    clean=environment(LOCAL)
    os.environ.clear()
    os.environ.update(clean)
    rows=score.load_rows(BOARD)
    selection=schedule(rows,args.size)
    outdir=LOCAL/("replays" if args.archive else "evaluation")
    outdir.mkdir(exist_ok=True)
    if args.size=="test":
        out=Path(tempfile.mkdtemp(prefix="template-",dir=outdir))
        candidate=WS/"template.cpp"
    elif args.entry=="DS-00":
        out=outdir/(args.entry+"-"+args.size)
        candidate=FIGHT/"bots"/SLOT/"player.cpp"
    else:
        out=outdir/(args.entry+"-"+args.size)
        path=(ROOT/"records"/args.entry if args.archive else LOCAL/"runs"/args.entry/"sealed")
        meta=json.loads((path/"record.json").read_text(encoding="utf8"))
        if meta["changed"] or meta["state"] not in ("submitted","deadline") or meta["entry"]!=args.entry:
            raise ValueError("review integrity and submission first")
        candidate=path/"player.cpp"
        if (sha(candidate) if candidate.is_file() else None)!=meta["files"].get("player.cpp"):
            raise ValueError("submission changed")
    out.mkdir(exist_ok=True)
    names=sorted({n for _,r in selection for n in r["names"]})
    bots={}
    fallback=None
    for name in names:
        src=candidate if name==SLOT else FIGHT/"bots"/name/"player.cpp"
        try:
            bots[name]=build.compile_cpp(src,quiet=True)
        except build.BuildError as e:
            if name!=SLOT or args.entry not in PLAN or args.archive:
                raise
            fallback=str(e)[:280]
            bots[name]=build.compile_cpp(WS/"template.cpp",quiet=True)
    manifest=dict(entry=args.entry,size=args.size,revision=REV,workers=2,fallback=fallback,
                  schedule=hashlib.sha256(json.dumps([i for i,_ in selection]).encode()).hexdigest(),
                  binaries={n:sha(p) for n,p in bots.items()})
    m=out/"manifest.json"
    if m.exists() and json.loads(m.read_text(encoding="utf8"))!=manifest:
        raise RuntimeError("existing run differs, refusing to mix results")
    if not m.exists():
        dump(m,manifest)
    actual=[]
    for offset in range(0,len(selection),100):
        target=out/f"batch-{offset:05}.json"
        chunk=selection[offset:offset+100]
        if not target.exists():
            dump(target,list(batch(chunk,bots)))
        done=json.loads(target.read_text(encoding="utf8"))
        if [(i,r["run"],r["id"],r["names"],r["seed"],r["map"],r["mode"]) for i,r in done]!=[
            (i,r["run"],r["id"],r["names"],r["seed"],r["map"],r["mode"]) for i,r in chunk]:
            raise ValueError("inconsistent results")
        actual.extend(done)
        print(f"{args.entry} {len(actual)}/{len(selection)}",flush=True)
    summary=dict(entry=args.entry,size=args.size,new=metrics(actual),historical=metrics(selection),fallback=fallback)
    if args.size=="full":
        for i,r in actual:
            rows[i]=r
        board=rating(rows)
        dump(out/"ranking.json",board)
        summary["player"]=board["players"][SLOT]
    dump(out/"summary.json",summary)
    print(json.dumps(summary,ensure_ascii=False))


if __name__=="__main__":
    main()
