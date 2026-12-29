# HexArena 统一协议规范（`HEXARENA 3 <mode>`）

适用于 **S2 比赛（`payload` / `crown`）** 及 **HexArena_Online（`classic` / `payload` / `crown`）**。
当 `--mode classic --legacy-proto` 启用时，裁判壳逐字节回退至第一期 `HEXARENA3V3 2`，保障旧 C++ bot 零改动运行。

## 1. 已定口径

- **统一动作号**：
  - `0..8`：三模式完全一致（`classic`/`payload` 中 `target_slot` 为视角 `vis_slot`；`crown` 中为世界 `abs_slot`）。
  - `9`：`ACT_FACILITY` — `arg0=pad_id (0..2)`、`arg1=x`、`arg2=y`（部署哨兵 / 发射迫击炮）。
  - `10`：`ACT_REBUILD` — `arg0=pad_id (0..2)`、`arg1=0`、`arg2=0`（按住重建或重新部署）。
  - 坐标镜像与底层原语映射均由**裁判路由层**完成；非法/越权动作统一拒收为 `CMD_REJECTED`。
- **Crown 持冠者脱敏**：
  - 皇冠坐标 `(x, y)` 全场公开。
  - 当持冠者处于草丛或隐身且对当前观察者不可见时，`CROWN` 行中的 `holder` **一律输出 `-1`**，不得暴露身份或允许锁定隐藏单位。
- **迫击炮同刻亮圈口径**：
  - 实际发射生效刻（`+0`）同帧依次发出 `fire` 与 `warn` 事件，公布落点 `(x, y)` 与半径 `25000`（250 格）。
  - `+60` 刻（3 秒）爆炸；敌我不分，中心到边缘伤害线性 `200→40`、固定减速 `30%` 持续 `4→0.8s`。
- **Payload 隔离红线**：
  - 严禁向参战 bot 输出 `cart_a` / `cart_d` 车周人数、哨兵锁定目标 ID、敌方 SP、禁用第 6 席状态。

### S2 本地裁判的攻防输入

整局登记 A1–A3、B1–B3。上半场 A1–A3 进攻，B1、B2 防守。下半场 B1–B3 进攻，A1、A2 防守。每半场只有五名选手启动并提交配装，守方只交两份。六行协议中的禁用位仍是占位行。回放按固定选手编号记录每半场五条 `HALF_PLAYER`，整局 `STAT` 累计两个半场。

### 哨兵部署与读条

0、1 号哨兵仅守方可操作。初次激活用动作 9。哨兵从开局起即可被攻方攻击，首次激活保留当前血量并预热 16 刻。若首次激活前已被摧毁，须完成 100 刻重建。未激活、运作中和摧毁后的基座均有半径 18 格的实体碰撞。残骸拦截双方弹道，包括穿透弹，不再扣血。哨兵部署后（含满血）可以连续输出 `10 id 0 0 0` 重新部署。兼容原版对哨兵连续使用动作 9。读条期间原塔照常运作。需在 60 格内无遮挡、保持静止且不受伤，连续 100 刻。中断或换塔清零。塔毁时立即清除此塔所有操作者的进度，不能沿用存活时的读条。完成后恢复 250 血，弹序归零，重新预热 16 刻，绑定本次操作者的新程序实例。存活重部署保持原朝向，初次部署及摧毁后重建朝向小车。哨兵免疫负面效果和背刺加成。2 号迫击炮沿用原规则。

攻防逐刻向双方公开有效维修读条，每名操作者各占一行 `REPAIR actor pad elapsed total`，计入 n_ext_lines。actor 为观察方视角槽位，pad 为 0 一塔、1 二塔、2 迫击炮，elapsed 和 total 分别为已累计刻数和所需刻数（100）。包含存活哨兵重新部署和被摧毁设施重建。每刻重新读取，无行表示没有读条，不沿用上一刻。首次瞬时激活不产生读条。回放使用 `REPAIR tick actor pad elapsed total`，采用全局刻和固定队伍槽位。

回放 `SITE tick id hp ready owner defTeam heading generation` 末两项分别是世界坐标毫度角与部署序号，旧回放可缺省。选手的 SITE 观测格式不变。半场 JSON 增加 `cart_tower_hits`、`cart_tower_damage`、`sentry_kills`、`charged`、`enhanced_hits`、`enhanced_damage` 和 `live_redeploys`，分别记录有效伤害次数、伤害（百分之一血）、击杀、强化弹发射数、强化弹有效伤害次数和伤害、存活重部署次数。

### 独立炮塔协议（S2 本地裁判）

所有角色每刻严格输出五个整数 `kind arg0 arg1 arg2 msg`。多余列判为非法。角色仍有 3 刻输入延迟。

守方初始配装可在六个整数之后追加字面量 `TURRET_AI` 声明能力，例如 `1 0 1 0 1 0 TURRET_AI`。只在初始配装行声明，换装仍为六个整数。未声明时使用默认炮塔。官方模板中将 `USE_TURRET_AI` 设为 `true` 并实现 `decide_turret` 即可。竞赛仍只提交一个 EXE。

