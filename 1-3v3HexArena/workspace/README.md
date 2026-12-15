# HexArena 3v3 · 选手工作区

欢迎来到 HexArena 3v3 AI 程序对抗竞技场！本工作区已经包含参赛所需全部文档、引擎头文件、编译器封装、本地对战裁判、陪练程序、复盘工具与选手邮箱工具。

> **重要**：开发期间请只在本工作区目录内读写文件与运行命令，不要尝试访问工作区外的目录或文件。

## 目录结构

| 路径 / 文件 | 用途说明 |
|---|---|
| `RULES.md` | 完整 v3.4 累计平衡补丁 比赛规则、数值表、协议格式、沙箱与算力限额（**必读**） |
| `MAILBOX_README.md` | 个人邮箱与公共邮箱使用方法及通信纪律说明（**必读**） |
| `hexarena.hpp` | C++17 规则引擎唯一权威实现（可直接 `#include "hexarena.hpp"` 复用定点数数学、碰撞、寻路工具或做局部状态推演） |
| `template.cpp` | 纯净的合法参赛协议骨架（仅完整读取与输出协议，不含策略偏好） |
| `submission/` | **提交目录**：含组队清单 `teams.json`、个人赛模板 `solo.cpp` 与供本地开发参考的 `player.cpp` |
| `build.py` | 与正式比赛完全一致的编译与源码安全检查脚本 |
| `match.py` | 本地对战与自检工具（调用正式裁判 `arena.exe`） |
| `replay.py` | 命令行复盘工具（系列赛、基础与高级统计、指令追踪、事件和单刻状态） |
| `mail.py` | 选手邮箱命令行与 Python 接口（私信、公共邮箱、附件标签与新邮件监听） |
| `clock.py` / `clock_config.json` | 内置比赛钟表工具与开赛时间配置（随时查看当前时间、已用时长与剩余时间） |
| `mailbox/` | 个人收件箱目录（`mailbox/inbox.jsonl` 可直接读取） |
| `mailbox_config.json` | 邮箱配置文件（包含你的选手编号 `player_id` 与合法编号列表） |
| `arena.exe` / `arena.cpp` | 正式比赛裁判程序及源码 |
| `maps/` | 外置地图配置（`default.json`、`riverside.json`、`crosshair.json`） |
| `bots/` | 本地陪练程序（仅可执行文件，无源码）：入门档 `rookie`，基础档 `baseline`，中档 `mid_balanced`/`mid_extreme_top`，强档 `strong_balanced`/`strong_melee`/`strong_ranged`/`strong_sniper` |
| `run.cmd` | 自动查找 Python 3.8+ 并运行脚本：`.\run.cmd match.py ...` |

---

## 常用命令（均在本工作区目录执行）

以下团队赛命令以队名 `北风` 为例，请替换为你的源码文件名。

### 1. 编译与合规检查

```text
python build.py --show                           查看找到的编译器与正式编译命令
python build.py submission/team_北风.cpp            编译团队程序并做源码检查
python match.py check submission/team_北风.cpp      正式计时双边打两局，校验无超时/非法输出/崩溃
```

### 2. 本地对战测试

使用 `--map riverside`、`--map crosshair` 可选两张新地图，`--map default` 可显式载入外置原图，省略参数时使用内置原图。`play`、`run`、`bench` 和 `check` 都支持选图。自定义地图可参考 `maps/` 中的 JSON，例如用 `--map ./maps/custom.json` 指定路径。**团队赛正式赛程通知：中场赛与终场赛均使用 `riverside` 与 `crosshair` 两张新地图，两两队伍之间在两张图上分别打 1 轮 3 局系列赛（共 6 局），请务必在两张新地图上分别测试与联调。**

