"""Generate a local, self-contained results page using verified data only."""
import argparse
import collections
import html
import random

import audit
import judge as j
from contest import LOCAL, PLAN, REV, dump
from status import read, snapshot


def percent(x):
    return f"{x:.2f}%"


def difference(x):
    return f"{x:+.2f}"


def resample(rows):
    off=read(j.FIGHT/"results"/f"{j.BOARD}_成绩.json")
    names=list(read(j.FIGHT/"results"/f"{j.BOARD}_编译.json"))
    seed=off["draw_seed"]
    lot=names.copy()
    random.Random(seed+":ranking").shuffle(lot)
    return j.score.rating.individual(j.score.observations(rows),names,lot,seed,boot=off["boot_requested"])


def summarize(size):
    rows=j.score.load_rows(j.BOARD)
    reference=j.schedule(rows,size)
    results=[]
    notes=read(LOCAL/"observations.json")
    groups={}
    for entry in ["DS-00",*PLAN]:
        folder=LOCAL/"evaluation"/(entry+"-"+size)
        if not (folder/"summary.json").is_file():
            if entry=="DS-00":
                raise ValueError("请先完成同规模的原作本机复打")
            continue
        manifest,selection,stats=audit.checked(entry,reference,size)
        if groups and groups!={n:v for n,v in manifest["binaries"].items() if n!=j.SLOT}:
            raise ValueError("对手程序与对照组不一致")
        groups={n:v for n,v in manifest["binaries"].items() if n!=j.SLOT}
        duel=collections.defaultdict(list)
        ffa=collections.defaultdict(list)
        for _,r in selection:
            if r["mode"]==0:
                duel[next(n for n in r["names"] if n!=j.SLOT)].append(audit.points(r))
            else:
                ffa[r["map"]].append(audit.points(r))
        for key,data in [("opponents",duel),("maps",ffa)]:
            stats[key]={name:dict(n=len(vals),points=round(100*sum(vals)/len(vals),4)) for name,vals in data.items()}
        record={"entry":entry,"effort":PLAN.get(entry,"original"),"stats":stats,
                "template":bool(manifest.get("fallback")),"schedule":manifest["schedule"]}
        if entry in PLAN:
            snap=snapshot(entry)
            if entry in notes:
                record["observation"]=str(notes[entry])
            record["exam"]={key:snap.get(key) for key in ("effective_sec","cny","peak_requests","requests",
                "output","missing_usage","incomplete","models","state","source_bytes","uncached","cache_hit","start_bjt")}
        if size=="full":
            for i,r in selection:
                rows[i]=r
            board=resample(rows)
            calc=board["players"][j.SLOT]
            record["bootstrap"]=board["boot"]
            record["board"]=[dict(name=name,score=board["players"][name]["rating"]) for name in board["ranking"]]
            record["regular_rank"]=[k for k in board["ranking"] if k not in {"gptnormal","gptfish","gptfull"}].index(j.SLOT)+1
            reported=read(folder/"summary.json")["player"]
            if any(abs(reported[k]-calc[k])>1e-6 for k in ("rating","rank","duel_rating","ffa_rating")):
                raise ValueError("评分计算不一致")
            record["ranking"]=calc
        results.append(record)
        del selection
    return dict(size=size,count=len(reference),revision=REV,history=audit.metrics(reference),results=results)


