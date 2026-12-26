"""Read-only status and approximate CNY accounting. No transcripts, paths or keys."""
import argparse
import json
import time
from datetime import datetime, timezone, timedelta
from pathlib import Path
from contest import LOCAL, PLAN, memory_gib

CHINA=timezone(timedelta(hours=8))


def read(path):
    if not path.is_file():
        return {}
    return json.loads(path.read_text(encoding="utf8"))


def lines(path):
    if not path.is_file():
        return
    with path.open(encoding="utf8") as f:
        for line in f:
            if not line.endswith("\n"):
                break
            yield json.loads(line)


def peak(when):
    dt=datetime.fromtimestamp(when,CHINA)
    return dt.weekday()<5 and (9<=dt.hour<12 or 14<=dt.hour<18)


def cost(log):
    """Estimate at request start. Holidays and requests crossing price boundaries need bill verification."""
    hit=miss=output=peak_count=missing=unclosed=0
    cny=0
    models=set()
    errors=[]
    for item in log:
        u=item.get("usage") or {}
        if item.get("response_model"):
            models.add(item["response_model"])
        if item.get("status")!=200:
            errors.append(item.get("status"))
        unclosed+=int(not item.get("complete",False))
        missing+=int("output_tokens" not in u or "input_tokens" not in u)
        h=u.get("cache_read_input_tokens",0)
        m=u.get("input_tokens",0)+u.get("cache_creation_input_tokens",0)
        o=u.get("output_tokens",0)
        hit+=h
        miss+=m
        output+=o
        factor=2 if peak(item["when"]) else 1
        peak_count+=int(factor==2)
        cny+=factor*(h*0.02+m+o*4)/1e6
    return dict(requests=len(log),peak_requests=peak_count,missing_usage=missing,
                incomplete=unclosed,errors=errors,models=sorted(models),
                cache_hit=hit,uncached=miss,output=output,cny=round(cny,5))


def snapshot(entry,root=LOCAL):
    base=root/"runs"/entry
    private=base/"private"
    sealed=read(base/"sealed"/"record.json")
    rec=sealed or read(private/"progress.json")
    if not rec:
        return dict(entry=entry,state="preparing" if base.exists() else "not_started",effort=PLAN[entry])
    events=list(lines(private/"events.jsonl"))
    log=list(lines(private/"usage.jsonl"))
    now=time.time()
    files=base/"sealed" if sealed else base/"work"
    player=files/"player.cpp"
    n=player.stat().st_size if player.is_file() and not player.is_symlink() else 0
    times=[item.get("end",item["when"]) for item in log[-1:]+events[-1:]]
    start=rec["started"]
    elapsed=(rec.get("updated",now) if sealed else now)-start
    return dict(entry=entry,effort=rec["effort"],state=rec.get("state","active") if sealed or rec.get("state")=="review" else "active",
                start_bjt=datetime.fromtimestamp(start,CHINA).strftime("%H:%M:%S"),
                elapsed_sec=round(elapsed),effective_sec=round(rec["used"],1) if sealed else None,
                last_event_sec=round(now-max(times or [start])) if not sealed else None,
                tools=sum(x["event"]=="tool_result" for x in events),
                free_min_gib=min([x["available_gib"] for x in events]+[rec["free_gib"]]),
                source_bytes=n,notes=(files/"notes.md").is_file(),sealed=bool(sealed),
                changed=rec.get("changed",[]),**cost(log))


def main():
    ap=argparse.ArgumentParser()
    ap.add_argument("--json",action="store_true")
    args=ap.parse_args()
    rows=[snapshot(k) for k in PLAN]
    mem=round(memory_gib(),2)
    bill=sum(x.get("cny",0) for x in rows)
    if args.json:
        print(json.dumps(dict(free_gib=mem,entries=rows,cny=round(bill,5)),ensure_ascii=False))
        return
    for r in rows:
        print(r["entry"],r["effort"],r["state"],end=" ")
        if "elapsed_sec" in r:
            print(f'{r["elapsed_sec"]/60:.1f} min | {r["requests"]} requests | {r["tools"]} tools | '
                  f'{r["source_bytes"]} B | CNY ~{r["cny"]:.3f} | last {r["last_event_sec"]} s | '
                  f'HTTP errors {len(r["errors"])} | incomplete {r["incomplete"]}')
        else:
            print()
    print(f"Available {mem} GiB | total CNY ~{bill:.3f}")


if __name__=="__main__":
    main()
