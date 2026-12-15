"""选手邮箱（Mailbox）HTTP 客户端：默认只返回未读新消息/新消息头，支持手动取最新 N 条或全部。

既可以通过命令行使用：
  python mail.py status [--json]
  python mail.py inbox [--last N | --all] [--peek] [--json]
  python mail.py send --to 2 --subject "组队" --body "正文" [--attach submission/player.exe]
  python mail.py post --subject "招募" --body "正文" [--attach bots/my_bot.exe]
  python mail.py public-headers [--last N | --all] [--since ID] [--peek] [--json]
  python mail.py public-read PUB_ID [PUB_ID2 ...] [--save-attachment] [--json]
  python mail.py watch [--box private|public|all] [--interval SECONDS] [--timeout SECONDS]

也可以在 Python 脚本中直接 `import mail` 调用函数：
  mail.status()
  mail.read_inbox(unread_only=True, last=None, all_msgs=False, mark_read=True)
  mail.send_mail(to, subject, body, attach_exe=None)
  mail.post_public(subject, body, attach_exe=None)
  mail.list_public_headers(since_id=None, last=None, all_headers=False, mark_read=True)
  mail.read_public_body(msg_id, save_attachment=False)
  mail.watch(box='private', interval=2.0, timeout=None)
"""
import argparse
import base64
import json
import math
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

KIT = Path(__file__).resolve().parent
DEFAULT_CFG_PATH = KIT / 'mailbox_config.json'
MAX_ATTACHMENT_BYTES = 20 * 1024 * 1024
ATTACHMENT_SUFFIXES = {'.exe', '.cpp', '.cc', '.cxx', '.h', '.hpp', '.hxx', '.txt'}
INVALID_IDS = {'', 'TEMPLATE', '__TEMPLATE__', 'DISABLED', 'NONE', 'NULL', '0'}
INVALID_TOKENS = {'', 'REPLACE_WITH_UNIQUE_TOKEN', 'TEMPLATE', 'DISABLED', 'CHANGEME'}
_OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


class MailError(Exception):
    pass


class MailRequestTimeout(MailError):
    pass


def _load_cfg(cfg_path=None):
    p = Path(cfg_path) if cfg_path else DEFAULT_CFG_PATH
    if not p.is_file():
        raise MailError(f'找不到邮箱配置文件：{p}')
    cfg = json.loads(p.read_text(encoding='utf-8'))
    if cfg.get('enabled') is not True:
        raise MailError('当前工作区邮箱未启用（enabled != true，此为示例模板配置）。')
    pid = str(cfg.get('player_id', '')).strip()
    tok = str(cfg.get('token', '')).strip()
    if pid.upper() in INVALID_IDS or tok in INVALID_TOKENS or tok.upper() in INVALID_TOKENS:
        raise MailError('当前工作区仍在使用模板 player_id 或占位 token，无法连接正式邮局。')
    if not cfg.get('server'):
        raise MailError('mailbox_config.json 缺少 server 地址')
    return cfg


def _resolve_path(raw_path):
    p = Path(raw_path)
    return p if p.is_absolute() else (KIT / p)


def _read_jsonl(path):
    path = Path(path)
    if not path.is_file():
        return []
    out = []
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        for raw in f:
            s = raw.strip()
            if s:
                out.append(json.loads(s))
    return out


def _append_jsonl(path, obj):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, 'a', encoding='utf-8') as f:
        f.write(json.dumps(obj, ensure_ascii=False) + '\n')
        f.flush()


def _load_cursors(cfg):
    p = _resolve_path(cfg.get('read_cursor', 'mailbox/.read_cursor.json'))
    if not p.is_file():
        return set(), set()
    try:
        data = json.loads(p.read_text(encoding='utf-8'))
        inbox_ids = set(data.get('read_inbox_ids', data.get('read_ids', [])))
        public_ids = set(data.get('read_public_ids', []))
        return inbox_ids, public_ids
    except (OSError, json.JSONDecodeError):
        return set(), set()


def _save_cursors(cfg, inbox_ids, public_ids):
    p = _resolve_path(cfg.get('read_cursor', 'mailbox/.read_cursor.json'))
    p.parent.mkdir(parents=True, exist_ok=True)
    tmp = p.with_suffix(f'.tmp.{os.getpid()}')
    payload = {
        'read_inbox_ids': sorted(inbox_ids),
        'read_public_ids': sorted(public_ids),
    }
    tmp.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding='utf-8')
    os.replace(tmp, p)