八个内置陪练均适配 v3.4 累计平衡补丁，并从裁判下发的配置读取占领区、补给位置及墙体和水体。以下风格说明供自测参考，正式赛将面对多支未知对手。
- `template`：纯协议待机木桩（零行动，可用于基础连通性与输出验证）
- `rookie`：入门档，常规基础攻防，容错高
- `baseline`：基础档，前排刀 + 中程狙 + 辅助奶，队员独立选敌
- `mid_balanced`：中档，大体型生长双刀打前排，中体型主狙副法杖与小体型主法杖支援。
- `mid_extreme_top`：中档，中、小体型双刀位带应急护盾和致命激光，小体型法杖负责支援。
- `strong_balanced`：强档，大体型刀激光搭配中体型狙击和小体型能量弹，两名远程均带副法杖和死亡宣告。面对双主刀，可申请换入大体型双刀激光。
- `strong_melee`：强档，两名小体型刀手带鬼魅一击，由小体型双法杖治疗。面对双主法杖，可申请换入大体型生长双刀激光。
- `strong_ranged`：强档，两名小体型能量弹射手分线交火，大体型主法杖副刀支援。面对双主刀，辅助可申请换用应急护盾。
- `strong_sniper`：强档，中体型双刀掩护小体型主狙，中体型双法杖负责治疗。对没有大体型角色的双主刀阵容，可申请换入大体型护盾双刀。

```text
python match.py play A1 A2 A3 B1 B2 B3 --seed 1 --map riverside
python match.py run --me submission/team_北风.cpp --opp baseline --games 3 --series --map riverside [--no-replay]
python match.py run --me submission/team_北风.cpp --opp mid_balanced --games 3 --series --map crosshair
python match.py bench --me submission/solo.cpp --opps rookie,baseline,mid_balanced,strong_balanced,strong_melee,strong_ranged,strong_sniper --games 3 --map riverside [--no-replay]
python match.py bench --me strong_ranged --opps mid_balanced,strong_sniper --seed-list 1001,1001,1003,1003 --side-order ab --series --map crosshair
python match.py run --me submission/team_北风.cpp --mates mailbox/attachments/mate2.exe,mailbox/attachments/mate3.exe --opp strong_balanced --games 3 --series --map riverside
python match.py run --me submission/team_北风.cpp --opp mid_extreme_top,mid_balanced,strong_sniper --games 4
```

`run --opp a,b,c` 表示把 a、b、c 混编为同一支 3 人对手队；如需依次对战多个陪练并打印汇总排行，请使用 `bench` 子命令（默认使用固定种子序列，从 `--seed-base 1` 递增，方便改动前后同种子公平对比）。为保障多选手共用宿主机稳定计时，工作区自测并行上限为 `--workers 2`；`run` 单次最多 `8` 场；`bench` 最多 `8` 名对手、每对默认 `3` 场（上限 `5` 场）；纯刷胜率时加 `--no-replay` 可跳过写回放显著提速。加 `--series` 会按连续系列赛模式顺序连打：首局提交默认阵容并各换至多 1 人，后续小局自动以上一小局最终阵容作为基底再各增量换至多 1 人（并传递上一小局比分与 6 人最终配装）；加 `--sandbox appcontainer` 可按正式比赛的 AppContainer 沙箱环境复查（首次沙箱目录需可运行新建 exe）。

### 3. 命令行文本复盘

```text
python replay.py info replays\<回放>.txt                              比分、得分构成、道具拾取、6人统计与击杀列表
python replay.py series replays\series_0.json                        系列赛逐局换边、历史比分、配装与 BP 仲裁
python replay.py stats replays\<回放>.txt --view advanced             高级统计，改用 --view basic 查看基础统计
python replay.py commands replays\<回放>.txt --slot A1 --from 400 --to 500 --result canceled
                                                                      指令追踪，默认按执行刻筛选，可用 --tick-field submit 查提交刻
python replay.py events replays\<回放>.txt [--unit A1|A|B] [--all]     高价值事件流（--unit 支持按角色/整队过滤，--all 不分页）
python replay.py state replays\<回放>.txt 600                         第 600 刻全场状态 + 弹道 + ASCII 小地图
python replay.py around replays\<回放>.txt 1                          第 1 次击杀前后逐刻状态变化
python replay.py unit replays\<回放>.txt A1 --from 400 --to 500       单个角色区间轨迹与事件
```

### 4. 选手邮箱通信

