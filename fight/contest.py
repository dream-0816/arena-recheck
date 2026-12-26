"""Fixed three-entry experiment. No paid action without explicit --live."""
import argparse
import ctypes
import hashlib
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
LOCAL = ROOT / ".local"
FIGHT = LOCAL / "upstream" / "fight"
WS = FIGHT / "workspace"
REV = "8368186ced430649a8d615022792804e96727209"
PLAN = {"DS-01": "max", "DS-02": "max", "DS-03": "high"}
MODEL = "deepseek-flash"
MINIMUM, DEADLINE = 2700, 3600
PROMPTS = {"start": "开赛提示词_正式选手", "early": "叫回_提前停下", "error": "叫回_接口中断"}


def dump(path, obj):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(obj, ensure_ascii=False, indent=2), encoding="utf8")
    for retry in range(6):
        try:
            os.replace(tmp, path)
            break
        except PermissionError:
            if retry==5:
                raise
            time.sleep(.05)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def paths():
    return json.loads((LOCAL / "paths.json").read_text(encoding="utf-8-sig"))


def verify():
    rev = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=FIGHT, text=True).strip()
    if rev != REV or subprocess.call(["git", "diff", "--quiet", "HEAD", "--", "."], cwd=FIGHT):
        raise RuntimeError("上游版本或源码有变化，请先核对")
    for f in [*map(Path, paths().values()), WS/"arena.exe", WS/"template.cpp"]:
        if not f.is_file():
            raise FileNotFoundError(f)
    if len(list((WS / "bots").glob("*.exe"))) != 18:
        raise RuntimeError("缺少陪练")


def memory_gib():
    class Memory(ctypes.Structure):
        _fields_ = [("length", ctypes.c_ulong), ("load", ctypes.c_ulong),
                    ("total", ctypes.c_ulonglong), ("available", ctypes.c_ulonglong),
                    ("rest", ctypes.c_ulonglong * 5)]
    m = Memory()
    m.length = ctypes.sizeof(m)
    if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)):
        raise ctypes.WinError()
    return m.available / (2**30)


def environment(tmp):
    allowed = {"SYSTEMROOT", "COMSPEC", "WINDIR", "PATH", "PATHEXT", "USERPROFILE",
               "LOCALAPPDATA", "APPDATA", "PROGRAMDATA", "PROGRAMFILES", "PROGRAMFILES(X86)",
               "COMMONPROGRAMFILES", "SYSTEMDRIVE", "HOMEDRIVE", "HOMEPATH", "USERNAME",
               "PROCESSOR_ARCHITECTURE", "NUMBER_OF_PROCESSORS", "OS", "PUBLIC"}
    e = {k.upper():v for k,v in os.environ.items() if k.upper() in allowed}
    cxx = Path(paths()["compiler"])
    py = Path(paths().get("python",sys.executable)).parent
    e.update(CXX=str(cxx), PATH=os.pathsep.join([str(py),str(cxx.parent),e["PATH"]]), PYTHONUTF8="1",
             PYTHONDONTWRITEBYTECODE="1", TEMP=str(tmp), TMP=str(tmp))
    return e


def prepare(base):
    # Deliberate allowlist. Do not copy local tests, solutions, logs or hidden maps.
    work = base / "work"
    work.mkdir(parents=True, exist_ok=False)
    for sub in ("private", "home", "tmp"):
        (base / sub).mkdir()
    # DSH sets per-session Windows ACLs. Give only the current owner the
    # necessary control on these two new directories, never on their parents.
    account = subprocess.check_output(["whoami.exe","/user","/fo","csv","/nh"],
               text=True,errors="replace").strip().split(",")[-1].strip('"')
    if not re.fullmatch(r"S-1-(?:\d+-)+\d+",account):
        raise RuntimeError("无法确认当前用户，不能创建受限考场")
    for d in (work, base/"tmp"):
        subprocess.run(["icacls.exe", str(d), "/grant:r", "*"+account+":(OI)(CI)F"],
                       check=True, stdout=subprocess.DEVNULL)
    for part in ("maps", "bots"):
        (work / part).mkdir()
    tracked = subprocess.check_output(["git", "ls-files", "-z", "--", "."], cwd=WS).decode().split("\0")
    public = [Path(s) for s in tracked if s] + [Path("arena.exe")]
    public += [p.relative_to(WS) for p in (WS / "bots").glob("*.exe")]
    for rel in public:
        if rel.is_absolute() or ".." in rel.parts or (len(rel.parts)>1 and rel.parts[0] not in ("maps","bots")):
            raise ValueError(rel)
        shutil.copyfile(WS/rel, work/rel)
    # On Windows the restricted DSH token cannot create a 0700 directory
    # with its own DACL. Use exclusive creation inheriting the private build
    # directory's ACL. Do not change checks, flags, or official judge files.
    builder = work / "build.py"
    source = builder.read_text(encoding="utf8")
    before = "work = Path(tempfile.mkdtemp(prefix='c-', dir=BUILD))"
    if source.count(before)!=1:
        raise RuntimeError("unexpected upstream build.py")
    builder.write_text(source.replace(before, "work = BUILD / ('c-' + os.urandom(16).hex())\n        work.mkdir()"),
                       encoding="utf8", newline="\n")
    protected = [s for s in public if s.name in {"fight.hpp","arena.exe","build.py","RULES.md"} or len(s.parts)>1]
    dump(base / "private"/"protected.json", {s.as_posix():sha(work/s) for s in protected})
    return work


