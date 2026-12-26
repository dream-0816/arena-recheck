"""Offline verification of the archived experiment. Does not compile or run contestants."""
import argparse
import collections
import gzip
import hashlib
import itertools
import json
import lzma
import math
from datetime import datetime, timedelta, timezone
from pathlib import Path
import random
import sys

import audit
from contest import PLAN, REV, ROOT, sha
from schedule15 import SLOT, schedule
from status import cost

DATA = ROOT / "records"
REF = DATA / "reference"
KEYS = ("run", "id", "mode", "map", "seed", "names")
sys.path.insert(0, str(REF))
import rating  # the upstream pure-Python implementation, distributed with its MIT license


def require(ok, what):
    if not ok:
        raise ValueError(what)


def read(path):
    return json.loads(path.read_bytes())


def hashes():
    lines = (ROOT / "SHA256SUMS").read_text(encoding="utf8").splitlines()
    seen = set()
    for row in lines:
        expected, name = row.split("  ", 1)
        path = (ROOT / name).resolve()
        require(path.is_relative_to(ROOT) and name not in seen, "invalid file list")
        seen.add(name)
        require(sha(path) == expected, f"文件已变化或损坏 {name}")
    required = {p.relative_to(ROOT).as_posix() for p in DATA.rglob("*")
                if p.is_file() and "__pycache__" not in p.parts}
    require(required and required <= seen, "有未列入校验清单的实验记录")
    print(f"SHA-256 通过，共 {len(seen)} 个文件。", flush=True)


def check_exam(entry, report):
    folder = DATA / entry
    rec = read(folder / "record.json")
    supervisor = folder / "supervisor.py.txt" if entry == "DS-01" else ROOT / "contest.py"
    for field, path in [("supervisor", supervisor), ("gateway", ROOT / "gateway.py"),
                        ("builder", REF / "builder.py.txt"), ("prompt_sha256", REF / "start.txt")]:
        require(rec[field] == sha(path), f"{entry} {field}")
    for name in ("player.cpp", "notes.md"):
        require(sha(folder / name) == rec["files"][name], f"{entry} {name}")
    start_bjt = datetime.fromtimestamp(rec["started"], timezone(timedelta(hours=8)))
    require(start_bjt.strftime("%H:%M:%S") == report["start_bjt"]
            and (folder / "player.cpp").stat().st_size == report["source_bytes"], f"{entry} start / size")
    require(rec["state"] == "submitted" and rec["entry"] == entry and not rec["changed"]
            and rec["upstream"] == REV and rec["effort"] == PLAN[entry]
            and 2700 <= rec["used"] <= 3600 and round(rec["used"], 1) == report["effective_sec"],
            f"{entry} timing / state")
    usage = [json.loads(s) for s in (folder / "usage.jsonl").read_bytes().splitlines()]
    events = [json.loads(s) for s in (folder / "events.jsonl").read_bytes().splitlines()]
    attempt, = rec["attempts"]
    require(events[-1]["event"] == "final" and events[-1]["tools"] == attempt["tools"]
            and events[-1]["errors"] == attempt["tool_errors"] and attempt["final"]
            and attempt["seconds"] == rec["used"], f"{entry} events")
    require(all(u["effort"] == PLAN[entry] and u["model"] == u["response_model"] == rec["model"]
                and u["complete"] and u["status"] == 200 for u in usage), f"{entry} API")
    bill = cost(usage)
    require(all(bill[k] == report[k] for k in bill if k != "errors")
            and all(bill[k] == rec["bill"][k] for k in ("requests", "cache_hit", "uncached", "output")),
            f"{entry} token / cost totals")
    print(f'{entry} {PLAN[entry].title()}  {rec["used"]:.1f} 秒  {len(usage)} 次请求  '
          f'工具报错 {attempt["tool_errors"]} 次  估算 ¥{bill["cny"]:.5f}')


def projection(g):
    ps = sorted(g["players"], key=lambda p: p["seat"])
    require([p["name"] for p in ps] == g["names"], "座位不符")
    return [g[k] for k in KEYS] + [[p[k] for p in ps] for k in ("rank", "kills")]


