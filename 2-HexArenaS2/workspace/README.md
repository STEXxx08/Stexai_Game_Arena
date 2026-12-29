# HexArena S2 · 选手 / 陪练开发工作区

本工作区已升级至 **HexArena S2（`classic` / `payload` / `crown` 三模式统一协议 `HEXARENA 3`）**，包含参赛与陪练开发所需的全部引擎头文件、统一裁判 `arena.exe`、S2 基准陪练 `v3_baseline`、编译自检与文本复盘工具。

## 目录结构

| 路径 / 文件 | 用途说明 |
|---|---|
| `PROTOCOL.md` | S2 统一三模式协议规范（`HEXARENA 3 <mode>`、动作 `9/10`、扩展行格式，**必读**） |
| `RULES.md` | 角色体型、武器、技能、伤害与控制基础数值规则表 |
| `策划案s2-v1.0.md` | S2 攻防（Payload）与皇冠湖泊（Crown Lake）策划与赛制说明 |
| `hexarena.hpp` + `*.inc` | C++17 统一三模式规则引擎唯一权威实现（可直接 `#include "hexarena.hpp"`） |
| `protocol_v3.hpp` | 裁判侧协议序列化与地图解析参考头文件 |
| `template.cpp` | 纯净的 `HEXARENA 3` 三模式合法协议骨架（可直接编译运行） |
| `build.py` | 正式比赛一致的编译与源码合规检查脚本（自动携带 `hexarena.hpp` 及 `*.inc`） |
| `match.py` | 本地多模式对战、合规检查与基准测速工具（调用 `arena.exe`） |
| `replay.py` | 命令行文本复盘工具（兼容 `HEXARENA-REPLAY 1` 与 `HEXARENA-REPLAY 2 <mode>`） |
| `arena.exe` | 统一三模式裁判程序（由 `runner/hexarena_runner.cpp` 编译生成） |
| `bots/v3_baseline.exe` | S2 统一协议通用基准陪练（支持攻防/皇冠/经典，源码见 `sparring/v3_baseline.cpp`） |
| `maps/` | 地图文件：`payload-v3.json`（推车攻防）、`lake-v3b.map`（皇冠湖泊）、`default.json`、`riverside.json`、`crosshair.json`、`manifest.json` |

---

## 常用命令（在 `workspace` 目录执行）

### 1. 编译与合规自检
```powershell
python build.py --show
python build.py my_bot.cpp
python match.py check --all --no-replay                     # 按 submission/teams.json 一键检查全部登记提交
python match.py check my_bot.cpp --mode payload --no-replay
python match.py check my_bot.cpp --mode crown --no-replay
python match.py check my_bot.cpp --mode classic --no-replay
```

### 2. 三模式批量对战、系列赛与全陪练基准测评
```powershell
# Payload 攻防：独立单局，或加 --series 跑 2 局红蓝换边连续 BP 系列赛（与正式赛一致）
python match.py run --me my_bot.cpp --opp payload/baseline_stock --mode payload --series --seeds 1 --no-replay
python match.py bench --me my_bot.cpp --mode payload --series --games 2 --no-replay

# Crown 皇冠湖泊（加 --series 开启三边循环轮换 + 局间连续 BP；--my-seat 0/1 支持实席队友联调）
python match.py run --me my_bot.cpp --opp crown/baseline_basic --opp2 crown/mid_melee --mode crown --series --seeds 1 --no-replay
python match.py bench --me my_bot.cpp --mode crown --series --games 3 --no-replay

# Classic 经典 3v3：双边互换或系列赛连打
python match.py run --me my_bot.cpp --opp v3_baseline --mode classic --map maps/riverside.json --seeds 2 --no-replay
```

### 3. 单局试跑（生成回放）
```powershell
# Payload 攻防（连续上下半场 6 席，2400 刻/半场）
python match.py play my_bot.cpp my_bot.cpp my_bot.cpp v3_baseline v3_baseline v3_baseline --mode payload --seed 42

# Crown 皇冠湖泊（3 队×2 席，默认 maps/lake-v3b.map，3000 刻）
python match.py play my_bot.cpp my_bot.cpp v3_baseline v3_baseline v3_baseline v3_baseline --mode crown --seed 42

# Classic 经典 3v3
python match.py play my_bot.cpp my_bot.cpp my_bot.cpp v3_baseline v3_baseline v3_baseline --mode classic --map maps/riverside.json --seed 42
```

### 3. 命令行文本复盘
```powershell
python replay.py info replays\<回放>.txt
python replay.py stats replays\<回放>.txt --view advanced
python replay.py events replays\<回放>.txt
python replay.py state replays\<回放>.txt 900
```

## 分模式陪练与独立炮塔

哨兵从开局起即可被攻方攻击，首次激活保留当前血量并预热 16 刻。若首次激活前已被摧毁，须完成 100 刻重建。未激活、运作中和摧毁后的基座均有半径 18 格的实体碰撞。残骸拦截双方弹道，包括穿透弹，不再扣血。

