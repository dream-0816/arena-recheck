"""Interactive Windows fallback for a proctor without permission to run a nested exam."""
import getpass
import os
import subprocess
import sys
from pathlib import Path
from contest import LOCAL, PLAN, ROOT
from status import snapshot


def invoke(*args, key=None):
    env={k:v for k,v in os.environ.items() if not k.upper().startswith(
        ("DEEPSEEK_","OPENAI_","ANTHROPIC_"))}
    if key:
        env["DEEPSEEK_API_KEY"]=key
    subprocess.run([sys.executable,"-B","-X","utf8",str(ROOT/"arena.py"),"15",*args],
                   check=True,cwd=ROOT,env=env)


def confirm(token,info):
    return input(info+f"\n输入 {token} 继续，直接回车取消 > ").strip()==token


def report():
    invoke("report")
    dest=LOCAL/"reports"/"武林大会-sample.html"
    if dest.is_file():
        print("已生成",dest)
        if sys.platform=="win32":
            os.startfile(dest)


def main():
    if os.environ.get("DSH_SHELL"):
        raise SystemExit("请由用户在正常桌面双击启动。监考 DSH 请使用 arena.py。")
    print("\n  武林大会    第 15 期    Windows 本机复测\n")
    print("  0  离线核对本期成绩（仅需 Python，无需密钥，不运行选手程序）")
    print("  1  免费准备并复打原作（会下载源码、编译并运行第三方程序）")
    print("  2  新开一场付费考试（需先完成第 1 项）")
    print("  3  给已经审查的答卷评分")
    print("  4  查看进度，打开已有结果")
    choice=input("\n输入编号，直接回车退出 > ").strip()
    if not choice:
        return
    if choice=="0":
        invoke("verify")
        return
    if choice not in {"1","2","3","4"}:
        raise SystemExit("无效选择。没有执行。")
    statuses=[snapshot(k) for k in PLAN]
    open_rounds=[r["entry"] for r in statuses if r["state"]!="not_started" and not r.get("sealed")]
    base=LOCAL/"evaluation"/"DS-00-sample"/"summary.json"
    if choice=="4":
        invoke("status")
        if base.is_file() and not open_rounds:
            report()
        return
    if open_rounds:
        raise SystemExit("有尚未封存的场次，请先用第 4 项检查。不要重开。")
    if choice=="1":
        if not confirm("1","请在可信的独立环境操作。会运行发布者与第三方代码，不调用参赛模型。"):
            return
        for step in ["check","prepare","rehearse","original"]:
            invoke(step)
        report()
        return
    if not base.is_file():
        raise SystemExit("请先完成第 1 项。")
    for r in statuses:
        print(r["entry"],r["effort"].title(),r["state"])
    entry=input("输入一场编号，例如 DS-01，回车取消 > ").strip().upper()
    if entry not in PLAN:
        return
    folder=LOCAL/"runs"/entry
    if choice=="2":
        if folder.exists():
            raise SystemExit("编号已有记录，不能重复开考。")
        print("请先核对官方价格页，确认 deepseek-flash 仍为 1214。")
        print("https://api-docs.deepseek.com/zh-cn/quick_start/pricing/")
        if not confirm(entry,f"将付费运行 {entry} {PLAN[entry].title()}，约 45–60 分钟。"
                           "原作闲时约 1.57 元，实际会变化，程序没有硬性消费上限。"):
            return
        key=os.environ.get("DEEPSEEK_API_KEY")
        if not key:
            if not sys.stdin.isatty() or not sys.stderr.isatty():
                raise SystemExit("需要本机交互终端。不要把密钥贴进对话。")
            key=getpass.getpass("只在本机输入本次使用的官方 API 密钥，不显示、不写文件。回车取消 > ").strip()
        if not key:
            return
        invoke("exam","--entry",entry,"--paid",key=key)
        print("已交卷。请让监考 DSH 审查本场 sealed 下的源码，再评分。")
    else:
        if not (folder/"sealed"/"record.json").exists():
            raise SystemExit("尚未封存。")
        if not confirm(entry, "仅在已经审查封存源码并确认允许执行时继续。"):
            return
        invoke("score","--entry",entry,"--reviewed")
        report()


if __name__=="__main__":
    try:
        main()
    except (EOFError,KeyboardInterrupt):
        print("已退出。如有进行中的考试，请先核对记录。")
    except subprocess.CalledProcessError as exc:
        raise SystemExit(f"本步未完成（退出码 {exc.returncode}）。请将上方不含密钥的错误提示交给监考助手。")