def check_upstream(source, history, info):
    """Optional independent cross-check against a local copy of the upstream fight folder."""
    archive = source / "results/海选17_逐局.jsonl.gz"
    require(sha(archive) == info["archive_sha256"], "上游逐局文件不匹配")
    with gzip.open(archive) as f:
        for i, (g, line) in enumerate(itertools.zip_longest(history, f)):
            require(line is not None and projection(json.loads(line)) == g, f"上游第 {i} 行不同")
    for name in ("rating.py", "bt.py"):
        require(sha(source / "tournament" / name) == sha(REF / name), name)
    require(sha(source / "prompts/开赛提示词_正式选手.txt") == sha(REF / "start.txt"), "提示词")
    board = read(source / "results/海选17_成绩.json")
    require(all(board[k] == info[k] for k in ("ranking", "players", "draw_seed", "lot"))
            and list(read(source / "results/海选17_编译.json")) == info["names"], "上游榜单")
    print("本机上游源文件与 96,576 条历史计分记录一致。")


def observations(rows, omitted):
    for i, (_, _, mode, arena, _, names, ranks, kills) in enumerate(rows):
        if i in omitted:
            continue
        if mode == 0:
            values = [-r for r in ranks]
        else:
            # A tie shares the occupied positions' 3/2/1/0 points. Each kill is +1.
            values = [3 - sum(x < r for x in ranks) - (ranks.count(r)-1)/2 + k
                      for r, k in zip(ranks, kills)]
        yield dict(mode=mode, map=arena, names=names), dict(zip(names, values))


def rerank(info, rows, boot=0, omitted=()):
    return rating.individual(observations(rows, omitted), info["names"],
                             info["lot"], info["draw_seed"], boot=boot)


def same_player(got, expected, intervals=False):
    for k in ("rating", "rank", "duel_rating", "ffa_rating"):
        require(math.isclose(got[k], expected[k], abs_tol=1e-6), f"榜单数值不符 {k}")
        if intervals:
            key = k + "_ci95"
            require(all(math.isclose(a, b, abs_tol=1e-6)
                        for a, b in zip(got[key], expected[key], strict=True)), f"区间不符 {key}")


def compare_board(actual, archived):
    require(actual["ranking"] == archived["ranking"], "17 人名次不符")
    for name in actual["ranking"]:
        same_player(actual["players"][name], archived["players"][name])
    return actual["players"][SLOT]


def matches(folder, expected, history, replaced, issues):
    def lines():
        for part in sorted(folder.glob("games-*.jsonl.xz")):
            with lzma.open(part) as f:
                for line in f:
                    yield json.loads(line)
    for idx, game in zip(expected, lines(), strict=True):
        row = projection(game)
        require(game["index"] == idx and row[:6] == history[idx][:6], f"赛程不符 {idx}")
        affected = [[p["name"], p["timeouts"]] for p in game["players"]
                    if p["status"] != "ok" or p["timeouts"]]
        if affected:
            issues[str(idx)] = {k: game[k] for k in KEYS if k != "names"}
            issues[str(idx)]["affected"] = affected
        replaced[idx] = row
        yield idx, game


def sensitivity(info, rows, entry, issues):
    published = read(DATA / "sensitivity.json")[entry]
    require(issues == published["anomalies"], f"{entry} 异常局不符")
    bad = set(map(int, issues))
    def group(r):
        return (*r[2:5], tuple(sorted(r[5])))
    keys = {group(rows[i]) for i in bad}
    rotations = {i for i, row in enumerate(rows) if group(row) in keys}
    for key, omitted in [("exclude_errors", bad), ("exclude_matching_seats", rotations)]:
        item = published[key]
        require(len(omitted) == item["skipped"], f"{entry} 剔除局数 {key}")
        if omitted:
            result = rerank(info, rows, omitted=omitted)["players"][SLOT]
            require(result["rank"] == item["rank"] and round(result["rating"], 5) == item["rating"],
                    f"{entry} 异常敏感性 {key}")


def stats_with_groups(games):
    duel, ffa = collections.defaultdict(list), collections.defaultdict(list)
    def grouped():
        for i, g in games:
            if g["mode"] == 0:
                duel[next(n for n in g["names"] if n != SLOT)].append(audit.points(g))
            else:
                ffa[g["map"]].append(audit.points(g))
            yield i, g
    stats = audit.metrics(grouped())
    for key, groups in [("opponents", duel), ("maps", ffa)]:
        stats[key] = {name: dict(n=len(vals), points=round(100 * sum(vals) / len(vals), 4))
                      for name, vals in groups.items()}
    return stats


