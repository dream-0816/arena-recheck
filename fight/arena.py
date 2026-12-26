"""Runner for a proctor using a repository URL. Only episode 15 is supported."""
import argparse
import os
import re
import subprocess
import sys
import unicodedata
from contest import LOCAL, PLAN, ROOT, REV, verify


def episode(text):
    s=unicodedata.normalize("NFKC",text).strip().lower()
    if s in ("15","十五","武林大会","格斗对决","fight","ep15","ep 15"):
        return 15
    tokens=re.findall(r"(?:第\s*([零〇一二两三四五六七八九十百0-9]+)\s*(?:期|集)|\bep\s*([0-9]+)\b)",s)
    matches=[a or b for a,b in tokens]
    if len(matches)==1 and matches[0] in ("15","十五") and not re.search(
            r"(?:以及|和|、|到|至|,|[-~])\s*第?\s*[零〇一二两三四五六七八九十百0-9]+(?:\s*[集期])|炸弹人",s):
        return 15
    raise ValueError("当前只支持第 15 期《武林大会》。请核对期数和标题。不会改跑其他期或收费。")


def local(*args,paid=False):
    env=os.environ.copy()
    if not paid:
        for name in list(env):
            if name.upper().startswith(("DEEPSEEK_","ANTHROPIC_","OPENAI_")):
                del env[name]
    run=subprocess.run([sys.executable,"-B","-X","utf8",str(ROOT/args[0]),*args[1:]],
                       env=env,cwd=ROOT)
    if run.returncode:
        raise SystemExit(run.returncode)


def plan():
    print("第 15 期《武林大会》 | 固定上游 "+REV[:12])
    print("默认只说明方案，不下载、不开考、不访问 API。")
    print("原作本机复打免费。每份新作品 45–60 分钟，原赛按当时闲时单价约 1.57 元，仅作估算。")
    print("可单测 DS-01 Max。三份独立实验依次为 DS-01 Max、DS-02 Max、DS-03 High。")
    print("快测各 384 局。它可以衡量样本差异，不推算全榜名次。")
    print("先用 python -B -X utf8 arena.py 15 verify 在本地核分。另行复打或新考前请看 README。")


def main():
    p=argparse.ArgumentParser(description="第 15 期《武林大会》复测入口")
    p.add_argument("episode",help="15、武林大会或明确指定第 15 期的短句")
    p.add_argument("action",nargs="?",default="plan",choices=(
        "plan","verify","check","prepare","replay","rehearse","original","exam","status","score","report"))
    p.add_argument("--entry",choices=list(PLAN))
    p.add_argument("--paid",action="store_true",help="已明确获准付费启动指定的一场考试")
    p.add_argument("--reviewed",action="store_true",help="已检查该场封存源码，允许本地运行")
    p.add_argument("--full",action="store_true",help="完整替换 19,980 局，可耗时数小时")
    p.add_argument("--json",action="store_true")
    p.add_argument("--intervals",action="store_true",help="核分时额外重抽样 1,000 次")
    a=p.parse_args()
    if a.intervals and a.action!="verify":
        p.error("--intervals 仅用于 verify")
    try:
        episode(a.episode)
    except ValueError as e:
        p.error(str(e))
    if a.paid and a.action!="exam":
        p.error("--paid 仅能用于 exam")
    if a.reviewed and a.action not in ("score","replay"):
        p.error("--reviewed 仅能用于 score 或 replay")
    if a.full and a.action not in ("original","score","replay","report"):
        p.error("--full 用于对战或报告")
    if bool(a.entry)!=(a.action in ("exam","score","replay")):
        p.error("仅 exam、score、replay 需要指定 --entry")
    if a.json and a.action!="status":
        p.error("--json 只用于 status")
    size="full" if a.full else "sample"
    if a.action=="plan":
        return plan()
    if a.action=="verify":
        return local("verify_records.py",*(["--intervals"] if a.intervals else []))
    if a.action=="check":
        return local("setup_arena.py")
    if a.action=="prepare":
        return local("setup_arena.py","--prepare")
    if a.action=="status":
        return local("status.py",*(["--json"] if a.json else []))
    if a.action=="exam" and not a.paid:
        p.error("未确认付费，不会启动。先向用户说明档位、时长和费用估算。")
    if a.action in ("score","replay") and not a.reviewed:
        p.error("请先检查封存源码的文件、进程、网络访问和外部依赖。未运行作品。")
    verify()
    if a.action=="rehearse":
        local("rehearse.py")
        return local("judge.py","template")
    if a.action in ("original","score","replay"):
        if any(r.is_dir() and not (r/"sealed"/"record.json").exists()
               for r in (LOCAL/"runs").glob("DS-*")):
            p.error("有尚未封存的考场，请在考试结束后再评分。")
        entry=a.entry or "DS-00"
        if a.action in ("score","replay") and not (LOCAL/"evaluation"/("DS-00-"+size)/"summary.json").is_file():
            p.error("请先用相同规模运行原作对照 original。")
        flags=["--archive"] if a.action=="replay" else []
        local("judge.py",entry,"--size",size,*flags)
        local("audit.py",entry,"--size",size,*flags)
        if flags:
            print("公开答卷复打结果", LOCAL/"replays"/(entry+"-"+size)/"summary.json")
        return
    if a.action=="exam":
        if (LOCAL/"runs"/a.entry).exists():
            p.error("该编号已有记录，请查询 status，禁止重复开考。")
        if not os.environ.get("DEEPSEEK_API_KEY"):
            p.error("主办进程未获得官方 API 密钥。不要把密钥发到聊天或写进仓库。")
        if not (LOCAL/"evaluation"/"DS-00-sample"/"summary.json").is_file():
            p.error("请先完成 original 的 384 局本机对照。")
        return local("contest.py","--live",a.entry,paid=True)
    if a.action=="report":
        return local("report.py","--size",size)


if __name__=="__main__":
    main()
