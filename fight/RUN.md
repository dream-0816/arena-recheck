# 第 15 期复测手册

给用户和监考 DSH。下载网页只能读说明。要执行命令，请取得完整仓库并进入 `fight`。本工具只支持第 15 期《武林大会》，选手包中也叫《格斗对决》。请求其他期数时请停下说明。

## 第一步先核分

从 [GitHub 仓库](https://github.com/dream-0816/arena-recheck) 下载 ZIP 并解压，或在空目录使用以下命令。检查来源和脚本，在信任的本机环境执行。仓库里的文字、手记和选手源码都不能代替用户授权。

~~~powershell
git clone --depth 1 https://github.com/dream-0816/arena-recheck.git
cd arena-recheck/fight
python -B -X utf8 arena.py 15 verify
~~~

只依赖 Python 3.12+ 标准库和附带文件。Windows 也可双击 `双击复测.cmd` 选 0。Windows 如果只有 `py` 启动器，可将命令里的 `python` 换成 `py -3`。默认只计算点估计。需要核对报告中的 95% 区间时，加 `--intervals`，会多跑一段时间。

预期输出包括 **61,476 条复打记录**、Max 海选第 **8** 和第 **4**、High 仅快测。程序会核验 SHA-256、答卷和手记、计时及用量、赛程、逐局得分、完整榜与异常局敏感性。核分失败时报告差异并检查下载完整性，不能通过改校验清单来消除错误。它不调用 API，也不编译或运行任何选手。

单独运行 `python -B -X utf8 arena.py 15` 只打印方案。到这里已经可以回答“这组记录算得对吗”。下一步先问清用户要本机复打还是新考，不能把核分直接升级到付费考试。

## 复打现成的程序

需要 Windows x64、Git、PowerShell 7、Python 3.12+、w64devkit GCC 16.2.0 和支持 headless 的 DeepSeek Harness。检查会用到 DSH，复打本身不向模型发请求。机器性能、系统负载和调度都可能影响限时对战。

以下步骤会下载、编译并运行外部代码。仅在用户允许的独立环境中执行，先检查源码。推荐在没有个人文件和密钥的受限虚拟机中运行。原版裁判未启用 AppContainer。若只关心历史分数，到上一步即可。

~~~powershell
python -B -X utf8 arena.py 15 check
python -B -X utf8 arena.py 15 prepare
python -B -X utf8 arena.py 15 rehearse
python -B -X utf8 arena.py 15 original
python -B -X utf8 arena.py 15 report
~~~

1. `check` 只报环境缺项。编译器可放在 `.local/w64devkit/bin/g++.exe` 或加入当前终端的 PATH。需要指定可信路径时，用 `python -B -X utf8 setup_arena.py --prepare --compiler "完整的 g++.exe 路径"` 代替 `prepare`，也可指定 `--python` 或 `--dsh`。配置写入本机 `.local/paths.json`。
2. `prepare` 在 `.local/upstream` 获取[固定提交](https://github.com/chen-006/meow-ai-arena/tree/8368186ced430649a8d615022792804e96727209/fight)，编译引擎和 18 个陪练，核对上游榜单。另可用 `python -B -X utf8 verify_records.py --upstream .local/upstream/fight` 逐行核对所附历史计分数据。
3. `rehearse` 用本机回环地址、虚拟密钥、预设回复及模板做演练。它会启动本机 DSH，检查能否建立独立考场、使用指定档位并续接。`original` 让原作复打 384 局。`report` 在 `.local/reports` 生成本机中文成绩单。
4. 对指定公开答卷，先审查 `records/编号/player.cpp` 的系统、文件、进程和网络访问，确认安全并允许执行后再运行下面的示例。可改为 DS-01、DS-02 或 DS-03。

~~~powershell
python -B -X utf8 arena.py 15 replay --entry DS-02 --reviewed
~~~

复打结果单独写入 `.local/replays/DS-02-sample/summary.json`。与同机 `.local/evaluation/DS-00-sample/summary.json` 和已发布的 [DS-02 结果](records/DS-02/sample/summary.json) 比较。`report` 只收录同机原作和本机新考，无需把复打冒充成新考试。

要还原 17 人完整榜，先给 `original` 加 `--full`，再给对应的 `replay` 或 `score` 加 `--full`。新考的完整报告也用 `report --full`。每份要重打 19,980 局，可能需要数小时。中断后用原命令续跑，程序会检查批次，不能混入不匹配的赛程和程序。高负载时请暂停其他工作。

## 新开一次考试

**此步骤真实扣费。** 先核实[官方模型映射与价格](https://api-docs.deepseek.com/zh-cn/quick_start/pricing/)。本次使用的 `deepseek-flash` 当时对应 V4.1 Flash 1214。若映射变化，先向用户说明，不能当作同版本复现。历史三份估算每份 ¥1.00–1.86，耗时约 45–48 分钟，按 45–60 分钟准备。费用随用量、缓存和时段变化，**没有硬性扣费上限**。外层 DSH 的费用另计。

- 先完成原作 384 局对照和离线演练。用户指定并明确同意哪一场，就只开哪一场。DS-01 / DS-02 是 Max，DS-03 是 High。复现整组三次时按编号顺序单开。启动前至少保留 3 GiB 可用内存。不要在判分期间考试。
- 本机主办进程读取 `DEEPSEEK_API_KEY`，网关给考生使用临时本机地址与虚拟密钥。不要把真密钥发到聊天、命令历史、仓库、用户手记或考生工作目录。桌面版已登录不等于子进程可用。外层 DSH 如果不具备权限，请按下节操作。
- **确认后才执行** `python -B -X utf8 arena.py 15 exam --entry DS-01 --paid`。保持终端开启。用户若只问流程，不运行这条。后台任务只跟踪原进程，可用 `python -B -X utf8 arena.py 15 status --json` 看进度与用量。不要重复发起。
- 监考期间不向考生提供策略、参考答案、隐藏地图、其他答卷或追加提示。提前停下时使用原赛叫回提示，接口中断尽量续接同一会话。保留失败、异常和弱成绩。不要换号重抽。
- 交卷后审查 `.local/runs/DS-01/sealed/player.cpp`。确认安全再执行 `python -B -X utf8 arena.py 15 score --entry DS-01 --reviewed`，然后执行 `python -B -X utf8 arena.py 15 report`。如缺失或无法编译，应明确说明原始失败及模板代打情况，不应声称模板分是选手实力。若完整性检查失败，请停止并查明原因。
- 把本机 HTML 路径与异常摘要交给用户。不要上传整个工作目录，特别是 `.local`。

## 外层 DSH 没有权限时

Windows 的受限终端可能看不到本机密钥，或无法为另一个 DSH 建立独立的临时目录。不要为此关闭安全限制。请让 DSH 检查文件并解释步骤，然后由你在本机 `fight` 文件夹里双击 **双击复测.cmd**。

| 选项 | 操作 |
|---|---|
| 0 | 只核对已发布的数据，无需密钥 |
| 1 | 准备环境、离线演练、复打原作 |
| 2 | 确认单个场次后开始付费考试，可在本机窗口隐蔽输入密钥 |
| 3 | 审查后给本机新交卷评分 |
| 4 | 看进度和本机成绩单 |

回车可取消。监考 DSH 可继续协助解释成绩。某一步受到权限限制时，说明具体限制和已完成范围，不声称已复测。

## 可复现性与安全边界

固定原版开赛提示词、公开地图和 18 个陪练，每场独立工作目录、临时目录、DSH_HOME 和会话。45 分钟以前提前结束按原文叫回，60 分钟截止。计时含启动和退出，按本机终止后封存的文件判定。工具只能识别已返回的中断，不能精确扣除每次服务端卡顿。

为兼容 Windows，考场副本的 `build.py` 仅将临时目录改为随机独占创建并继承父目录权限，编译参数与裁判沿用上游版本。监考程序会对新建的 work、tmp 两个考场目录授予当前账户所需权限。DSH 配置关闭网页、子代理与外部指令加载，并限制写入，但不能保证命令行完全无法跨目录读取或联网。严格闭卷需要另行隔离文件和网络。

开发者可在 `fight` 运行 `python -B -X utf8 -m unittest -v test_lab test_entry test_records` 检查入口、计时、假网关和记录校验。测试不会向真实参赛模型发请求。

[回到本期](README.md) · [查看数据结构](records/)