def verify_size(size, history, info, intervals):
    report = read(DATA / (size + ".json"))
    selected = schedule([dict(zip(KEYS, r)) for r in history], size)
    indices = [i for i, _ in selected]
    digest = hashlib.sha256(json.dumps(indices).encode()).hexdigest()
    roster = ["DS-00", *PLAN] if size == "sample" else ["DS-00", "DS-01", "DS-02"]
    require(report["revision"] == REV and report["count"] == len(indices)
            and [s["entry"] for s in report["results"]] == roster, f"{size} 参赛清单")
    opponents = None
    for result in report["results"]:
        entry = result["entry"]
        folder = DATA / entry / size
        meta = read(folder / "manifest.json")
        require(meta["schedule"] == digest == result["schedule"] and meta["entry"] == entry
                and meta["size"] == size and meta["revision"] == REV and meta["workers"] == 2
                and not meta["fallback"] and not result["template"], f"{entry} 赛程或模板不符")
        current = {n: h for n, h in meta["binaries"].items() if n != SLOT}
        require(set(current) == set(info["names"]) - {SLOT} and current == (opponents or current),
                f"{entry} 对手程序不符")
        opponents = current
        rows, issues = history.copy(), {}
        stats = stats_with_groups(matches(folder, indices, history, rows, issues))
        summary = read(folder / "summary.json")
        require(all(result["stats"][k] == v for k, v in stats.items())
                and all(stats[k] == v for k, v in summary["new"].items()), f"{entry} 统计不符")
        msg = (f'{entry}  {len(indices):,} 局  单挑 {stats["duel_points_pct"]:.3f}%  '
               f'混战两两 {stats["ffa_pair_points_pct"]:.3f}%')
        if size == "full":
            board = rerank(info, rows, 1000 if intervals else 0)
            player = compare_board(board, read(folder / "ranking.json"))
            regular = [n for n in board["ranking"] if n not in {"gptnormal", "gptfish", "gptfull"}]
            require(regular.index(SLOT) + 1 == result["regular_rank"], "正式选手名次")
            require(board["ranking"] == [x["name"] for x in result["board"]], "报告名次")
            require(all(math.isclose(board["players"][x["name"]]["rating"], x["score"], abs_tol=1e-6)
                        for x in result["board"]), "报告综合分")
            if entry in PLAN:
                require(result["exam"] == read(DATA / "sample.json")["results"][roster.index(entry)]["exam"],
                        "快测与全榜监考摘要不符")
            same_player(player, result["ranking"], intervals)
            if intervals:
                require(board["boot"] == result["bootstrap"] == 1000, "重抽样次数")
            sensitivity(info, rows, entry, issues)
            msg += (f'  综合 {player["rating"]:+.3f}  第 {player["rank"]}/17  异常 {len(issues)} 局')
        print(msg, flush=True)
    return len(indices) * len(roster)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--intervals", action="store_true", help="额外重算 95%% 区间")
    parser.add_argument("--upstream", type=Path, help="可选，已下载的固定版本上游 fight 目录")
    args = parser.parse_args()
    hashes()
    for r in read(DATA / "sample.json")["results"][1:]:
        check_exam(r["entry"], r["exam"])
    info = read(REF / "board.json")
    lot = info["names"].copy()
    random.Random(info["draw_seed"] + ":ranking").shuffle(lot)
    require(lot == info["lot"] and info["upstream"] == REV, "抽签或版本")
    with lzma.open(REF / "history.jsonl.xz") as f:
        history = [json.loads(line) for line in f]
    require(len(history) == 96576, "历史局数")
    if args.upstream:
        check_upstream(args.upstream, history, info)
    point = compare_board(rerank(info, history), info)
    print(f'历史基准  综合 {point["rating"]:+.3f}  第 {point["rank"]}/17', flush=True)
    count = sum(verify_size(size, history, info, args.intervals) for size in ("sample", "full"))
    require(count == 61476, "复打局数")
    print("核分通过。61,476 条复打记录，High 仅快测。"
          + ("已核对 1,000 次重抽样区间。" if args.intervals else "本次未重算区间。"))
    print("只核对已发布的数据与计算。没有运行参赛程序，也没有向模型发出请求。")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError, lzma.LZMAError) as exc:
        raise SystemExit(f"核分未通过，请重新获取同一版本的完整目录并核查差异。{exc}")
