# HexArena 3v3 赛务操作

## 单人赛

先运行 `python build_reference.py`，在默认工作区构建裁判和八个官方陪练。在宿主机维护 `host/model_roster.json`，可参考 `model_roster.example.json`。使用 `"1": "ModelName"` 或 `"1": {"model": "ModelName", "guest": true}`。未提供文件时保持匿名。该文件与初始化生成的主办方参赛配置都应放在选手工作区根目录之外。

```powershell
python host/init_workspaces.py --dest-dir solo_workspaces --format solo-only --count 6
python host/tournament.py --workspaces-dir solo_workspaces --out-dir host/solo_run clock --phase first
python host/tournament.py --workspaces-dir solo_workspaces --out-dir host/solo_run halftime
python host/tournament.py --workspaces-dir solo_workspaces --out-dir host/solo_run clock --phase second
python host/tournament.py --workspaces-dir solo_workspaces --out-dir host/solo_run finals
```

每份工作区有 `START_PROMPT.txt`，其中包含实际参赛编号。正式选手收到名次衔接及 50/50 说明，嘉宾收到单人赛规则。单人赛上半场默认 50 分钟、中场赛后下半场默认 30 分钟（不跑下半场时可直接运行 `finals`）。选手控制三个席位，提交 `submission/solo.cpp`，或在 `submission/teams.json` 的 `solo.programs` 登记三个文件。单人赛工作区无邮箱配置也可以开发、自测、收卷和归档。

中场 `halftime` 读取 `snapshots/solo/`，先将匿名成绩与相关回放分发至各工作区的 `halftime/` 并生成下半场 Prompt `prompts_second_half/<编号>.txt`，再在宿主机 `halftime/` 中应用实名。终场 `finals` 优先读取下半场快照 `snapshots/second_half/`，未跑下半场或编译失败时回退到上半场 `snapshots/solo/`。先将完整匿名成绩、ELO 和全部回放分发至各工作区的 `solo_results/`，同时生成 `host/solo_run/solo_reference/`。参考包保留嘉宾的匿名成绩与回放。`host/team_seed_ranks.json` 导出正式名单与重排后的 `1..N` 名次，保持原选手编号。可用 `--team-seed-ranks` 另指定输出文件。随后仅在宿主机的 `finals/` 中对回放 `PLAYER`、系列赛清单和成绩表应用实名。结果 JSON 的 `player_ids`（或匿名表的 `members`）保留编号供跨赛制关联。

### 逐人错峰开表与合并复盘

同一届错峰单人赛共用一个 `--out-dir`。每批选手分别启动 `clock --phase first --player`，中场赛后可继续用 `clock --phase second --player` 错峰（或不传 `--player` 全场统一）开启 30 分钟下半场。独立终端可同时跑不同批次。`--phase first` 默认 50 分钟，到点只收该批提交到 `snapshots/solo/<编号>/`；`--phase second` 默认 30 分钟，保留每位选手原有的上半场开赛时间，到点只收该批提交到 `snapshots/second_half/<编号>/`。宿主机钟表保存在 `host/solo_run/clock_config.json` 的 `per_player`。所有选手完成后，再用不带 `--player` 的 `halftime` 和 `finals` 统一结算。不传 `--player` 的 `clock` 仍可用于全场统一开表。

```powershell
# 第一批，另开终端启动对应的快照监听
python host/tournament.py --workspaces-dir solo_workspaces --out-dir host/solo_run clock --phase first --player 1
python host/snapshot_watcher.py --workspaces-dir solo_workspaces --session-id solo-wave-1 --player 1 --clock-config host/solo_run/clock_config.json

# 第二批，可以在另一天开场
python host/tournament.py --workspaces-dir solo_workspaces --out-dir host/solo_run clock --phase first --player "2,3"
python host/snapshot_watcher.py --workspaces-dir solo_workspaces --session-id solo-wave-2 --player "2,3" --clock-config host/solo_run/clock_config.json

# 全部完成上半场后运行单人中场赛，再开启 30 分钟下半场（同样支持 --player 错峰或全场统一）
python host/tournament.py --workspaces-dir solo_workspaces --out-dir host/solo_run halftime
python host/tournament.py --workspaces-dir solo_workspaces --out-dir host/solo_run clock --phase second --player "1,2"

python host/export_timeline.py --workspaces-dir solo_workspaces --session-id solo-wave-1 --session-id solo-wave-2 --clock-config host/solo_run/clock_config.json --series-dir host/solo_run/halftime --series-dir host/solo_run/finals --out host/solo_review
```

监听可用 Ctrl+C 停止，恢复时沿用同一个 `--session-id`，后续快照会追加到原会话。也可让各批监听共用一个会话，导出时只传一次该会话编号。监听优先读选手工作区钟表，通过 `--clock-config` 提供宿主机备用配置。合并导出优先取宿主机 `per_player` 中的开赛时间，再读各工作区钟表。全局时间可作回退。

合并时间轴按每位选手自己的上半场 `S+00:00` 至 `S+50:00`、中场、下半场 `S2+00:00` 至 `S2+30:00` 顺序排列，并保留原始带时区时间戳。赛前、中场间隙及收卷后的开发记录仍保存在源流水，中场官方系列赛标为「中场」，终场官方系列赛标为「赛后」。`timeline.json` 的 `player_start_times` 与 `player_second_half_start_times` 给出选手上下半场开表时间，每条源码快照注明来源 `session_id`。

## 纯团队赛

### 从模板新建工作区

