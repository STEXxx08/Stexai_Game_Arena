# HexArena S2 赛务提示词

- `host/init_workspaces.py` 根据实际参赛编号（默认 12 人 `p1..p12`）生成各工作区的 `START_PROMPT.txt`（源自 `01_开赛_上半场.txt`）。
- `01_开赛_上半场.txt`：用于 **50 分钟个人上半场**（开发个人攻防 `payload` 与个人皇冠 `crown` 程序）。
- `02_中场_下半场.txt`：由中场赛 `halftime` 自动按中场个人综合排名首尾配对（`1+12, 2+11, ..., 6+7`）后，在 `out_dir/prompts_second_half/<编号>.txt` 生成选手专属下半场稿，告知锁定队名、席位、匿名队友编号与 **60 分钟团队 + 个人下半场**任务。
- `03_赛后复盘.txt`：终场赛 `finals` 后在 `out_dir/prompts_postgame/<编号>.txt` 生成赛后复盘采访稿。