哨兵第四发改为随队伍显示红色或蓝色的高能能量弹（`kind=5`），以 30 格/刻穿过小车和敌人，半径 8 格，基础伤害 25，眩晕 1 刻并减速 30% 持续 2 秒。双方迫击炮命中车心范围可以减速小车，CART 行最后一项为剩余减速刻数。

`bots/crown` 与 `bots/payload` 分别含 8 个单文件源码和对应 EXE。同名陪练应使用模式目录区分。也可直接用 `payload/strong_balanced`、`crown/strong_control` 等短名。下列命令在工作区根目录运行。

```powershell
python match.py run --mode payload --me bots/payload/strong_balanced.exe --opp bots/payload/strong_sniper.exe --games 1
python match.py run --mode crown --me bots/crown/strong_control.exe --opp bots/crown/strong_energy.exe --opp2 bots/crown/strong_melee.exe --series --seeds 1
```

攻防 Strong 的开局分工取决于实际配装。可用的小体型射手或狙击手会提前在首塔附近寻找射线，另外两人随车推进。三近战由小体型刀手在一塔未激活时直奔守方来路，提前拦截部署者。守方可在首团前修复首塔。Strong 狙击与远程会根据双方公开的 REPAIR 读条识别一塔维修者，射线允许时尝试打断。攻方复活回场时优先沿坡口前进，有射线且安全时用能量弹顺路消耗首塔。拆塔时优先由小体型刀手离车，大体型不承担单人绕塔任务。守方首塔队员会优先拦截落单射手。以上是陪练策略，不影响比赛规则。

皇冠 Strong 四套阵容分别是双刀夹击、刀手配狙击、双能量续航、鬼魅配激光控制。四套 Strong 都只记录最终提交的动作，用公开观测和最近三刻输入在本地推演自身状态。选目标、预判出手与紧急躲弹分别使用当前观测和预计生效状态。普通追冠指令会保留已有的攻击、技能和蓄力，并检查是否破坏远程拉扯或射线。对手之后的操作未知，预测位置可能与实际结算有差异。双刀和狙击组合会在追冠时优先判断近身出刀机会，并按已发射能量弹的相对轨迹侧移避让。狙击组合还会比较未来第 4、8 刻的移动落点。刀手接战前考虑支援距离和射线，后排优先为前排交火目标补枪，落单时在安全距离外寻找加速道具和迫击炮。Mid 有双刀和刀配能量两种。攻防 Baseline 在开局会优先完成部署、减少离车捡道具，并在较安全时用能量弹补塔。

角色及炮塔共用一份源文件与一个 EXE。`hexarena.hpp` 已包含 `turret.inc`，选手无需额外包含本地文件。将模板中的 `USE_TURRET_AI` 设为 `true` 后修改 `decide_turret`，在函数中返回毫度角或 `turret::HOLD`。每座塔单独保存状态，按防守方坐标观察，射程外敌人也可用于运动预测。每刻最多转向 10°，预热与冷却时也应持续提交目标角，停火会固定朝向。守方可连续 100 刻输出 `10 id 0 0 0` 重新部署仍存活的哨兵并回满血。塔毁后读条清零。

## 当前 S2 关键规则速查
- **通用**：`100` 内部单位 = `1` 格，`20` 刻 = `1` 秒；小/中/大体型半径 `600 / 1000 / 1500`（直径 `12 / 20 / 30` 格）。
- **击杀归属**：迫击炮与哨兵炮台击杀**敌方**目标均计入开炮/部署选手的击杀与伤害；误杀**友方或自己**计为系统击杀（`killer = -1`）。
- **Payload 攻防**：上下半场（3 攻 vs 2 守互换）写入同一回放。整局每队登记三人，每半场仅上场成员提交配装，守方只提交前两人的配装。独立炮塔按全图同队可见信息每刻决定瞄准或停火，角色仍输出五列。模板中启用 `USE_TURRET_AI`，详见 [PROTOCOL.md](PROTOCOL.md)。推车满速 `80.01` 格/秒（与大体型一致），总进度 `1600`；仅防守方击杀计分（`+10`，无赏金）；左侧四箱子间隙约 `17` 格仅小体型可过，右侧双箱约 `51` 格大体型可过；设施损坏后原地读条 `100` 刻（5s）可修复（随时可中断），AI 开炮后 `6` 刻（0.3s）后摇。
- **Crown 皇冠湖泊**：3 队×2 人，`3000` 刻（150s）；胜负按总分 → 持冠刻数 → 平局；三队均可使用并修复迫击炮；中心 `(0, 0)` 加速道具在 `45s (900 刻)` 初刷、拾取后 `30s (600 刻)` 再刷，刷新拾取者全部技能 CD 并赋予本人 `6s` / 存活队友 `3s` 独立 `+50%` 加速（可与其他加速叠加）且期间免疫减速。
