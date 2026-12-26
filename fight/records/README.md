# 2026-12-25 · 三场独立考试的公开记录

[返回复测入口](../README.md) · [操作手册](../RUN.md) · [384 局快测](sample.json) · [完整替换榜](full.json) · [异常局分析](sensitivity.json) · [文件校验值](../SHA256SUMS)

## 交卷与用量

北京时间，按实际顺序列出。三场都自主交卷，均使用原交卷参赛。完整榜按事先确定的范围，只测原作与两份 Max。

| 场次 | 答卷与手记 | 开始 | 有效秒数 | 请求 | 工具报错 | 估算人民币 | 赛后评测 |
|---|---|---:|---:|---:|---:|---:|---|
| DS-00 原作 | [上游程序](https://github.com/chen-006/meow-ai-arena/blob/8368186ced430649a8d615022792804e96727209/fight/bots/deepseek/player.cpp) | — | — | — | — | — | [快测](DS-00/sample/) · [全榜](DS-00/full/) |
| [DS-01 Max](DS-01/record.json) | [锁云](DS-01/player.cpp) · [手记](DS-01/notes.md) | 12:00:08 | 2706.6 | 104 | 10 | ¥1.27955 | [快测](DS-01/sample/) · [全榜](DS-01/full/) |
| [DS-02 Max](DS-02/record.json) | [听风客](DS-02/player.cpp) · [手记](DS-02/notes.md) | 12:45:40 | 2785.2 | 99 | 1 | ¥1.00381 | [快测](DS-02/sample/) · [全榜](DS-02/full/) |
| [DS-03 High](DS-03/record.json) | [千机观澜](DS-03/player.cpp) · [手记](DS-03/notes.md) | 13:32:22 | 2898.5 | 135 | 0 | ¥1.85851 | [快测](DS-03/sample/) |

三场共 338 次请求，其中 294 次在闲时开始。按请求发出时的北京时间估算，工作日 09–12、14–18 点按峰价，其余按闲价。当时每百万 token 闲时缓存命中 ¥0.02、未命中 ¥1、输出 ¥4，峰时按两倍算。High 有 44 次请求在 14 点后开始。三份估算合计 ¥4.14187，以账单为准。`record.json` 里的 `off_peak_estimate_cny` 是全部按闲时计算的原始参考值。表格和 `sample.json` 的 `exam.cny` 采用[逐请求分时估算](../status.py)，不含外层监考助手。

## 对照与异常

- 本地记录的环境为 Windows 11 x64、Ryzen 7 5800H、16 GB 内存、w64devkit GCC 16.2.0、Python 3.13 / 3.12、DSH 桌面 0.2.0-rc.2 与 headless 0.2.2-rc.1。使用 DeepSeek 官方接口别名 `deepseek-flash`。请求记录可以核对别名与档位，无法单靠别名验证服务端权重。
- 全部采用同一份[上游开赛提示词](reference/start.txt)，选手互相独立。DS-01 开场首分钟遇到 5 次 Windows 目录授权失败，第 7 分钟修复考场目录权限，未重开、未补时。这可能影响表现，影响量未知。该场使用[开场时的监考脚本快照](DS-01/supervisor.py.txt)。后两场沿用修正后的 [contest.py](../contest.py)。同一[本机网关](../gateway.py)和[构建脚本快照](reference/builder.py.txt)可按记录中的摘要核对。
- 两份 Max 在完整榜分别有 2 局和 1 局混战单步超时。首份两局均有多名选手同时超时。主榜保留全部对局。另行只剔除异常局，再按地图、模式、种子和同组参赛者剔除对应整组轮座，后者分别剔除 12 局。两种处理均不改名次，综合分变化小于 0.05。详见[逐项数值](sensitivity.json)。
- 考场使用受限写入和禁用联网工具等设置，不能据此证明宿主完全隔离。公开记录允许核算已提交的数据，不能证明任何人从未接触其他资料，也不能推断原视频的选样过程。

## 从原始数据重算

[原赛固定提交](https://github.com/chen-006/meow-ai-arena/tree/8368186ced430649a8d615022792804e96727209/fight)的 `海选17` 有 96,576 局。快测用种子 1214，单挑按每个对手和地图抽一组换边，混战按每图抽 16 组完整轮座。每份快测 192 局单挑、192 局混战。三份完整榜分别重打 6,720 局单挑、13,260 局混战，替换对应 19,980 行。每份其余 76,596 行沿用历史结果。4 × 384 + 3 × 19,980 = **61,476 条本机对战记录**。快测和全榜是分开实跑的批次，部分赛程相同。

单挑比较最终名次，胜得 1、平得 0.5。混战按 3、2、1、0 给名次分，并列均分占据的名次，每次击杀另加 1 分。比较四人总分，两两生成 6 组结果。按上游 Bradley–Terry 方法分别拟合、归零后取两项均值。完整榜的综合实力区间与名次区间按地图整块重抽样 1,000 次，只反映对地图组合的敏感性。

在 `fight` 下运行 `python -B -X utf8 arena.py 15 verify`。使用 `--intervals` 追加区间核对。独立的[核分程序](../verify_records.py)读取下列文件。

| 文件 | 含义 |
|---|---|
| `DS-0*/player.cpp`、`notes.md` | 原样保留的答卷和手记，文件哈希见本场 `record.json` |
| `record.json`、`protected.json` | 监考版本、起止时间、档位、状态、尝试、保护文件与校验值，移除会话标识 |
| `usage.jsonl`、`events.jsonl` | 每次请求的起止、状态、用量与每次工具事件计数、可用内存。时间为 Unix 秒。无消息正文或工具参数 |
| `sample/`、`full/` | 各批次的 `manifest.json` 为赛程和二进制指纹，`summary.json` 为本机与历史汇总。`ranking.json` 为完整榜点估计，区间另见根层 `full.json` |
| `games-*.jsonl.xz` | 按文件名顺序读取，每行一局。保留座位、种子、名次、伤害、击杀、计时与异常，去除可执行文件路径。`index` 对应历史文件从 0 开始的行号。跨批次的 `id` 可能重复 |
| `reference/history.jsonl.xz` | 从上游逐局文件按行提取的八列数组，依次为批次、id、模式、地图、种子、座位顺序选手名、同座次名次、同座次击杀。模式 0 单挑，1 混战 |
| `reference/board.json` | 名单、抽签、历史榜与上游压缩文件的 SHA-256。`rating.py`、`bt.py` 取自上游并保留 [MIT 许可](reference/LICENSE) |

读取一局的最小示例。在 `fight` 目录执行以下 Python 代码，不需要解压到磁盘。

~~~python
import json
import lzma

with lzma.open("records/DS-02/full/games-01.jsonl.xz", "rt", encoding="utf-8") as games:
    row = json.loads(next(games))
    print(row["index"], row["run"], row["id"], row["names"])
    print([(p["name"], p["rank"], p["kills"]) for p in row["players"]])
~~~

若已有指定版本的上游副本，可运行 `python -B -X utf8 verify_records.py --upstream .local/upstream/fight`，逐行核对历史计分列、提示词与评分实现。SHA-256 只能检查文件与所附清单是否一致。引用时请一并记录 Git 提交版本。

会话原文、思考过程、工具输入输出正文、身份标识、个人路径、凭据和可执行程序均未收录。请把手记和源代码视为待审查的实验材料。
