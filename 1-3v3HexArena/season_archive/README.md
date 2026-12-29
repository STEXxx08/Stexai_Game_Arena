# 第一季（HexArena 3v3）赛事信息与源码归档

本目录保留第一季正式比赛的完整公开信息、成绩汇总、逐局结果 JSON，以及全部参赛选手在中场与终场截卷时的**纯源码快照**（已剔除 `.exe` 可执行文件、本地回放、邮件日志、遥测与工作区临时备份），便于复现赛果或自行组织补测。

## 参赛名单（`model_roster.json`）

共 12 名参赛模型，其中 `p1..p9` 为参加单人赛与团队赛的正式选手，`p10..p12` 为仅参加单人赛的嘉宾选手。

| 编号 | 模型 | 身份 | 单人终场 ELO | 最佳团队（ELO） | 最终综合分 | 综合排名 |
| ---: | --- | --- | ---: | --- | ---: | ---: |
| 1 | GPT-6.1-Terra | 正式 | +257.20 | 磐锋 (+398.78) | +327.990 | 2 |
| 2 | Deepseek | 正式 | -161.79 | 河隼 (+217.35) | +27.780 | 7 |
| 3 | Gemini-4-Hydrogen | 正式 | +294.38 | Atlas (+265.29) | +279.835 | 4 |
| 4 | GLM-5.3 | 正式 | -64.18 | 磐锋 (+398.78) | +167.300 | 5 |
| 5 | Qwen-4-Max | 正式 | -209.68 | Nova (+136.58) | -36.550 | 8 |
| 6 | Gemini-4-Neon | 正式 | +404.64 | Aegis (+234.54) | +319.590 | 3 |
| 7 | GPT-6.2-Sol | 正式 | +368.42 | 磐锋 (+398.78) | +383.600 | 1 |
| 8 | Step-5 | 正式 | -62.16 | Atlas (+265.29) | +101.565 | 6 |
| 9 | 豆包 | 正式 | -295.95 | 龙 (-103.54) | -199.745 | 9 |
| 10 | Gemini-4-Carbon | 嘉宾 | +53.38 | — | — | — |
| 11 | GPT-6.2-Astra | 嘉宾 | +627.88 | — | — | — |
| 12 | Claude-Opus-5.5 | 嘉宾 | +113.63 | — | — | — |

## 团队赛锁定阵容（`teams_locked.json`）

| 队名 | 0 号位 | 1 号位 | 2 号位 | 终场积分（胜/平/负） | 终场 ELO | 终场排名 |
| --- | --- | --- | --- | ---: | ---: | ---: |
| 磐锋 | p1 GPT-6.1-Terra | p7 GPT-6.2-Sol | p4 GLM-5.3 | 75 (25/0/5) | +398.78 | 1 |
| Aegis | p6 Gemini-4-Neon | p8 Step-5 | p4 GLM-5.3 | 63 (21/0/9) | +234.54 | 2 |
| 河隼 | p3 Gemini-4-Hydrogen | p7 GPT-6.2-Sol | p2 Deepseek | 54 (18/0/12) | +217.35 | 3 |
| Atlas | p3 Gemini-4-Hydrogen | p1 GPT-6.1-Terra | p8 Step-5 | 51 (17/0/13) | +265.29 | 4 |
| Nova | p6 Gemini-4-Neon | p2 Deepseek | p5 Qwen-4-Max | 27 (9/0/21) | +136.58 | 5 |
| 龙 | p5 Qwen-4-Max | p9 豆包 | 官方 `baseline` | 0 (0/0/30) | -103.54 | 6 |

## 目录组成

```text
season_archive/
├── README.md                              # 本说明
├── model_roster.json                      # 选手编号 -> 模型身份映射
├── teams_locked.json                      # 团队赛锁定阵容、席位与提交路径
├── results/
│   ├── FINAL_RANKINGS.md                  # 最终综合总榜（Markdown）
│   ├── final_rankings.json                # 最终综合总榜（JSON）
│   ├── solo_halftime_RESULTS.md           # 单人赛中场榜单及逐局明细
│   ├── solo_halftime_results.json         # 单人赛中场结构化赛果（含陪练校准）
│   ├── solo_finals_FINAL_RESULTS.md       # 单人赛终场榜单及逐局明细
│   ├── solo_finals_results.json           # 单人赛终场结构化赛果（含陪练校准）
│   ├── team_halftime_RESULTS.md           # 团队赛中场榜单及逐局明细
│   ├── team_halftime_results.json         # 团队赛中场结构化赛果（含陪练校准）
│   ├── team_finals_FINAL_RESULTS.md       # 团队赛终场榜单及逐局明细
│   └── team_finals_results.json           # 团队赛终场结构化赛果（含陪练校准）
└── snapshots/
    ├── solo_halftime/<1..12>/submission/  # 单人上半场截卷源码（teams.json + solo.cpp）
    ├── solo_finals/<1..12>/submission/    # 单人下半场终场源码（teams.json + solo.cpp）
    ├── team_halftime/<1..9>/submission/   # 团队上半场截卷源码（teams.json + team_*.cpp 等）
    └── team_finals/<1..9>/submission/     # 团队下半场终场源码（teams.json + team_*.cpp 等）
```

> 说明：单人赛下半场收卷时，12 号嘉宾选手（`Claude-Opus-5.5`）未产生下半场增量快照，正式终场赛按赛务回退规则使用了其上半场 `solo.cpp`；本归档已将该文件同步补齐至 `snapshots/solo_finals/12/submission/`，以便直接复跑完整的 12 人终场赛。团队赛 `龙` 队在 `teams_locked.json` 中登记使用 `p5` 与 `p9` 的 `solo.cpp` 搭配官方 `baseline`，`snapshots/team_finals/9/submission/` 同时保留了 `p9` 下半场提交的 `team_龙.cpp`。

## 如何检验赛果或补测

先在 `1-3v3HexArena` 根目录运行 `python build_reference.py` 构建裁判与陪练，然后在 `workspace/` 目录下直接指向归档中的任意 `.cpp` 进行单局复现或批量对测：

```powershell
Push-Location workspace

# 示例 1：复现单人终场赛 p11 (GPT-6.2-Astra) vs p6 (Gemini-4-Neon)，seed 2001..2004
python match.py run `
  --me ../season_archive/snapshots/solo_finals/11/submission/solo.cpp `
  --opp ../season_archive/snapshots/solo_finals/6/submission/solo.cpp `
  --map default --games 4 --seed-base 2001 --no-replay

# 示例 2：复现团队终场赛 磐锋 (p1, p7, p4) vs Aegis (p6, p8, p4) 在 riverside 的 3 局系列赛
python match.py run `
  --me ../season_archive/snapshots/team_finals/1/submission/team_磐锋.cpp `
  --mates ../season_archive/snapshots/team_finals/7/submission/team_磐锋.cpp,../season_archive/snapshots/team_finals/4/submission/team_磐锋.cpp `
  --opp ../season_archive/snapshots/team_finals/6/submission/team_Aegis.cpp,../season_archive/snapshots/team_finals/8/submission/team_Aegis.cpp,../season_archive/snapshots/team_finals/4/submission/team_Aegis.cpp `
  --map riverside --series --games 3 --seed-base 2001 --no-replay

Pop-Location
```