STYLE="""
:root {--ink:#152f30;--dim:#516760;--paper:#faf8f1;--edge:#d2d9cf;--red:#a23722;--green:#19685d}
*{box-sizing:border-box}body{margin:0;color:var(--ink);background:var(--paper);font:16px/1.65 "Microsoft YaHei",system-ui,sans-serif}
main{max-width:1070px;margin:0 auto;padding:46px 35px 56px}header{padding:0 0 22px;border-bottom:3px double var(--ink)}
h1,h2{font-family:"Source Han Serif SC","SimSun",serif;line-height:1.35;margin:0}h1{font-size:clamp(32px,5vw,52px);letter-spacing:.03em;margin:12px 0}h2{font-size:24px;margin:36px 0 12px}
h3{font-size:17px;margin:0 0 20px}a{color:var(--green)}.tag{color:var(--red);font-weight:700;letter-spacing:.12em}
p{margin:10px 0}.muted,small{color:var(--dim);font-size:14px}strong{font-weight:700}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:36px;margin:26px 0 12px}
.graph{padding:18px 0 0;border-top:1px solid var(--ink)}.barrow{display:grid;grid-template-columns:108px 1fr 70px;align-items:center;margin:13px 0;font-size:14px}
.track{height:12px;background:#e0e4da;border-radius:2px}.fill{background:var(--green);height:100%;border-radius:2px}.ref{background:var(--red)}
.num,td{font-variant-numeric:tabular-nums;text-align:right}.scroll{overflow-x:auto}table{width:100%;border-collapse:collapse;font-size:15px;white-space:nowrap}
th,td{padding:11px 12px;border-bottom:1px solid var(--edge);text-align:right}th{font-weight:600;color:var(--dim);background:#efefe7}
th:first-child,td:first-child{text-align:left}td:first-child{font-weight:600}.focus{color:var(--red)}
summary{cursor:pointer;font-weight:700}details{margin:16px 0;padding:14px 0;border-top:1px solid var(--edge)}
footer{margin-top:30px;padding-top:18px;border-top:2px solid var(--ink);font-size:14px;color:var(--dim)}
@media(max-width:730px){main{padding:26px 18px}.grid{grid-template-columns:1fr;gap:22px}th,td{padding:9px 8px}.barrow{grid-template-columns:108px 1fr 63px}}
@media print{body{background:white}main{padding:6px 8px}.scroll{overflow:visible}.graph,tr,header{break-inside:avoid}*{print-color-adjust:exact}details{display:none}}
"""


def table(headers,body):
    head="".join(f"<th>{html.escape(str(x))}</th>" for x in headers)
    rows="".join("<tr>"+"".join(f"<td>{html.escape(str(x))}</td>" for x in row)+"</tr>" for row in body)
    return f'<div class="scroll"><table><thead><tr>{head}</tr></thead><tbody>{rows}</tbody></table></div>'


def label(row):
    return row["entry"]+" "+("原作" if row["entry"]=="DS-00" else row["effort"].title())+(" 代打" if row["template"] else "")


def chart(data,key,title):
    out=f'<section class="graph"><h3>{title}</h3>'
    for r in data:
        v=r["stats"][key]
        color="ref" if r["entry"]=="DS-00" else ""
        out+=f'<div class="barrow"><strong>{label(r)}</strong><div class="track"><div class="fill {color}" style="width:{v}%"></div></div><span class="num">{percent(v)}</span></div>'
    return out+"</section>"