def _http_json(cfg, method, path, payload=None, *, timeout=15):
    url = cfg['server'].rstrip('/') + path
    headers = {'X-Mail-Token': cfg['token']}
    data = None
    if payload is not None:
        data = json.dumps(payload, ensure_ascii=False).encode('utf-8')
        headers['Content-Type'] = 'application/json; charset=utf-8'
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with _OPENER.open(req, timeout=timeout) as resp:
            return json.loads(resp.read().decode('utf-8'))
    except urllib.error.HTTPError as e:
        raw = e.read().decode('utf-8', errors='replace')
        try:
            err = json.loads(raw).get('error', raw)
        except json.JSONDecodeError:
            err = raw
        raise MailError(f'邮局服务返回错误 ({e.code}): {err}') from e
    except urllib.error.URLError as e:
        if isinstance(e.reason, TimeoutError):
            raise MailRequestTimeout(f'连接宿主机邮局超时 ({url})') from e
        raise MailError(f'无法连接宿主机邮局服务 ({url}): {e.reason}') from e
    except TimeoutError as e:
        raise MailRequestTimeout(f'等待宿主机邮局响应超时 ({url})') from e


def _http_bytes(cfg, path):
    url = cfg['server'].rstrip('/') + path
    req = urllib.request.Request(url, headers={'X-Mail-Token': cfg['token']}, method='GET')
    try:
        with _OPENER.open(req, timeout=30) as resp:
            return resp.read(), dict(resp.headers)
    except urllib.error.HTTPError as e:
        raw = e.read().decode('utf-8', errors='replace')
        raise MailError(f'下载附件失败 ({e.code}): {raw}') from e
    except urllib.error.URLError as e:
        raise MailError(f'无法连接宿主机邮局服务 ({url}): {e.reason}') from e


def _encode_attachment(attach_exe, *, team=None, seat=None, ver=None):
    tags = {key: value for key, value in {'team': team, 'seat': seat, 'ver': ver}.items() if value is not None}
    if not attach_exe:
        if tags:
            raise MailError('--team、--seat、--ver 需要与 --attach 一起使用')
        return None
    p = _resolve_path(attach_exe).resolve()
    kit_root = KIT.resolve()
    try:
        p.relative_to(kit_root)
    except ValueError as e:
        raise MailError(f'附件必须位于当前工作区内：{p}') from e
    if not p.is_file():
        raise MailError(f'找不到附件文件：{p}')
    if p.suffix.lower() not in ATTACHMENT_SUFFIXES:
        raise MailError(f'附件只允许 .exe、.cpp、.cc、.cxx、.h、.hpp、.hxx、.txt：{p.name}')
    raw = p.read_bytes()
    if len(raw) > MAX_ATTACHMENT_BYTES:
        raise MailError(f'附件超过 20 MB 上限：{len(raw)} 字节')
    attachment = {'filename': p.name, 'content_b64': base64.b64encode(raw).decode('ascii')}
    if tags:
        attachment['tags'] = tags
    return attachment


def read_inbox(unread_only=True, last=None, all_msgs=False, mark_read=True, cfg_path=None):
    """读取个人收件箱：默认仅返回未读新私信并标记已读；传 last 或 all_msgs=True 则忽略已读状态拉取。"""
    cfg = _load_cfg(cfg_path)
    msgs = _read_jsonl(_resolve_path(cfg.get('personal_inbox', 'mailbox/inbox.jsonl')))
    read_inbox_ids, read_pub_ids = _load_cursors(cfg)
    for m in msgs:
        m['unread'] = m.get('id') not in read_inbox_ids

    if all_msgs or (last is not None and last > 0):
        res = list(msgs)
        if last is not None and last > 0:
            res = res[-last:]
    elif unread_only:
        res = [m for m in msgs if m['unread']]
    else:
        res = list(msgs)

    if mark_read and res:
        for m in res:
            if m.get('id'):
                read_inbox_ids.add(m['id'])
        _save_cursors(cfg, read_inbox_ids, read_pub_ids)
    return res