def make_patch(effort, url):
    if effort not in PLAN.values() or not re.fullmatch(r"http://127\.0\.0\.1:\d+/[a-f0-9]+", url):
        raise ValueError("unexpected local gateway or effort")
    disable = ("tool-web web-search-deepseek web-deepseek-api web-fetch-http "
               "tool-subagent-control tool-subagent tool-subagent-fork tool-workflow "
               "tool-plugin-manager tool-skill skill-filesystem agent-instructions "
               "session-title-llm session-log-deepseek session-telemetry-otel").split()
    return f"""- id: agent-default-model
  config:
    provider: deepseek-official
    model: {MODEL}
    reasoningEffort: {effort}
- id: llm-deepseek
  config:
    baseURL: '{url}'
    apiKeyEnv: DEEPSEEK_API_KEY
    thinking: enabled
    reasoningEffort: {effort}
""" + "".join(f"- id: {key}\n  disabled: true\n" for key in disable)


def prompt(action, used):
    s = (FIGHT/"prompts"/(PROMPTS[action]+".txt")).read_bytes().decode("utf-8-sig")
    return s.replace("{MIN_MINUTES}", "45").replace("{USED}", f"{used/60:.1f}")


def clock(base, used):
    start = time.time()-used
    dump(base/"work"/"clock.json", dict(start=start, earliest=start+MINIMUM,
         deadline=start+DEADLINE, submit="player.cpp", stage="格斗对决"))


def run_dsh(base, gateway, text, sid, limit):
    patch = base / "private" / "contest.patch.yml"
    patch.write_text(make_patch(gateway.effort, gateway.url), encoding="utf8")
    env = environment(base/"tmp")
    env.update(DSH_HOME=str(base/"home"), DEEPSEEK_API_KEY="local-"+secrets.token_hex(16),
               DEEPSEEK_BASE_URL=gateway.url)
    args = [paths()["dsh"], "--profile", "headless", "--patch", str(patch), "--json",
            "--permission-mode", "workspace-write", "--approval-policy", "never"]
    if sid:
        if not re.fullmatch("[a-zA-Z0-9_-]{1,128}",sid):
            raise ValueError("invalid session id")
        args += ["--session-id",sid]
    stats = {"tools":0, "tool_errors":0, "final":False, "session":sid, "started":time.time()}
    # Only coarse events for the proctor. Never persist prompts, tool parameters
    # or model reasoning in the supervision feed.
    def observe(kind):
        with (base/"private"/"events.jsonl").open("a",encoding="utf8") as stream:
            stream.write(json.dumps(dict(when=time.time(),event=kind,session=stats["session"],
                                         tools=stats["tools"],errors=stats["tool_errors"],
                                         available_gib=round(memory_gib(),3)))+"\n")
    def read_stream(stream):
        for line in stream:
            try:
                obj = json.loads(line)
            except ValueError:
                continue
            kind = obj.get("type")
            if kind == "session":
                stats["session"] = obj.get("sessionId")
                observe("session")
            elif kind == "tool_result":
                stats["tools"] += 1
                stats["tool_errors"] += int(obj.get("status") != "completed")
                observe("tool_result")
            elif kind == "final":
                stats["final"] = True
                stats["reason"] = obj.get("reason")
                observe("final")
    with (base/"private"/"diagnostics.log").open("ab") as err:
        then = time.monotonic()
        proc = subprocess.Popen(args, cwd=base/"work", env=env, stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=err, creationflags=subprocess.CREATE_NO_WINDOW)
        reader = threading.Thread(target=read_stream, args=(proc.stdout,), daemon=True)
        reader.start()
        try:
            proc.stdin.write(text.encode("utf8"))
            proc.stdin.close()
            proc.wait(timeout=max(0,limit-(time.monotonic()-then)))
        except subprocess.TimeoutExpired:
            stats["deadline"] = True
        finally:
            if proc.poll() is None:
                subprocess.run(["taskkill","/PID",str(proc.pid),"/T","/F"],capture_output=True,check=False)
                proc.wait(timeout=10)
            reader.join(5)
            proc.stdout.close()
    stats.update(code=proc.returncode, seconds=time.monotonic()-then)
    return stats


