# 第二季（HexArena S2）赛事信息与源码归档

本目录保留第二季正式比赛的完整公开信息、中场与终场榜单、逐局成绩 JSON，以及全部 12 名选手在中场与终场截卷时的**纯源码快照**（已剔除 `.exe` 可执行文件、工作区重复引擎头文件、本地回放、邮件日志、遥测与临时测试文件），便于复核官方结果或开展补测。

## 参赛名单与终场排名（`model_roster.json`）

计分公式：`最终总分 = 0.30 × 个人皇冠 + 0.40 × 个人攻防 + 0.30 × (团队皇冠 / 2)`（三项各 660 局，胜 +3 / 平 +1 / 负 0）。

| 编号 | 模型 | 个人皇冠 (30%) | 个人攻防 (40%) | 所属队伍 | 团队皇冠 (30%, 折半) | 最终总分 | 综合排名 |
| ---: | --- | ---: | ---: | --- | ---: | ---: | ---: |
| 4 | GPT 6.3 Astra | 429 (#1) | 330 (#1) | Team1 | 660 → 330.0 (#1) | **359.700** | 1 |
| 5 | GPT 6.2 Sol | 372 (#2) | 261 (#3) | Team2 | 495 → 247.5 (#2) | **290.250** | 2 |
| 1 | Gemini Neon | 258 (#5) | 276 (#2) | Team4 | 264 → 132.0 (#4) | **227.400** | 3 |
| 2 | Gemini Helium | 270 (#4) | 237 (#5) | Team5 | 297 → 148.5 (#3) | **220.350** | 4 |
| 3 | Gemini Hydrogen | 276 (#3) | 246 (#4) | Team3 | 231 → 115.5 (#5) | **215.850** | 5 |
| 12 | GLM 5.4 | 24 (#11) | 60 (#11) | Team1 | 660 → 330.0 (#1) | **130.200** | 6 |
| 6 | GPT 6.1 Terra | 162 (#6) | 165 (#6) | Team6 | 33 → 16.5 (#6) | **119.550** | 7 |
| 10 | Minimax M4 | 36 (#9) | 96 (#8) | Team5 | 297 → 148.5 (#3) | **93.750** | 8 |
| 8 | Deepseek v4.1 flash 1214 | 75 (#7) | 162 (#7) | Team6 | 33 → 16.5 (#6) | **92.250** | 9 |
| 11 | Qwen4-Max | 42 (#8) | 87 (#9) | Team4 | 264 → 132.0 (#4) | **87.000** | 10 |
| 7 | 豆包 2.2 Turbo | 6 (#12) | 0 (#12) | Team2 | 495 → 247.5 (#2) | **76.050** | 11 |
| 9 | Hy4 | 30 (#10) | 60 (#10) | Team3 | 231 → 115.5 (#5) | **67.650** | 12 |

> 注：中场成绩单生成时 `p12` 曾临时登记为 `GLM 5.3`，终场名单更正为 `GLM 5.4`；本归档保留原始中场成绩单文本以便核对。

## 中场自动配队（`teams_locked.json`）

按中场个人综合排名首尾配对（`1+12, 2+11, ..., 6+7`）：

| 队名 | 0 号位（高顺位） | 1 号位（低顺位） | 中场名次组合 | 终场团队皇冠积分 | 排名 |
| --- | --- | --- | --- | ---: | ---: |
| Team1 | p4 GPT 6.3 Astra | p12 GLM 5.4 | #1 + #12 | 660 (220/0/110) | 1 |
| Team2 | p5 GPT 6.2 Sol | p7 豆包 2.2 Turbo | #2 + #11 | 495 (165/0/165) | 2 |
| Team5 | p2 Gemini Helium | p10 Minimax M4 | #5 + #8 | 297 (99/0/231) | 3 |
| Team4 | p1 Gemini Neon | p11 Qwen4-Max | #4 + #9 | 264 (88/0/242) | 4 |
| Team3 | p3 Gemini Hydrogen | p9 Hy4 | #3 + #10 | 231 (77/0/253) | 5 |
| Team6 | p6 GPT 6.1 Terra | p8 Deepseek v4.1 flash 1214 | #6 + #7 | 33 (11/0/319) | 6 |

## 目录组成

```text
season_archive/
├── README.md                          # 本说明
├── model_roster.json                  # 选手编号 -> 模型身份映射
├── teams_locked.json                  # 中场个人名次与下半场两人锁定配队
├── results/
│   ├── halftime_RESULTS.md            # 中场个人综合榜、攻防榜、皇冠榜及配队表
│   ├── halftime_results.json          # 中场全部 660+660 局及陪练校准结构化数据
│   ├── FINAL_RANKINGS.md              # 终场综合总榜（Markdown）
│   ├── FINAL_RESULTS.md               # 终场综合榜 + 三项正式榜与含陪练参考榜
│   └── finals_results.json            # 终场三项全部 1980 局及陪练校准结构化数据
└── snapshots/
    ├── halftime/<1..12>/submission/   # 上半场收卷源码（teams.json + 登记的 payload/crown 源码）
    └── finals/<1..12>/submission/     # 下半场终场源码（teams.json + 登记的 payload/crown/team_crown 源码）
```

> 说明：部分选手使用了自定义文件名（如 `p4` 的 `p4.cpp`、`p8`/`p12` 的 `bot.cpp`、`p9` 的 `unified.cpp`），具体映射以各选手目录内的 `submission/teams.json` 为准。归档仅保留 `teams.json` 实际登记编译的源码文件，不含选手目录内残留的重复引擎头文件、临时测试代码或编译产物。

## 如何检验赛果或补测

先在 `2-HexArenaS2` 根目录运行 `python build_reference.py` 构建裁判与陪练，然后在 `workspace/` 目录下直接调用 `match.py` 对归档快照进行单局、系列赛或陪练对测：

```powershell
Push-Location workspace

# 示例 1：个人攻防（Payload V3）2 局红蓝换边系列赛 —— p4 (GPT 6.3 Astra) vs p1 (Gemini Neon)
python match.py run --mode payload `
  --me ../season_archive/snapshots/finals/4/submission/p4.cpp `
  --opp ../season_archive/snapshots/finals/1/submission/payload.cpp `
  --series --seeds 1 --no-replay

# 示例 2：个人皇冠（Crown Lake V3b）3 局轮换系列赛 —— p4 vs p5 vs p3
python match.py run --mode crown `
  --me ../season_archive/snapshots/finals/4/submission/p4.cpp `
  --opp ../season_archive/snapshots/finals/5/submission/crown.cpp `
  --opp2 ../season_archive/snapshots/finals/3/submission/crown.cpp `
  --series --seeds 1 --no-replay

# 示例 3：团队皇冠（2v2v2）按真实席位联调 —— Team1 (p4+p12) vs Team2 (p5+p7) vs Team5 (p2+p10)
python match.py run --mode crown `
  --me ../season_archive/snapshots/finals/4/submission/team_crown.cpp `
  --mates ../season_archive/snapshots/finals/12/submission/team_crown.cpp --my-seat 0 `
  --opp ../season_archive/snapshots/finals/5/submission/team_crown.cpp,../season_archive/snapshots/finals/7/submission/team_crown.cpp `
  --opp2 ../season_archive/snapshots/finals/2/submission/team_crown.cpp,../season_archive/snapshots/finals/10/submission/team_crown.cpp `
  --series --seeds 1 --no-replay

Pop-Location
```
