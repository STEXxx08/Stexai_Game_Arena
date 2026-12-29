# 宿主机本地 HTTP 邮局运维指南

## 1. 工作区模板为什么默认无效？

模板 `workspace/mailbox_config.json` 中默认配置为：

```json
{
  "enabled": false,
  "player_id": "TEMPLATE",
  "token": "REPLACE_WITH_UNIQUE_TOKEN",
  ...
}
```

`mail_server.py` 启动扫描时会自动跳过 `enabled != true`、或 `player_id` 为 `"TEMPLATE"`、或 `token` 为 `"REPLACE_WITH_UNIQUE_TOKEN"` 的目录，**因此复制母版 `workspace/` 绝对不会被误计入比赛系统，也不会和正式工作区发生编号冲突。**

---

## 2. 复制工作区时的设置方法

### 方法一：一键生成（推荐）

```text
python host/init_workspaces.py --dest-dir match_workspaces --count 9
```

或者用任意不泄露/自定义目录后缀：

```text
python host/init_workspaces.py --dest-dir match_workspaces --players 1:p1 2:p2 3:p3 ...
```

脚本会自动复制干净的 `workspace/`，并为每个目录写入唯一随机 `token`、`enabled: true`、`player_id` 与 `player_ids`。

### 方法二：手动复制后修改

如果你手动把 `workspace/` 复制成了任意名字的文件夹（例如 `ws_alpha`、`workspace_A` 等），只需要编辑每个副本内的 `mailbox_config.json`，改这 5 个字段即可：

1. `"enabled": true`
2. `"player_id": "1"`（每位选手唯一字符串编号，不要留 `"TEMPLATE"`）
3. `"player_ids": ["1", "2", "3", "4", "5", "6", "7", "8", "9"]`（本场所有参赛编号）
4. `"token": "<随机唯一密钥>"`（每个副本生成不同字符串即可，例如 `openssl rand -hex 16` 或任意不重复随机串）
5. `"server": "http://127.0.0.1:18765"`（与 `mail_server.py` 一致）

> 同时建议把该工作区 `submission/teams.json` 中的 `"player_id"` 同步改为对应数字编号。

---

## 3. 启动宿主机邮局服务

```text
python host/mail_server.py --scan-root match_workspaces --port 18765
```

- 不论各选手工作区目录如何命名（甚至放在不同父目录下，可用多次 `--scan-root` 或 `--workspaces dir1 dir2 ...`），邮局都会通过扫描 `mailbox_config.json` 自动建立 `player_id -> 工作区` 路由。
- 启动后会打印 `[OK]` 已注册选手列表、`[SKIP]` 被跳过的模板目录，以及 `Admin Token`（同时保存在 `host/mail_data/.admin_token`）。

---

## 5. 邮件与附件复盘日志

所有经过邮局服务的私信、公共广播、主办方系统通知以及 `.exe` 附件均会持久保存于：
- `host/mail_data/all_mail.jsonl`：全部邮件按时间顺序的 JSONL 总日志；
- `host/mail_data/audit_attachments/`：全部流转过的 `.exe` 附件备份（带消息 ID 前缀与 sha256）。


## 成队查询、篇幅与清空

`python mail.py team-status` 通过当前选手令牌只读查询本人的申报，回显队名及成功或失败。团队赛启动邮局时可传 `--team-seed-ranks` 指定工资帽所用的排名文件，传 `--tournament-dir` 后锁队查询使用本场锁队结果。

标题最多 25 字，正文最多 250 字。长文可用 `.txt` 附件发送，客户端默认显示队名、席位、版本和短哈希。

停服后使用同一套端口、数据目录和工作区参数执行 `python host/mail_server.py --scan-root team_workspaces clear-mail --force`。命令清理私信、公共信箱、审计邮件及附件和读信状态，并保留身份凭据和非邮局文件。