def _validate_message(subject, body):
    if not isinstance(subject, str) or not isinstance(body, str):
        raise MailError('标题与正文必须为文本')
    if len(subject) > 25 or len(body) > 250:
        raise MailError('标题上限 25 字、正文上限 250 字。请将长文放入 .txt 附件中发送')


def team_status(cfg_path=None):
    """Return the current authenticated player's own declarations."""
    return _http_json(_load_cfg(cfg_path), 'GET', '/api/team-status')


def send_mail(to, subject, body, attach_exe=None, cfg_path=None, *, team=None, seat=None, ver=None):
    """通过 HTTP 邮局向指定编号选手发送私信（可选附带工作区内的程序、源码或文本文件）。"""
    _validate_message(subject, body)
    cfg = _load_cfg(cfg_path)
    att = _encode_attachment(attach_exe, team=team, seat=seat, ver=ver)
    payload = {'to': str(to).strip(), 'subject': str(subject), 'body': str(body)}
    if att:
        payload['attachment'] = att
    msg = _http_json(cfg, 'POST', '/api/send', payload)
    sent_log = cfg.get('sent_log')
    if sent_log:
        rec = dict(msg)
        rec.pop('attachment', None)
        if msg.get('attachment'):
            rec['attachment'] = {key: value for key, value in msg['attachment'].items()
                                 if key in ('filename', 'size', 'tags', 'sha256')}
        _append_jsonl(_resolve_path(sent_log), rec)
    return msg


def post_public(subject, body, attach_exe=None, cfg_path=None, *, team=None, seat=None, ver=None):
    """向公共邮箱发布消息（可选附带程序、源码或文本文件），返回消息头。"""
    _validate_message(subject, body)
    cfg = _load_cfg(cfg_path)
    att = _encode_attachment(attach_exe, team=team, seat=seat, ver=ver)
    payload = {'subject': str(subject), 'body': str(body)}
    if att:
        payload['attachment'] = att
    return _http_json(cfg, 'POST', '/api/post', payload)


def _fetch_public_headers(cfg, since_id=None, last=0, *, timeout=15):
    qs = {'last': last}
    if since_id:
        qs['since'] = since_id
    return _http_json(cfg, 'GET', '/api/public/headers?' + urllib.parse.urlencode(qs), timeout=timeout)['headers']


def list_public_headers(since_id=None, last=None, all_headers=False, mark_read=True, cfg_path=None):
    """获取公共邮箱消息头：默认只返回未读新消息头并记为已读；传 last 或 all_headers=True 则忽略已读返回最新 N/全部。"""
    cfg = _load_cfg(cfg_path)
    all_list = _fetch_public_headers(cfg, since_id)
    read_inbox_ids, read_pub_ids = _load_cursors(cfg)
    for h in all_list:
        h['unread'] = h.get('id') not in read_pub_ids

    if all_headers or (last is not None and last > 0):
        res = list(all_list)
        if last is not None and last > 0:
            res = res[-last:]
    elif since_id:
        res = list(all_list)
    else:
        res = [h for h in all_list if h['unread']]

    if mark_read and res:
        for h in res:
            if h.get('id'):
                read_pub_ids.add(h['id'])
        _save_cursors(cfg, read_inbox_ids, read_pub_ids)
    return res


def read_public_body(msg_id, save_attachment=False, cfg_path=None):
    """按消息头 ID 读取公共消息正文；save_attachment=True 时同时下载其附件到工作区。"""
    cfg = _load_cfg(cfg_path)
    safe_id = urllib.parse.quote(str(msg_id).strip(), safe='')
    msg = _http_json(cfg, 'GET', f'/api/public/body/{safe_id}')
    if save_attachment and msg.get('attachment'):
        raw, hdrs = _http_bytes(cfg, f'/api/public/attachment/{safe_id}')
        fname = hdrs.get('X-Attachment-Name') or msg['attachment']['filename']
        att_dir = _resolve_path(cfg.get('attachments_dir', 'mailbox/attachments'))
        att_dir.mkdir(parents=True, exist_ok=True)
        dst = att_dir / f"{msg['id']}_{Path(fname).name}"
        dst.write_bytes(raw)
        msg['attachment']['saved_path'] = dst.relative_to(KIT).as_posix()
    return msg