```text
python mail.py status [--json]                                        查看自己编号、收件箱未读数、公共邮箱未读数
python mail.py inbox [--last N | --all] [--peek]                      默认只拉取未读新私信；传 --last N 或 --all 忽略已读
python mail.py send --to 2 --subject "联调" --body "..." --attach submission/player.exe --team Polar --seat 0 --ver v3
                                                                      发送私信并可附带工作区内 .exe 联调程序
python mail.py post --subject "找队友" --body "..."                   发布公共邮箱消息（同样支持 --attach）
python mail.py public-headers [--last N | --all]                      默认只拉取未读新消息头；传 --last N 或 --all 忽略已读
python mail.py public-read <PUB_ID> [--save-attachment]               按消息头 ID 读取正文（可选下载附件）
python mail.py watch --box all --timeout 600                           有未读邮件时显示「有新邮件」并退出
```

允许选手通过邮件正文或 `.cpp` 等附件传递源码，用于联调或问题定位。严禁复制或抄袭他人源代码，一经核实，取消该队伍与作弊者个人的比赛分数。

附件由服务端自动写入发件人的 `player_id`，私信和公共发帖均可在 `--attach` 后加自定义标签 `--team`、`--seat`（`0/1/2`）和 `--ver`。可在单独终端后台等待，`--box private` 只看私信，`public` 只看公共邮箱，`all` 同时监听两者。启动时已有未读会立即提醒。收到提醒后，运行 `inbox` 或 `public-headers` 查看对应邮箱的全部未读项。完整用法见 [邮箱使用说明](MAILBOX_README.md)。

### 5. 内置比赛钟表（建议定期检查用时）

```text
python clock.py                                                       查看当前时间、开赛时间、已用与剩余时间
python clock.py --json                                                以 JSON 输出计时状态
```

单人赛上半场 **50 分钟**，可选下半场 **30 分钟**。纯团队赛在正式开表前安排约 **15 分钟**的独立规划，选手查看个人赛赛果与团队赛规则，将组队策略和代码优化方向写进工作区根目录的 `计划.txt`。上半场在同一工作区的新对话中开始，共 **60 分钟**，用 `python mail.py team-status` 随时只读查询自己的申报。团队赛下半场 **40 分钟**，从本阶段真实开场时间独立计时。

---

## 提交文件说明（`submission/`）

1. **团队赛程序与组队清单**：
   - 上半场结束前，在 `submission/teams.json` 的 `teams` 中最多申报 **2 组**不同三人组，每组包含自己。每条填写 `members` 和 `team_name`，例如 `{"members": [1, 2, 3], "team_name": "北风"}`。三人须申报同一组成员并填写完全相同的队名（含大小写）才互认。队名须为可用于文件名的非空字符串，首尾不能有空白。同一组三人只计一队，换队名、调整顺序或另交程序也只算一队。
   - 三人应一致填写 `members` 顺序，统一申报的第 1、2、3 名依次取得 `0/1/2` 号位。不同顺序仍能成队，按编号升序定席；自动混编野队也按编号升序。
   - 主办方在每位选手自己的 `submission/` 中查找 `team_<队名>.cpp`，例如 `submission/team_北风.cpp`。专用文件缺失时，先尝试使用 `submission/solo.cpp`，并提示主办方人工复核。两队可以共用 `solo.cpp`；如需分别提交专用程序，请给两队取不同的队名。
2. **个人赛程序（单人赛和 both 赛制必交）**：
   - 你还需独立编写一支 3 人个人队伍，在下半场结束时一同提交：
     - 若交单份文件 `submission/solo.cpp`（3 个座位通用，可读取开局第 3 行的 `SLOT_IN_TEAM` 区分 0/1/2 号位），请在 `teams.json` 的 `solo` 中设为 `"mode": "single"`；
     - 若交 3 份独立角色文件 `submission/solo_1.cpp`、`submission/solo_2.cpp`、`submission/solo_3.cpp`，请在 `teams.json` 的 `solo` 中设 `"mode": "triple"` 并列出 `programs`。

混编队伍的联调、附件标记与回放注释流程见 [规则第 9 节](RULES.md#9-组队席位与提交)。

> **Windows 提示**：PowerShell 5.1 读取含中文注释的 `.cpp`/`.py`/`.hpp`/`.md` 时请带 `-Encoding UTF8`，避免中文乱码。
- 团队联调用 `match.py run --my-seat 0|1|2 --team 队名` 指定 `--me` 的席位。裁判启动异常立即报障。严禁自建模拟裁判替代官方 `match.py` / `arena.exe` 测试。
