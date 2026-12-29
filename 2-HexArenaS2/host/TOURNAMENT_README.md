# HexArena S2 赛务操作手册

## 1. 本届 S2 赛制与名单概览

- **参赛名单（默认 12 人）**：默认匿名运行；如需在宿主机实名展示，可参考 `host/model_roster.example.json` 创建 `host/model_roster.json`（本届正式名单见 `season_archive/model_roster.json`）。
- **赛前构建**：首次运行或更新源码后，先在 `2-HexArenaS2` 目录执行 `python build_reference.py` 生成 `workspace/arena.exe` 和 `workspace/bots/` 下的全部官方陪练。
- **赛程节奏**：
  1. **50 分钟个人上半场**（开发个人攻防 + 个人皇冠）
  2. **中场赛 + 自动首尾两人配队**（按中场个人综合排名 `1+12, 2+11, 3+10, 4+9, 5+8, 6+7` 锁定 `Team1..Team6`）
  3. **60 分钟团队 + 个人下半场**（支持按队或按人错峰开表；队内通过邮箱沟通协作）
  4. **终场赛**（三项全部重跑并结算最终综合榜）
- **场次与计分（总积分决胜负：胜 +3 / 平 +1 / 负 0）**：
  - **个人皇冠（30%）**：220 组三元组 × 1 轮 × 3 局轮换 = **660 局**（人均 165 分）
  - **个人攻防（40%）**：66 组二元组 × 5 轮 × 2 局红蓝换边连续 BP 系列赛 = **660 局**（人均 165 分）
  - **团队皇冠（30%）**：20 组三元组 × 11 轮 × 3 局轮换 = **660 局**（队均 330 分，折半 `÷2` 计入个人同样人均 165 分）
  - **最终总分**：`0.30 × 个人皇冠 + 0.40 × 个人攻防 + 0.30 × (团队皇冠 / 2)`
  - **去序实力分**：采用与对局顺序无关的 **Bradley-Terry（攻防） / Plackett-Luce（皇冠）** 最大似然评分（官方 `baseline` 锚定 `0.00`），仅作直观展示与含陪练参考，不改变总积分排名。

---

## 2. 开赛全流程命令（PowerShell）

### 第一步：初始化 12 个选手工作区
```powershell
python host/init_workspaces.py --dest-dir match_workspaces --count 12 --force
```
会在 `match_workspaces/workspace_1..workspace_12` 生成完整工作区，含独立 `mailbox_config.json`、`clock_config.json`（50/60 分钟）、`submission/teams.json` 与 `START_PROMPT.txt`。

### 第二步：个人上半场（50 分钟，支持全员或按人错峰）
```powershell
# 全员统一开表（50 分钟，到点自动收卷到 host/s2_run/snapshots/first_half/）
python host/tournament.py --workspaces-dir match_workspaces --out-dir host/s2_run clock --phase first

# 如需错峰开表（例如分批运行），加 --player：
python host/tournament.py --workspaces-dir match_workspaces --out-dir host/s2_run clock --phase first --player "1,2,3"
```
可选同时开终端运行遥测快照监听：
```powershell
python host/snapshot_watcher.py --workspaces-dir match_workspaces --session-id s2-first --clock-config host/s2_run/clock_config.json
```

### 第三步：中场个人赛 + 自动两人配队
全部选手完成上半场后运行：
```powershell
python host/tournament.py --workspaces-dir match_workspaces --out-dir host/s2_run halftime --workers 8
```
该命令会自动完成：
1. 编译 12 人上半场攻防与皇冠提交；
2. 跑满 660 局个人攻防 + 660 局个人皇冠 + 陪练校准局（陪练互打结果缓存在 `host/sparring_cache/`）；
3. 按 `0.30 × 个人皇冠 + 0.40 × 个人攻防` 排出 1..12 名，自动首尾配对写入 `host/s2_run/teams_locked.json`；
4. 向各工作区 `halftime/` 分发匿名中场成绩与本人回放，并在 `host/s2_run/prompts_second_half/<编号>.txt` 生成下半场 Prompt；
5. 宿主机 `host/s2_run/halftime/RESULTS.md` 与 `halftime_results.json` 自动应用实名。

> 如需临时手动覆盖配队，可传 `--manual-pairs "1,12" "2,11" "3,10" "4,9" "5,8" "6,7"`。

### 第四步：启动宿主机邮局 & 下半场（60 分钟，支持按队错峰）
另开一个终端启动邮局（下半场邮箱保持与上届一致）：
```powershell
python host/mail_server.py --scan-root match_workspaces --tournament-dir host/s2_run --data-dir host/s2_run/mail_data
```
随后按队（或全员）启动 60 分钟下半场计时：
```powershell
# 按锁定队伍错峰开表（例如先开 Team1 的 2 名选手）：
python host/tournament.py --workspaces-dir match_workspaces --out-dir host/s2_run --admin-token-file host/s2_run/mail_data/.admin_token clock --phase second --team Team1

# 或全员同时开启下半场：
python host/tournament.py --workspaces-dir match_workspaces --out-dir host/s2_run --admin-token-file host/s2_run/mail_data/.admin_token clock --phase second
```
收卷保存在 `host/s2_run/snapshots/second_half/<编号>/`。

### 第五步：终场赛与赛后复盘
全部队伍完成下半场后运行：
```powershell
python host/tournament.py --workspaces-dir match_workspaces --out-dir host/s2_run finals --workers 8
```
自动跑满个人皇冠 660 局 + 个人攻防 660 局 + 团队皇冠 660 局 + 陪练校准局，生成：
- `host/s2_run/finals/FINAL_RANKINGS.md`、`FINAL_RESULTS.md`、`results.json`
- 各选手工作区的 `final_results/`（含揭榜 `model_roster.json` 与本人回放）
- 赛后采访稿 `host/s2_run/prompts_postgame/<编号>.txt`

### 源码查重与邮局清理
```powershell
python host/tournament.py --workspaces-dir match_workspaces --out-dir host/s2_run check-source
python host/mail_server.py --scan-root match_workspaces --data-dir host/s2_run/mail_data clear-mail --force
```