def status(cfg_path=None):
    """返回自己编号、在线选手列表、个人收件箱总数/未读数及公共邮箱总数/未读数。"""
    cfg = _load_cfg(cfg_path)
    srv = _http_json(cfg, 'GET', '/api/status')
    inbox_path = _resolve_path(cfg.get('personal_inbox', 'mailbox/inbox.jsonl'))
    msgs = _read_jsonl(inbox_path)
    read_inbox_ids, read_pub_ids = _load_cursors(cfg)
    unread = sum(1 for m in msgs if m.get('id') not in read_inbox_ids)
    pub_headers = _http_json(cfg, 'GET', '/api/public/headers?last=0').get('headers', [])
    pub_unread = sum(1 for h in pub_headers if h.get('id') not in read_pub_ids)
    return {
        'player_id': srv['player_id'],
        'player_ids': srv['player_ids'],
        'personal_inbox': str(inbox_path),
        'inbox_total': len(msgs),
        'inbox_unread': unread,
        'public_total': srv['public_total'],
        'public_unread': pub_unread,
    }


def _read_inbox_updates(path, offset):
    """从偏移量开始读取完整的 JSONL 行，保留未写完的行供下次轮询。"""
    try:
        with path.open('rb') as inbox:
            end = inbox.seek(0, os.SEEK_END)
            offset = offset if offset <= end else 0
            inbox.seek(offset)
            messages = []
            for line in inbox:
                if not line.endswith(b'\n'):
                    break
                if line.strip():
                    messages.append(json.loads(line))
                offset += len(line)
            return offset, messages
    except FileNotFoundError:
        return 0, []
    except (OSError, ValueError) as exc:
        raise MailError(f'无法监听个人收件箱 {path}：{exc}') from exc


def watch(box='private', interval=2.0, timeout=None, cfg_path=None):
    """有未读私信或公共消息头时返回 True，超时返回 False。"""
    if box not in ('private', 'public', 'all'):
        raise MailError('--box 必须为 private、public 或 all')
    if not math.isfinite(interval) or interval <= 0:
        raise MailError('--interval 必须是有限正数（秒）')
    if timeout is not None and (not math.isfinite(timeout) or timeout < 0):
        raise MailError('--timeout 必须是有限非负数（秒）')

    cfg = _load_cfg(cfg_path)
    deadline = None if timeout is None else time.monotonic() + timeout
    inbox = _resolve_path(cfg.get('personal_inbox', 'mailbox/inbox.jsonl')) if box != 'public' else None
    offset = 0
    public_since = None

    def request_timeout():
        if deadline is None:
            return 15
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise MailRequestTimeout('达到监听时限')
        return min(15, remaining)

    try:
        while deadline is None or time.monotonic() < deadline:
            read_inbox_ids, read_public_ids = _load_cursors(cfg)
            if inbox is not None:
                offset, private = _read_inbox_updates(inbox, offset)
                if any(msg['id'] not in read_inbox_ids for msg in private):
                    return True
            if box != 'private':
                headers = _fetch_public_headers(cfg, public_since, timeout=request_timeout())
                if any(header['id'] not in read_public_ids for header in headers):
                    return True
                if headers:
                    public_since = headers[-1]['id']
            delay = interval if deadline is None else min(interval, deadline - time.monotonic())
            if delay > 0:
                time.sleep(delay)
    except MailRequestTimeout:
        if deadline is None or deadline > time.monotonic():
            raise
    return False


def _attachment_summary(att):
    tags = att.get('tags', {})
    label = ', '.join(f"{key}={tags.get(key, '—')}" for key in ('player_id', 'team', 'seat', 'ver'))
    return f"{att['filename']} [{label}, sha256={att.get('sha256', '')[:8] or '—'}]"