def render(info):
    full=info["size"]=="full"
    kind="海选 17 人榜替换复测" if full else "同赛程抽样复测"
    data=info["results"]
    hist=info["history"]
    control=data[0]["stats"]
    n=info["count"]
    new=data[1:]
    text=[f'<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>武林大会 · {kind}</title><style>{STYLE}</style><main>',
          f'<header><div class="tag">AI 算法对抗大赛　/　第 15 期</div><h1>武林大会 · {kind}</h1>',
          f'<p>原作与 {len(new)} 份独立答卷逐一占据相同席位。每份程序重打 <strong>{n:,} 局</strong>，其中单挑 {control["duel_games"]:,} 局、四人混战 {control["ffa_games"]:,} 局。</p></header>',
          '<div class="grid">'+chart(data,"duel_points_pct","一对一得分率")+chart(data,"ffa_pair_points_pct","四人混战两两比较得分率")+'</div>',
          '<p class="muted">两图均从 0% 起，满格 100%。红色为本机原作。单挑胜得 1 分，平得半分。混战先计名次与击杀，再与另外三人逐一比较，平分各得半分。</p>']
    if full:
        text+=['<h2>分别代入海选榜</h2>',table(["席位","海选 / 17","正式 / 14","综合","单挑实力","混战实力","综合 95% 区间"],
                 [[label(r),r["ranking"]["rank"],r["regular_rank"]]+[difference(r["ranking"][key]) for key in ("rating","duel_rating","ffa_rating")]+[
                  " ～ ".join(difference(x) for x in r["ranking"]["rating_ci95"]) if r["ranking"]["rating_ci95"] else "—"] for r in data]),
               '<p>每次替换一份程序，沿用其余 76,596 局历史记录，用上游 Bradley–Terry 算法重算。海选榜含三名特邀选手。正式名次按同一榜剔除这三人后读取，不重新拟合。</p>',
               '<p class="muted">作者公布的原作为第 4，综合 +249.82。区间按原方法对地图整块重抽样 1,000 次，只衡量同一作品对场地变化的敏感度，不能表示模型重复作答的波动。</p>']
        order=[[str(i+1)]+[(label(r) if r["board"][i]["name"]==j.SLOT else r["board"][i]["name"])+"  "+difference(r["board"][i]["score"]) for r in data] for i in range(17)]
        text+=['<details><summary>查看各自代入后的完整 17 人榜</summary>',table(["名次"]+[label(r) for r in data],order),'</details>']
    else:
        text+=['<p><strong>快测不产生海选名次。</strong>抽样覆盖 16 个对手和 9 张场地。单挑按对手与地图换边，混战按四个座位轮转，抽样种子为 1214。</p>']
    details=[]
    for r in data:
        s=r["stats"]
        details.append([label(r),f'{s["wins"]} / {s["draws"]} / {s["losses"]}',
                        difference(s["duel_points_pct"]-control["duel_points_pct"]) if r in new else "基准",
                        difference(s["ffa_pair_points_pct"]-control["ffa_pair_points_pct"]) if r in new else "基准",
                        s["abnormal_player_games"]])
    text+=['<h2>与本机原作相差多少</h2>',table(["席位","单挑胜 / 平 / 负","单挑差值","混战差值","异常人次"],details),
           f'<p class="muted">差值按百分点计。异常人次覆盖所有选手，含状态异常或超时。相同赛程在作者历史记录中的两项得分率为 {percent(hist["duel_points_pct"])} 和 {percent(hist["ffa_pair_points_pct"])}。机器负载和限时搜索会带来波动。</p>']
    for group,title in [("opponents","按单挑对手查看"),("maps","按混战场地查看")]:
        items=sorted(control[group])
        detail=[[k,control[group][k]["n"]]+[percent(r["stats"][group][k]["points"]) for r in data] for k in items]
        text+=["<details><summary>"+title+"</summary>",table(["对手 / 场地","局数"]+[label(r) for r in data],detail),"</details>"]
    if new:
        bills=[]
        for r in new:
            e=r["exam"]
            bills.append([label(r),e["start_bjt"],f'{round(e["effective_sec"])//60} 分 {round(e["effective_sec"])%60:02} 秒',"到时收卷" if e["state"]=="deadline" else "自主交卷",
                          f'{e["output"]:,}',f'¥{e["cny"]:.2f}',e["peak_requests"],e["incomplete"]])
        total=sum(r["exam"]["cny"] for r in new)
        text+=['<h2>考试用时与费用</h2>',table(["席位","开始（北京）","有效用时","结束方式","输出 tokens","估算费用","峰时请求","未完整接收"],bills),
               f'<p>参赛模型合计约 <strong>¥{total:.2f}</strong>。按请求开始时的北京时间和记录到的用量估算。跨时段、法定假日和不完整响应可能产生偏差，以服务商账单为准。</p>']
        for r in new:
            if r.get("observation"):
                text+=['<p><strong>'+label(r)+'</strong>　'+html.escape(r["observation"])+'</p>']
        if any(r["template"] for r in new):
            text+=['<p class="focus">标注“代打”的场次未能提交合规可编译作品，按规则使用模板。应计作提交失败。</p>']
    text+=['<footer>参赛配置为 DeepSeek V4.1 Flash 1214（接口别名 deepseek-flash）与 DSH，独立会话，开发时间 45–60 分钟。考场副本沿用原版编译参数，仅调整临时目录的创建方式以兼容 Windows。<br>每次独立生成才算一份模型样本。对局数量不能代替独立样本量。本次结果无法认定某档位更强，也无法判断原作者如何选取作品。<br>',
           f'<a href="https://github.com/chen-006/meow-ai-arena/tree/{REV}/fight">上游源码和赛制</a> · 版本 {REV[:12]} · 赛程校验 {data[0]["schedule"][:16]}</footer></main></html>']
    return "\n".join(text)


def main():
    p=argparse.ArgumentParser()
    p.add_argument("--size",choices=["sample","full"],default="sample")
    a=p.parse_args()
    result=summarize(a.size)
    folder=LOCAL/"reports"
    folder.mkdir(exist_ok=True)
    path=folder/("武林大会-"+a.size+".html")
    dump(path.with_suffix(".json"),result)
    path.write_text(render(result),encoding="utf8")
    print(path)


if __name__=="__main__":
    main()
