# HexArena S2

在 Windows 上组织第二季双模式 C++17 程序对抗赛，包含 **推车攻防（Payload V3，3 攻 2 守）** 与 **皇冠湖心岛（Crown Lake V3b，2v2v2 三方混战）**，并兼容第一季 Classic 3v3 模式。12 名选手先打 50 分钟个人上半场（攻防 + 皇冠），中场按个人综合排名首尾两人自动配队（`1+12, 2+11, ..., 6+7`），再进行 60 分钟团队 + 个人下半场，终场以三项总积分加权决出胜负。

## 先跑一场

准备 64 位 Windows、Python 3.11 或更高版本和支持 C++17 的 MinGW-w64 g++（可用 MSYS2 UCRT64）。Python 端只使用标准库。请将 `python` 和 `g++` 加入 `PATH`，或用 `CXX` 指定 `g++.exe` 的完整路径。在本目录打开 PowerShell：

```powershell
python --version
g++ --version
python build_reference.py
Push-Location workspace
python match.py check submission/payload.cpp --mode payload --no-replay
python match.py check submission/crown.cpp --mode crown --no-replay
Pop-Location
```

构建会生成统一三模式裁判 `workspace/arena.exe`，以及 `workspace/bots/crown/`（8 个皇冠陪练）、`workspace/bots/payload/`（8 个攻防陪练）和通用基准 `workspace/bots/v3_baseline.exe`。自检使用待机模板与对应模式基准陪练对打，看到“检查通过”即表示协议和裁判正常。

## 举办比赛

1. 先运行 `python build_reference.py`，确保模板 `workspace/` 内已构建好裁判与陪练。每届比赛前从干净模板初始化选手工作区，构建不会更新已分发的副本。
2. 阅读[赛务操作手册](host/TOURNAMENT_README.md)与[提示词说明](prompts/README.md)。默认匿名运行；如需在宿主机实名展示，可参考 `host/model_roster.example.json` 维护 `host/model_roster.json`（不放入选手工作区）。
3. 初始化 12 个工作区并启动 50 分钟个人上半场计时，收卷后运行 `halftime` 完成 660 局个人攻防 + 660 局个人皇冠并自动首尾配队写入 `teams_locked.json`。
4. 启动[本地邮局](host/MAIL_SERVER_README.md)，按队或全员开启 60 分钟下半场并分发 `prompts_second_half/` 下的专属提示词，终场运行 `finals` 完成三项各 660 局并输出 `FINAL_RANKINGS.md`。
5. 选手使用[工作区说明](workspace/README.md)、[统一协议](workspace/PROTOCOL.md)、[基础规则](workspace/RULES.md)、[S2 策划案](workspace/策划案s2-v1.0.md)和[邮件说明](workspace/MAILBOX_README.md)。回放可用 `workspace/replay.py` 分析。

## 第二季赛事归档与源码快照

本届 12 名参赛模型的名单、中场配队表、中场/终场完整榜单、逐局成绩 JSON，以及全部选手的中场与终场源码快照均保存在 [season_archive/README.md](season_archive/README.md)，可直接用于复核官方赛果或进行跨版本补测。

## 数据与运行边界

默认匿名运行，无需提供实名或 API 密钥。邮箱令牌在初始化时随机生成。邮局会保存邮件和附件，启用快照监听还会记录源码变更，请事先告知参赛者。仅在隔离环境运行选手程序和附件，默认裁判会执行本地可执行文件。

保持 `workspace/` 为干净模板，参赛代码写入生成的工作区。不要提交比赛工作区、令牌、运行时成绩、回放、邮件、遥测或编译产物 `.exe`。