单人赛终场结算后，按正式编号生成全新的团队赛工作区。主办方可在规划前将每人自己的单人赛提交源码复制到同编号的新工作区，保留新生成的 teams.json、计时和邮箱配置。邮局在独立终端持续运行。

```powershell
python host/init_workspaces.py --dest-dir team_workspaces --format team-only --team-reference host/solo_run/solo_reference
python host/mail_server.py --scan-root team_workspaces --tournament-dir host/team_run
```

正式开表前，手动发放[独立规划提示词](../prompts/00_赛前_团队赛规划.txt)，预留约 15 分钟。在同一工作区新开对话，发放 START_PROMPT.txt 并开表。

已有正式名次时，初始化默认采用正式名单发工作区。若另选排名文件，初始化、邮局、赛务使用同一个 `--team-seed-ranks`。联调或独立团队赛可无正式排名，未载入时不启用工资帽。

```powershell
python host/tournament.py --workspaces-dir team_workspaces --out-dir host/team_run clock --phase first
python host/tournament.py --workspaces-dir team_workspaces --out-dir host/team_run form-teams
python host/tournament.py --workspaces-dir team_workspaces --out-dir host/team_run halftime
python host/tournament.py --workspaces-dir team_workspaces --out-dir host/team_run clock --phase second
python host/tournament.py --workspaces-dir team_workspaces --out-dir host/team_run finals
```

- 上半场 60 分钟。每人可以申报一支或两支三人队，锁队前随时可修改。队友影响很大，请谨慎组队。选手用 `python mail.py team-status` 随时只读查看自己队名的申报结果。
- 三人须互认相同组合与队名。同一三人组只计一次。参加两队时，另外四名队友必须互不相同。工资帽计算正式三人名次之和，必须至少为 `N + 3`。`1 + 2 + N` 通过，`1 + 2 + (N - 1)` 失败。两支互认队共享同一对队友时，先按组合的选手编号排序并接受先序队，后序队判失败。
- 三方申报顺序一致时依该顺序分配 0/1/2 号位。顺序不一致及自动混编野队回退编号升序。自动混编与 `--manual-team 1,2,3` 均需通过工资帽与队友校验。
- 中场先生成匿名 `halftime/` 包和下半场 Prompt，再改写宿主机留存。默认投递与选手队伍有关的回放，可加 `--all-replays`。团队成员用 `Polar_p1` 一类标识，宿主机实名后为 `Polar_ModelName`。团队终场也先分发匿名 `team_results/`。
- 下半场独立 40 分钟，从实际开场时间重算。`clock` 在 `--out-dir` 写赛务钟表，可用 `--no-broadcast` 离线收卷。`--minutes` 与 `--speed` 可用于调试。
- **团队赛地图与赛程**：团队中场赛与终场团队赛默认使用 `riverside` 与 `crosshair` 两张新地图，两两队伍之间在两张地图上分别打 1 轮 3 局系列赛（逐局换边，第二张图互换先手，每对共 6 局）。`halftime` 可用 `--maps`、`--seeds` 覆盖，`finals` 可用 `--team-maps`、`--team-seeds` 覆盖（如 `--maps default --seeds 4`）。陪练互打缓存（`sparring_cache/`）按地图与地图文件内容哈希独立索引。
- 中场与各终场均包含官方 `baseline` 等陪练的 ELO 校准对局（在同批赛程地图上运行）。按裁判局序、K=32 计算，平移使 baseline 为 0。积分与单项名次按正式对局结算；校准局在对局明细中单独标注。`both` 保留在同场组织中场团队赛及终场团队和个人赛的能力。

## 最终综合榜

```powershell
python host/tournament.py final-ranking --solo-results host/solo_run/finals/results.json --team-results host/team_run/finals/results.json --out host/final_ranking
```

最终榜只统计正式选手，保留个人 ELO、最佳团队名与该队 ELO。最终总分为 `0.5 × 个人 ELO + 0.5 × 最佳团队 ELO`。命令输出 Markdown 和 JSON。

## 遥测及回放

```powershell
python host/snapshot_watcher.py --workspaces-dir solo_workspaces --session-id solo-round
python host/export_timeline.py --workspaces-dir solo_workspaces --session-id solo-round --clock-config host/solo_run/clock_config.json --series-dir host/solo_run/finals --out host/solo_review
```

单人赛使用 `S+MM:SS`，团队赛使用 `H1`、`HT` 和 `H2`。导出保留原始时区时间戳，可用 `--h1-start`（旧名 `--start-time`）、`--halftime-start`、`--h2-start` 覆盖。纯官方陪练对战仅留在测试流水。首胜矩阵要求证据确认选手自己的程序参战，实席混编的胜场附 `[团队:队名]`。旧流水缺少实际席位的记录可用 `--match-attribution` 提供主办方已核实的归属 JSON。默认读遥测会话目录中的 `match_attribution.json`。单人赛不需启动邮局。

```powershell
python host/tournament.py --workspaces-dir team_workspaces --out-dir host/team_run check-source
python workspace/replay.py series host/team_run/halftime/replays/series_0.json
```

裁判默认使用常规运行模式。显式传 `--sandbox appcontainer` 才动态加载对应 Windows API。报障时保留命令、失败阶段和原始 Win32/HRESULT。严禁选手搭建第三方模拟裁判替代官方 `match.py` / `arena.exe`。官方裁判异常须立即报障。

清空上场邮局状态前先停止邮局，使用与运行服务相同的 `--scan-root`、`--data-dir` 和端口。运行 `python host/mail_server.py --scan-root team_workspaces clear-mail --force`。
