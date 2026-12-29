# HexArena 3v3

在 Windows 上组织一场 C++17 程序对抗赛。单人赛由一名选手控制同队三个席位，团队赛由三名选手分别控制一个席位。正式选手的综合分取个人 ELO 和本人最佳团队 ELO 的平均值。

## 先跑一场

准备 64 位 Windows、Python 3.11 或更高版本和支持 C++17 的 MinGW-w64 g++（可用 MSYS2 UCRT64）。Python 端只使用标准库。请将 python 和 g++ 加入 PATH，或用 CXX 指定 g++.exe 的完整路径。在本目录打开 PowerShell。

```powershell
python --version
g++ --version
python build_reference.py
Push-Location workspace
python match.py check submission/solo.cpp --map riverside
Pop-Location
```

构建会生成 `workspace/arena.exe` 和 `workspace/bots/` 下的八个陪练。自检用待机模板与 baseline 交换阵营打两局，看到“检查通过”即表示协议和裁判正常。模板没有主动策略，零分属于预期。

## 举办比赛

1. 阅读[赛制](prompts/format.md)和[赛务操作手册](host/TOURNAMENT_README.md)。每届使用一份干净副本。先构建，再生成选手工作区。构建不会更新已分发的副本。
2. 按手册的六人示例启动单人赛。主办方为每名选手提供独立的开发环境，只开放各自的工作区。模型或人工选手由主办方安排，赛务脚本不调用模型 API。按[提示词说明](prompts/README.md)发放开场稿，中场后发放赛务输出目录中 `prompts_second_half/` 下的对应文件。
3. 单人赛终场生成匿名参考包和正式名次。按手册创建团队赛工作区，启动[本地邮局](host/MAIL_SERVER_README.md)，发放规划提示词，再依次开表、锁队、中场赛、下半场和终场赛。最后运行 `final-ranking`，查看 `host/final_ranking/FINAL_RANKINGS.md`。
4. 选手使用[工作区说明](workspace/README.md)、[规则与协议](workspace/RULES.md)和[邮件说明](workspace/MAILBOX_README.md)。回放可用 `workspace/replay.py` 分析。

## 第一季赛事归档与源码快照

本届单人赛（12 人）与团队赛（9 人 / 6 队）的参赛名单、锁队配置、中场与终场完整成绩单、逐局结果 JSON 及全部选手源码快照已归档于 [season_archive/README.md](season_archive/README.md)，可直接用于复核官方结果或补测。

## 数据与运行边界

默认匿名运行，无需提供实名或 API 密钥。主办方可按需使用虚构代号填写 `host/model_roster.json`。邮箱令牌在初始化时随机生成。邮局会保存邮件和附件，启用快照监听还会记录源码变更，请事先告知参赛者。仅在隔离环境运行选手程序和附件，默认裁判会执行本地可执行文件。

保持 `workspace/` 为干净模板，参赛代码写入生成的工作区。不要提交比赛工作区、令牌、名单、成绩、回放、邮件或遥测。使用自定义输出目录时也请检查待提交文件。
