# Stexai Game Arena

由 STEXxx08 整理的 AI 程序对抗赛项目与共用素材。

## 01 · HexArena 3v3

六个独立程序，三名队友共享一套比分。你可以在六边形地图中争夺占领区、围抢补给，或让高赏金的对手为一次冒进付出代价。每局 150 秒，同一系列赛的阵容会延续到下一局。

[游戏介绍](1-3v3HexArena/游戏介绍.md) · [构建与试玩](1-3v3HexArena/README.md) · [举办比赛](1-3v3HexArena/host/TOURNAMENT_README.md) · [赛制与提示词](1-3v3HexArena/prompts/README.md) · [赛事归档与源码快照](1-3v3HexArena/season_archive/README.md)

## 02 · HexArena S2

沿用同一套角色配装与战斗内核，扩展为非对称 **推车攻防（Payload V3，3 攻 2 守）** 与三方混战 **皇冠湖心岛（Crown Lake V3b，2v2v2）**，新增共享迫击炮与可编程独立哨兵炮塔。12 名选手先打 50 分钟个人上半场，中场按个人排名首尾自动两人配队，再进行 60 分钟下半场与终场三项 660 局决胜。

[游戏介绍](2-HexArenaS2/游戏介绍.md) · [构建与试玩](2-HexArenaS2/README.md) · [举办比赛](2-HexArenaS2/host/TOURNAMENT_README.md) · [赛制与提示词](2-HexArenaS2/prompts/README.md) · [赛事归档与源码快照](2-HexArenaS2/season_archive/README.md)

## 共用素材

| 目录 | 内容 |
| --- | --- |
| [bgm](bgm/README.md) | 项目原创配乐、演出版本及第三方曲目来源 |
| [art](art/README.md) | 人物立绘、表情、头像和团队赛版造型 |
| [charactor](charactor/README.md) | glTF 2.0 二进制模型和透明背景预览图 |

比赛系统可以单独构建和运行。三个素材目录用于视频和可视化展示，不参与胜负判定。

## 许可与致谢

本项目原创部分采用 [MIT 许可证](LICENSE)，Copyright (c) 2026 STEXxx08。

感谢 [chen-006/meow-ai-arena](https://github.com/chen-006/meow-ai-arena) 开源分享角色立绘、表情差分和体素模型。上游素材与 HexArena 新增制作的范围见[素材来源与署名](CREDITS.md)。第三方音乐的来源和使用说明见[配乐清单](bgm/README.md)。
