"""Local setup for the one supported episode. No model calls or global installs."""
import argparse
import json
import os
import shutil
import subprocess
from pathlib import Path
from contest import LOCAL, REV, FIGHT, WS, dump, environment, verify

ORIGIN="https://github.com/chen-006/meow-ai-arena.git"
INCLUDE=["/LICENSE","/fight/README.md","/fight/CONDITIONS.md","/fight/build_engine.py",
         "/fight/engine/sparring/","/fight/prompts/","/fight/workspace/","/fight/tournament/",
         "/fight/results/海选17*","/fight/bots/*/player.cpp"]


def resolve(user,default,*candidates):
    if user:
        path=Path(user).expanduser().resolve()
        if not path.is_file():
            raise FileNotFoundError(path.name)
        return str(path)
    found=shutil.which(default)
    if found:
        return str(Path(found).absolute())
    for item in candidates:
        if item and Path(item).is_file():
            return str(Path(item).resolve())


def discover(compiler=None,dsh=None,python=None):
    existing=LOCAL/"paths.json"
    cfg=json.loads(existing.read_text(encoding="utf-8-sig")) if existing.exists() else {}
    app=Path(os.environ.get("LOCALAPPDATA","."))/"Programs"/"DeepSeek Harness"
    portable=LOCAL/"w64devkit"/"bin"/"g++.exe"
    return dict(compiler=resolve(compiler or cfg.get("compiler"),"g++",os.getenv("CXX"),portable,
                                 "C:/w64devkit/bin/g++.exe","D:/w64devkit/bin/g++.exe"),
                python=resolve(python or cfg.get("python"),"python"),
                dsh=resolve(dsh or cfg.get("dsh"),"dsh.cmd",app/"resources/runtime/cli/bin/dsh.cmd"))


def identify(cfg):
    missing=[k for k,v in cfg.items() if not v]
    missing.extend(name for name in ("git","pwsh") if not shutil.which(name))
    if os.name!="nt":
        missing.append("Windows x64")
    print("缺少 "+", ".join(missing) if missing else "Windows、Git、PowerShell、Python、编译器和 DSH 已找到")
    print("固定上游版本",REV)
    print("本地选手包", "已有" if (WS/"arena.exe").exists() else "待准备")
    return missing


def checkout():
    here=FIGHT.parent
    env=dict(os.environ,GIT_TERMINAL_PROMPT="0")
    for name in list(env):
        if name.upper().startswith(("DEEPSEEK_", "ANTHROPIC_", "OPENAI_")):
            del env[name]
    def git(*args):
        return subprocess.check_output(["git","-C",str(here),*args],env=env,text=True).strip()
    if not here.exists():
        here.mkdir()
        git("init","--quiet")
        git("config","core.autocrlf","false")
        git("config","core.longpaths","true")
        git("remote","add","origin",ORIGIN)
    if git("remote","get-url","origin").rstrip("/") not in {ORIGIN,ORIGIN[:-4]}:
        raise RuntimeError("unexpected upstream remote")
    if not (here/".git").exists():
        raise RuntimeError("expected a dedicated upstream checkout")
    if not (WS/"arena.cpp").is_file():
        git("sparse-checkout","set","--no-cone",*INCLUDE)
        git("fetch","--depth","1","--filter=blob:none","origin",REV)
        git("checkout","--detach",REV)
    if git("rev-parse","HEAD")!=REV or git("status","--porcelain","--untracked-files=no"):
        raise RuntimeError("upstream changed; refusing to overwrite")


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--prepare",action="store_true",help="下载指定源码并编译，仅写入 .local")
    for option in ("compiler","dsh","python"):
        p.add_argument("--"+option)
    opts=p.parse_args()
    cfg=discover(opts.compiler,opts.dsh,opts.python)
    missing=identify(cfg)
    if missing:
        raise SystemExit(2)
    if not opts.prepare:
        return
    LOCAL.mkdir(exist_ok=True)
    checkout()
    version=subprocess.check_output([cfg["compiler"],"-dumpfullversion"],text=True).strip()
    if version!="16.2.0":
        raise SystemExit("严格对照需要 GCC 16.2.0，当前版本 "+version)
    dump(LOCAL/"paths.json",cfg)
    env=environment(LOCAL)
    if not (WS/"arena.exe").is_file() or len(list((WS/"bots").glob("*.exe")))!=18:
        subprocess.run([cfg["python"],"-B","-X","utf8","build_engine.py"],cwd=FIGHT,env=env,check=True)
    verify()
    subprocess.run([cfg["python"],"-B","-X","utf8","tournament/score.py","海选17","--quick"],
                   cwd=FIGHT,env=env,check=True)
    print("本地准备完成。尚未开赛。")


if __name__=="__main__":
    main()
