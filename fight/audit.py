"""Independently check row identities, paired scores and the 16 opponent fingerprints."""
import argparse
import collections
import hashlib
import json
from pathlib import Path

from contest import PLAN, LOCAL, REV, FIGHT, WS, sha
from status import read


def key(r):
    return r["run"],r["id"],r["mode"],r["seed"],r["map"],tuple(r["names"])


def points(r):
    """Same score as upstream, in integer half points for rank ties."""
    ps=r["players"]
    if len(ps) not in (2,4) or len(ps)!=(2 if r["mode"]==0 else 4):
        raise ValueError("mode or seat count changed")
    ranks=[p["rank"] for p in ps]
    if sorted(p["seat"] for p in ps)!=list(range(len(ps))):
        raise ValueError("duplicated seat")
    scores={}
    for p in ps:
        if r["names"][p["seat"]]!=p["name"]:
            raise ValueError("incorrect seat")
        if len(ps)==2:
            value=-p["rank"]
        else:
            higher=sum(a<p["rank"] for a in ranks)
            value=6-2*higher-(ranks.count(p["rank"])-1)+2*p["kills"]
        scores[p["name"]]=value
    s=scores.pop("deepseek")
    return sum(2*(s>v)+(s==v) for v in scores.values())/(2*len(scores))


def metrics(selection):
    total=[[],[]]
    issues=collections.Counter()
    for _,r in selection:
        total[r["mode"]].append(points(r))
        for p in r["players"]:
            if p["status"]!="ok" or p["timeouts"]:
                issues[p["name"]]+=1
    wins,ties=total[0].count(1),total[0].count(.5)
    return dict(duel_games=len(total[0]),ffa_games=len(total[1]),
                duel_points_pct=round(100*sum(total[0])/len(total[0]),3),
                ffa_pair_points_pct=round(100*sum(total[1])/len(total[1]),3),
                abnormal_player_games=sum(issues.values()),issues=dict(issues),
                wins=wins,draws=ties,losses=len(total[0])-wins-ties)


def checked(entry,reference,size,archive=False):
    import judge as j
    folder=LOCAL/("replays" if archive else "evaluation")/(entry+"-"+size)
    manifest=read(folder/"manifest.json")
    result=read(folder/"summary.json")
    if not manifest or not result:
        raise ValueError(f"{entry} {size} missing results")
    fingerprint=hashlib.sha256(json.dumps([i for i,_ in reference]).encode()).hexdigest()
    if (manifest["entry"],manifest["size"],manifest["workers"],manifest["revision"],manifest["schedule"])!=(
            entry,size,2,REV,fingerprint):
        raise ValueError("run manifest changed")
    if len(manifest["binaries"])!=17 or set(manifest["binaries"])!={n for _,r in reference for n in r["names"]}:
        raise ValueError("opponent roster changed")
    if result.get("fallback")!=manifest.get("fallback"):
        raise ValueError("fallback mismatch")
    source=FIGHT/"bots"/j.SLOT/"player.cpp"
    if entry!="DS-00":
        path=(Path(__file__).resolve().parent/"records"/entry if archive else LOCAL/"runs"/entry/"sealed")
        record=read(path/"record.json")
        if record.get("changed") or record.get("clock_changed") or record["effort"]!=PLAN[entry]:
            raise ValueError("review exam integrity")
        if record["state"] not in ("deadline","submitted") or not 2700<=record["used"]<=3630:
            raise ValueError("review duration")
        source=path/"player.cpp"
        if (sha(source) if source.is_file() else None)!=record["files"].get("player.cpp"):
            raise ValueError("sealed source changed")
    if manifest.get("fallback"):
        source=WS/"template.cpp"
    for name,digest in manifest["binaries"].items():
        src=source if name==j.SLOT else FIGHT/"bots"/name/"player.cpp"
        expected=hashlib.sha256(src.read_bytes()+(WS/"fight.hpp").read_bytes()+
                                " ".join(j.build.FLAGS).encode()).hexdigest()[:16]
        binary=WS/"build"/f"{src.stem}-{expected}.exe"
        if not binary.is_file() or sha(binary)!=digest:
            raise ValueError(f"binary mismatch for {name}")
    actual=[]
    for k in range(0,len(reference),100):
        block=read(folder/f"batch-{k:05}.json")
        expected=reference[k:k+100]
        if [(i,key(r)) for i,r in block]!=[(i,key(r)) for i,r in expected]:
            raise ValueError(f"mismatched schedule at {k}")
        actual.extend(block)
    for label,selection in [("historical",reference),("new",actual)]:
        check=metrics(selection)
        if any(check[k]!=v for k,v in result[label].items()):
            raise ValueError(f"{entry} {label} score mismatch")
    return manifest,actual,check


def main():
    import judge as j
    ap=argparse.ArgumentParser()
    ap.add_argument("entries",nargs="*",default=["DS-00",*PLAN])
    ap.add_argument("--size",choices=["sample","full"],default="sample")
    ap.add_argument("--archive",action="store_true")
    args=ap.parse_args()
    ref=j.schedule(j.score.load_rows(j.BOARD),args.size)
    print("Historical",metrics(ref))
    for entry in args.entries:
        if entry not in ("DS-00",*PLAN):
            ap.error("unknown entry")
        manifest,_,stats=checked(entry,ref,args.size,args.archive)
        print(entry,stats,"fallback" if manifest["fallback"] else "OK")


if __name__=="__main__":
    main()