def decision(used, result):
    if result.get("deadline") or used >= DEADLINE:
        return "deadline"
    if result["code"] or not result["final"] or not result.get("session") or (result.get("reason") or {}).get("kind")!="completed":
        return "error"
    return "early" if used < MINIMUM else "submitted"


def seal(base, record):
    sealed = base/"sealed"
    sealed.mkdir()
    work = base/"work"
    files = {}
    for name in ("player.cpp", "notes.md"):
        src = work/name
        if src.is_file() and not src.is_symlink() and src.resolve().parent == work.resolve() and src.stat().st_nlink == 1:
            shutil.copyfile(src, sealed/name)
            files[name] = sha(sealed/name)
    protected = json.loads((base/"private"/"protected.json").read_text(encoding="utf8"))
    record["changed"] = [n for n,v in protected.items() if not (work/n).is_file() or sha(work/n)!=v]
    record["files"] = files
    dump(sealed/"record.json", record)


def supervise(base, gateway, record, runner=run_dsh, wait=time.sleep):
    attempts = record["attempts"]
    used = sum(e["seconds"] for e in attempts)
    sid = attempts[-1]["session"] if attempts else None
    action = record.get("state","start")
    errors = 0
    for _ in range(32):
        clock(base,used)
        clock_hash=sha(base/"work"/"clock.json")
        result = runner(base,gateway,prompt(action,used),sid,DEADLINE-used)
        if not (base/"work"/"clock.json").is_file() or sha(base/"work"/"clock.json")!=clock_hash:
            record["clock_changed"]=True
        used += result["seconds"]
        action = decision(used,result)
        if sid and sid != result["session"]:
            action = "review"
        sid = result["session"]
        attempts.append(result)
        if gateway.blocked or record.get("clock_changed"):
            action = "review"
        if action == "error":
            errors += 1
        record.update(state=action, used=used, bill=gateway.summary(), updated=time.time())
        dump(base/"private"/"progress.json",record)
        if action in ("submitted","deadline"):
            seal(base,record)
            return action
        if action == "review" or not sid or errors>=3 or (action=="error" and not gateway.requests):
            break
        wait(8 if action=="error" else 0.3)
    raise RuntimeError("已停下待核对。保留此场记录，不自动新开考生。")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--live",choices=list(PLAN),help="付费开启一场，已有场次禁止覆盖")
    args = ap.parse_args()
    verify()
    free = memory_gib()
    print(f"空闲 {free:.2f} GiB，选手包与工具路径核对通过", flush=True)
    if not args.live:
        return
    running = []
    for folder in (LOCAL/"runs").glob("DS-*"):
        if not (folder/"sealed"/"record.json").exists():
            running.append(folder.name)
    if len(running)>=2 or free < (6 if running else 3):
        raise SystemExit("有未结束的场次或可用内存不足，暂缓启动。")
    from gateway import Gateway
    key = os.environ.get("DEEPSEEK_API_KEY")
    if not key:
        raise SystemExit("未提供 API 密钥")
    entry = args.live
    base = LOCAL/"runs"/entry
    base.mkdir(parents=True,exist_ok=False)
    prepare(base)
    record = dict(entry=entry, effort=PLAN[entry], model=MODEL, upstream=REV,
                  other_unsealed=running, supervisor=sha(Path(__file__)), gateway=sha(ROOT/"gateway.py"),
                  builder=sha(base/"work"/"build.py"),
                  started=time.time(), free_gib=free, attempts=[],
                  prompt_sha256=hashlib.sha256(prompt("start",0).encode()).hexdigest())
    dump(base/"private"/"progress.json",record)
    with Gateway(PLAN[entry],base,key=key) as gate:
        print(supervise(base,gate,record),gate.summary())


if __name__ == "__main__":
    main()