def _read_body_arg(body, body_file):
    if body_file:
        return Path(body_file).read_text(encoding='utf-8')
    if body is not None:
        return body
    raise MailError('必须提供 --body 或 --body-file')


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        try:
            sys.stdout.reconfigure(encoding='utf-8')
        except Exception:
            pass
    ap = argparse.ArgumentParser(
        description='HexArena 选手邮箱客户端',
        epilog='允许用正文或 .cpp 等附件分享源码用于联调或定位问题。严禁复制或抄袭他人源码，'
               '查实后取消该队伍与作弊者个人的比赛分数。',
    )
    ap.add_argument('--json', action='store_true', help='以 JSON 格式输出（可放在子命令前或后）')
    sub = ap.add_subparsers(dest='cmd', required=True)

    p_st = sub.add_parser('status', help='查看自己编号、未读数和公共邮箱消息数')
    p_st.add_argument('--json', dest='sub_json', action='store_true', default=argparse.SUPPRESS)

    p_team = sub.add_parser('team-status', help='只读查询自己申报的成队状态')
    p_team.add_argument('--json', dest='sub_json', action='store_true', default=argparse.SUPPRESS)

    p_in = sub.add_parser('inbox', help='查看个人收件箱（默认只取未读新私信；--last N / --all 忽略已读）')
    p_in.add_argument('--unread', action='store_true', help='显式只看未读（默认行为）')
    p_in.add_argument('--last', type=int, default=None, help='忽略已读状态，直接取最新 N 条')
    p_in.add_argument('--all', dest='all_items', action='store_true', help='忽略已读状态，取全部私信')
    p_in.add_argument('--peek', action='store_true', help='只查看不标记已读')
    p_in.add_argument('--json', dest='sub_json', action='store_true', default=argparse.SUPPRESS)

    p_send = sub.add_parser('send', help='发送私信到指定选手邮箱')
    p_send.add_argument('--to', required=True, help='收件人选手编号')
    p_post = sub.add_parser('post', help='向公共邮箱发布消息')
    for parser in (p_send, p_post):
        parser.add_argument('--subject', required=True, help='标题')
        parser.add_argument('--body', help='正文')
        parser.add_argument('--body-file', help='从文件读取正文，例如用于联调的源码文本')
        parser.add_argument('--attach', help='附加工作区内的 .exe、.cpp、.hpp、.txt 等，自动标记发送者 player_id')
        parser.add_argument('--team', help='自定义队别标签，需同时传 --attach')
        parser.add_argument('--seat', type=int, choices=(0, 1, 2), help='自定义席位标签，需同时传 --attach')
        parser.add_argument('--ver', help='自定义程序版本标签，需同时传 --attach')
        parser.add_argument('--json', dest='sub_json', action='store_true', default=argparse.SUPPRESS)

    p_ph = sub.add_parser('public-headers', help='获取公共邮箱消息头（默认只取未读新头；--last N / --all 忽略已读）')
    p_ph.add_argument('--since', default=None, help='仅返回该消息 ID 之后的新消息')
    p_ph.add_argument('--last', type=int, default=None, help='忽略已读状态，直接取最新 N 条消息头')
    p_ph.add_argument('--all', dest='all_items', action='store_true', help='忽略已读状态，取全部消息头')
    p_ph.add_argument('--peek', action='store_true', help='只查看不标记已读')
    p_ph.add_argument('--json', dest='sub_json', action='store_true', default=argparse.SUPPRESS)

    p_pr = sub.add_parser('public-read', help='按消息头 ID 读取公共邮箱正文')
    p_pr.add_argument('ids', nargs='+', help='一个或多个消息 ID')
    p_pr.add_argument('--save-attachment', action='store_true', help='同步下载附件到工作区 mailbox/attachments/')
    p_pr.add_argument('--json', dest='sub_json', action='store_true', default=argparse.SUPPRESS)

    p_watch = sub.add_parser('watch', help='发现未读邮件时提示有新邮件',
                             description='开始监听时先检查未读邮件，有未读即提示并退出。正文通过收件箱命令查看。')
    p_watch.add_argument('--box', choices=('private', 'public', 'all'), default='private',
                         help='监听邮箱（默认 private 私人邮箱）')
    p_watch.add_argument('--interval', type=float, default=2.0, help='轮询间隔秒数（默认 2）')
    p_watch.add_argument('--timeout', type=float,
                         help='最长等待秒数（默认持续等待），超时退出码为 2')
    p_watch.add_argument('--json', dest='sub_json', action='store_true', default=argparse.SUPPRESS)

    a = ap.parse_args()
    as_json = bool(a.json or getattr(a, 'sub_json', False))
    try:
        if a.cmd == 'status':
            res = status()
            if as_json:
                print(json.dumps(res, ensure_ascii=False, indent=2))
            else:
                print(f"我的编号: {res['player_id']}  |  在线编号: {', '.join(res['player_ids'])}")
                print(f"个人收件箱 ({res['personal_inbox']}): 共 {res['inbox_total']} 封，未读 {res['inbox_unread']} 封")
                print(f"公共邮箱: 共 {res['public_total']} 条，未读新头 {res['public_unread']} 条")
        elif a.cmd == 'team-status':
            result = team_status()
            if as_json:
                print(json.dumps(result, ensure_ascii=False, indent=2))
            else:
                for name, status_text in result.items():
                    print(f'{name}：{status_text}')
        elif a.cmd == 'inbox':
            res = read_inbox(unread_only=True, last=a.last, all_msgs=a.all_items, mark_read=not a.peek)
            if as_json:
                print(json.dumps(res, ensure_ascii=False, indent=2))
            else:
                print(f"个人收件箱（返回 {len(res)} 封）:")
                for m in res:
                    tag = '[未读]' if m.get('unread') else '[已读]'
                    print(f"  {tag} {m['id']} | {m['ts']} | 来自 {m['from']} | 标题: {m['subject']}")
                    for ln in str(m.get('body', '')).splitlines():
                        print(f"      {ln}")
                    att = m.get('attachment')
                    if att:
                        print(f"      [附件] {_attachment_summary(att)} ({att['size']} bytes) 已保存 -> {att['saved_path']}")
        elif a.cmd == 'send':
            body = _read_body_arg(a.body, a.body_file)
            res = send_mail(a.to, a.subject, body, attach_exe=a.attach, team=a.team, seat=a.seat, ver=a.ver)
            if as_json:
                print(json.dumps(res, ensure_ascii=False, indent=2))
            else:
                att_s = f", 附件={_attachment_summary(res['attachment'])}" if res.get('attachment') else ''
                print(f"已发送私信 -> 选手 {res['to']} (id={res['id']}, 标题={res['subject']}{att_s})")
        elif a.cmd == 'post':
            body = _read_body_arg(a.body, a.body_file)
            res = post_public(a.subject, body, attach_exe=a.attach, team=a.team, seat=a.seat, ver=a.ver)
            if as_json:
                print(json.dumps(res, ensure_ascii=False, indent=2))
            else:
                att_s = f", 附件={_attachment_summary(res['attachment'])}" if res.get('attachment') else ''
                print(f"已发布公共消息 (id={res['id']}, 标题={res['subject']}{att_s})")
        elif a.cmd == 'public-headers':
            res = list_public_headers(since_id=a.since, last=a.last, all_headers=a.all_items, mark_read=not a.peek)
            if as_json:
                print(json.dumps(res, ensure_ascii=False, indent=2))
            else:
                print(f"公共邮箱消息头（返回 {len(res)} 条）:")
                for h in res:
                    tag = '[新]' if h.get('unread') else '[旧]'
                    att = h.get('attachment')
                    att_s = f" | 附件:{_attachment_summary(att)} ({att['size']}B)" if att else ''
                    print(f"  {tag} {h['id']} | {h['ts']} | 来自 {h['from']} | 标题: {h['subject']} | 字数:{h['body_len']}{att_s} | 摘要: {h['preview']}")
        elif a.cmd == 'public-read':
            res = [read_public_body(mid, save_attachment=a.save_attachment) for mid in a.ids]
            if as_json:
                print(json.dumps(res if len(res) > 1 else res[0], ensure_ascii=False, indent=2))
            else:
                for m in res:
                    print(f"=== {m['id']} | {m['ts']} | 来自 {m['from']} | 标题: {m['subject']} ===")
                    print(m.get('body', ''))
                    att = m.get('attachment')
                    if att:
                        saved = f" -> 已保存 {att['saved_path']}" if att.get('saved_path') else ' (加 --save-attachment 可下载)'
                        print(f"[附件] {_attachment_summary(att)} ({att['size']} bytes){saved}")
        elif a.cmd == 'watch':
            if not watch(a.box, a.interval, a.timeout):
                print('监听超时：没有未读邮件。', file=sys.stderr)
                return 2
            print(json.dumps({'has_new_mail': True}) if as_json else '有新邮件')
    except MailError as e:
        print(f'错误：{e}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