部署或重建成功后，裁判从下一个观测刻开始为该塔单独运行部署者的同一 EXE。标准输入第一行区分炮塔与角色，无须命令行参数。每座塔有独立记忆，不发送任何队内消息，部署者离开、死亡或复活均不重启。被摧毁或半场结束时销毁实例，重建由新部署者重新绑定。

**炮塔输入**采用防守方 Y 镜像坐标。静态头如下。

```text
HEXARENA_TURRET 1
id x y wall_count ledge_count
x0 y0 x1 y1                 (每堵墙一行)
x0 y0 x1 y1 side            (每条高地边界一行)
```

此后每刻发送六行，冷却中也发送。首帧直接跟在静态头之后，炮塔无需提交配装或额外握手。

```text
tick hp cooldown_left burst cart_x cart_y progress
visible x y hp shield body main_weapon invulnerable deflect stun spawn
... 其余四名角色各一行
```

- `id` 为 0 或 1。时间均为刻，坐标、血量用引擎整数单位。`burst` 为 0–3，3 表示下一发为炮台高能能量弹。状态列为剩余刻数，`spawn` 表示位于己方出生区。
- 五行固定按进攻 1–3、防守 1–2 排列，与炮塔归属无关。全图按同队玩家视觉权限提供单位，射程外可见。阵亡、隐身等不可见目标整行清零，禁止通过消息、敌方 SP、车周人数或禁用席位获取额外信息。
- 每刻仅输出一个整数并刷新。`-1` 为停火，保持当前朝向和连射阶段。`0..359999` 为目标毫度角，当刻开始转向，沿最短弧每刻最多转动 10000 毫度，转到目标方向才允许开火。可在冷却和预热期间持续提交方向提前转动。指令当刻生效，不排入角色动作队列，也不跨刻保留。仍须完成部署预热或冷却，且 650 格内存在合法攻击目标。自定义方向无随机散布。默认逻辑瞄准最近目标，误差 ±4.5°。
- 每个炮塔实例独立使用裁判首帧与后续帧限额。启动失败、崩溃、超时或输出非法时，本次部署剩余时间改回默认逻辑，不连带终止角色。回放记为 `TURRET_FAULT tick id reason`。半场 JSON 中 `sentry_shots` 为总发射数，`custom_shots` 为自定义方向的实际发射数，`turret_ticks` 为独立决策请求数，`turret_holds` 为返回停火的次数（含冷却期），`turret_faults` 为故障次数。

## 2. 握手头（Stage 0）

```text
HEXARENA 3 <mode> 1
<steps> <hex_r> <hex_h> <spawn_r> <zone_x> <zone_y> <zone_r> <hp_item_x> <sp_item_x> <item_r>
<team_idx> <slot_in_team> <abs_slot> <n_teams> <n_active_seats> <step_ms> <first_ms> <coord_mode>
<active_mask_6_chars>
<n_walls> <n_waters>
... walls / waters rects
<n_ext_lines>
... MAP_EXT lines
<round_idx> <n_teams_prev> <prev_scores...>
... 6 lines prev_los (-1 表示无历史或禁用席位)
```

- `coord_mode`: `0 = team_mirror_y`（`classic`/`payload`），`1 = world_abs`（`crown`）。

## 3. 每刻状态（Stage 5）

```text
<t> <left> <n_teams> <scores[0..n_teams-1]> <zone_owner> <zone_prog> <hp_on> <hp_tmr> <sp_on> <sp_tmr> <n_projs> <n_ext_lines>
... 6 lines UnitObs (49 字段，与第一期 protocol_step 一致)
... n_projs lines (kind team x y vx vy radius target_slot)
... n_ext_lines 模式扩展行 (CART / SITE / REPAIR / NOTICE 或 CROWN / MORTAR)
```

### 攻防炮台与小车减速

- 弹道 `kind=5`（`PROJ_SENTRY_HIGH_ENERGY`）为哨兵每轮第 4 发高能能量弹。半径 800，速度 3000/刻，基础伤害 2500，射程 65000，穿人穿车不衰减，每名敌人仅结算一次。附带 1 刻眩晕、30% 减速 40 刻。正面偏转格挡但不反射。玩家过载弹仍为 `kind=4`。
- 攻防观测扩展行 `CART x y body radius progress best finish_tick slow_t` 末尾新增迫击炮减速剩余刻数，旧数据缺省为 0。回放 CART 的 `half` 后也追加 `slow_t`。不改变动作列数、角色字段或炮台独立进程输入格式。
- 双方炮击按车心到落点的距离判定，半径 25000，持续 80 至 16 刻。生效时推进和回退速度乘 0.7，重复命中只延长时长。高能弹穿车本身不减速小车。
- `enhanced_hits` 统计高能弹造成有效伤害的目标次数；同一弹可计入多个目标。

## 4. 回放信封

```text
HEXARENA-REPLAY 2 <mode>
CFG ...
SEED <seed>
STEPS <steps>
MAP_JSON { "mode": "<mode>", ... }
```

- 渲染器同时兼容读取第一期 `HEXARENA-REPLAY 1`（自动视为 `mode = "classic"`）。
