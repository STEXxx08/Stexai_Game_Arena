"""HexArena 宿主机本地 HTTP 邮局服务（不依赖工作区命名）。

功能：
1. 启动时自动扫描指定目录树中的所有 mailbox_config.json，跳过未启用/示例模板，
   建立 player_id -> (工作区目录, inbox.jsonl, attachments_dir, token) 路由表。
2. 提供本地 HTTP API 供各选手工作区内的 mail.py 调用（发私信、发公共邮箱、拉消息头、
   取正文、传递选手程序和源码附件）。
3. 将全部邮件与附件备份记录至宿主机的 data-dir/all_mail.jsonl 与 audit_attachments/，方便赛后复盘。
"""
import argparse
import base64
import binascii
import datetime
import hashlib
import hmac
import json
import os
import re
import secrets
import sys
import threading
import time
import urllib.parse
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

if __package__:
    from . import tournament
else:
    import tournament

ROOT = Path(__file__).resolve().parent.parent
INVALID_IDS = {'', 'TEMPLATE', '__TEMPLATE__', 'DISABLED', 'NONE', 'NULL', '0'}
INVALID_TOKENS = {'', 'REPLACE_WITH_UNIQUE_TOKEN', 'TEMPLATE', 'DISABLED', 'CHANGEME'}
ATTACHMENT_SUFFIXES = {'.exe', '.cpp', '.cc', '.cxx', '.h', '.hpp', '.hxx', '.txt'}


def now_iso():
    return datetime.datetime.now().astimezone().isoformat()


def validate_message(subject, body):
    if not isinstance(subject, str) or not isinstance(body, str):
        raise ValueError('标题与正文必须为文本')
    if len(subject) > 25 or len(body) > 250:
        raise ValueError('标题上限 25 字、正文上限 250 字。请将长文放入 .txt 附件中发送')


def safe_attachment_name(raw_name):
    base = Path(str(raw_name).replace('\\', '/')).name
    base = re.sub(r'[^A-Za-z0-9._-]', '_', base)
    if base.startswith('.'):
        base = 'bot' + base
    stem, suffix = os.path.splitext(base)
    if suffix.lower() not in ATTACHMENT_SUFFIXES:
        return None
    return stem[:80 - len(suffix)] + suffix


def atomic_write_bytes(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(f'.{path.name}.tmp.{os.getpid()}.{threading.get_ident()}')
    tmp.write_bytes(data)
    os.replace(tmp, path)


def atomic_write_json(path, obj):
    atomic_write_bytes(path, json.dumps(obj, ensure_ascii=False, indent=2).encode('utf-8'))


def discover_configs(roots):
    found = []
    seen_dirs = set()
    for root in roots:
        r = Path(root).resolve()
        if not r.exists():
            continue
        candidates = []
        direct = r / 'mailbox_config.json'
        if direct.is_file():
            candidates.append(direct)
        if r.is_dir():
            for p1 in sorted(r.iterdir()):
                if not p1.is_dir():
                    continue
                c1 = p1 / 'mailbox_config.json'
                if c1.is_file():
                    candidates.append(c1)
                for p2 in sorted(p1.iterdir()):
                    if p2.is_dir():
                        c2 = p2 / 'mailbox_config.json'
                        if c2.is_file():
                            candidates.append(c2)
        for cfg_path in candidates:
            ws_dir = cfg_path.parent.resolve()
            if ws_dir in seen_dirs:
                continue
            seen_dirs.add(ws_dir)
            found.append(cfg_path)
    return found


class MailHub:
    def __init__(self, scan_roots, workspace_dirs, data_dir, max_exe_mb=20, admin_token=None, team_seed_ranks=None, tournament_dir=None):
        self.scan_roots = [Path(x).resolve() for x in scan_roots]
        self.workspace_dirs = [Path(x).resolve() for x in workspace_dirs]
        self.data_dir = Path(data_dir).resolve()
        self.team_seed_ranks = team_seed_ranks
        self.tournament_dir = Path(tournament_dir).resolve() if tournament_dir else None
        self.max_exe_bytes = int(max_exe_mb) * 1024 * 1024
        self.data_dir.mkdir(parents=True, exist_ok=True)

        self.public_dir = self.data_dir / 'public'
        self.public_bodies_dir = self.public_dir / 'bodies'
        self.public_att_dir = self.public_dir / 'attachments'
        self.audit_att_dir = self.data_dir / 'audit_attachments'
        self.headers_path = self.public_dir / 'headers.jsonl'
        self.audit_log_path = self.data_dir / 'all_mail.jsonl'
        for d in (self.public_dir, self.public_bodies_dir, self.public_att_dir, self.audit_att_dir):
            d.mkdir(parents=True, exist_ok=True)

        token_file = self.data_dir / '.admin_token'
        if admin_token:
            self.admin_token = str(admin_token)
        elif token_file.is_file():
            self.admin_token = token_file.read_text(encoding='utf-8').strip()
        else:
            self.admin_token = secrets.token_hex(24)
        token_file.write_text(self.admin_token, encoding='utf-8')

        self.lock = threading.RLock()
        self.players = {}     # player_id -> info dict
        self.tokens = {}      # token -> player_id
        self.reload()

    def reload(self):
        with self.lock:
            cfg_paths = discover_configs(self.scan_roots)
            for ws in self.workspace_dirs:
                cp = ws / 'mailbox_config.json'
                if cp.is_file() and cp.resolve() not in [x.resolve() for x in cfg_paths]:
                    cfg_paths.append(cp)

            new_players = {}
            new_tokens = {}
            skipped = []
            for cp in cfg_paths:
                ws_dir = cp.parent.resolve()
                try:
                    cfg = json.loads(cp.read_text(encoding='utf-8'))
                except (OSError, json.JSONDecodeError) as e:
                    skipped.append((ws_dir, f'配置文件解析失败: {e}'))
                    continue
                if cfg.get('enabled') is not True:
                    skipped.append((ws_dir, 'enabled != true（视为示例模板/未启用）'))
                    continue
                pid = str(cfg.get('player_id', '')).strip()
                tok = str(cfg.get('token', '')).strip()
                if pid.upper() in INVALID_IDS:
                    skipped.append((ws_dir, f'player_id={pid!r} 为无效/模板编号'))
                    continue
                if tok in INVALID_TOKENS or tok.upper() in INVALID_TOKENS:
                    skipped.append((ws_dir, 'token 为空或未替换模板占位符'))
                    continue
                if pid in new_players:
                    raise RuntimeError(f'重复的 player_id={pid!r}：{new_players[pid]["ws_dir"]} 与 {ws_dir}')
                if tok in new_tokens:
                    raise RuntimeError(f'重复的 token（选手 {new_tokens[tok]} 与 {pid}）')

                inbox_rel = cfg.get('personal_inbox', 'mailbox/inbox.jsonl')
                att_rel = cfg.get('attachments_dir', 'mailbox/attachments')
                inbox_path = (ws_dir / inbox_rel).resolve()
                att_dir = (ws_dir / att_rel).resolve()
                cursor = (ws_dir / (cfg.get('read_cursor') or 'mailbox/.read_cursor.json')).resolve()
                sent = (ws_dir / (cfg.get('sent_log') or 'mailbox/sent.jsonl')).resolve()
                if not all(path.is_relative_to(ws_dir) and path != ws_dir
                           for path in (inbox_path, att_dir, cursor, sent)):
                    skipped.append((ws_dir, '邮箱文件须位于工作区内'))
                    continue
                if len({inbox_path, att_dir, cursor, sent}) != 4:
                    skipped.append((ws_dir, '邮箱状态路径不能重复'))
                    continue
                inbox_path.parent.mkdir(parents=True, exist_ok=True)
                if not inbox_path.exists():
                    inbox_path.write_text('', encoding='utf-8')
                att_dir.mkdir(parents=True, exist_ok=True)

                new_players[pid] = {
                    'player_id': pid,
                    'ws_dir': ws_dir,
                    'inbox_path': inbox_path,
                    'attachments_dir': att_dir,
                    'cursor': cursor, 'sent': sent,
                    'token': tok,
                }
                new_tokens[tok] = pid

            self.players = new_players
            self.tokens = new_tokens
            return {
                'registered': sorted(self.players.keys(), key=lambda s: (0, int(s)) if s.isdigit() else (1, s)),
                'skipped': [(str(d), why) for d, why in skipped],
            }

    def team_status(self, pid):
        with self.lock:
            source_dirs = {key: player['ws_dir'] for key, player in self.players.items()}
            locked_path = self.tournament_dir / 'teams_locked.json' if self.tournament_dir else None
            if locked_path and locked_path.is_file():
                locked = json.loads(locked_path.read_text(encoding='utf-8'))
                current = tournament.ws_clock.read_config(self.tournament_dir / 'clock_config.json').get('match_start')
                if (set(locked.get('players', [])) == set(source_dirs)
                        and (not current or locked.get('match_start') == current)):
                    if 'declaration_status' in locked:
                        return locked['declaration_status'].get(pid, {})
                    return {str(team['team_name']): '申报成功' for team in locked['teams']
                            if team.get('team_name') and team['source'] == 'mutual' and pid in team['members']}
            mode = tournament.ws_clock.read_config(source_dirs[pid] / 'clock_config.json').get('format')
            ranks = tournament.team_ranks(mode, self.team_seed_ranks, source_dirs)
            return tournament.declared_team_status(tournament.analyze_teams(source_dirs, ranks), pid)

    def clear_mail(self):
        """Clear only service-owned mail files and preserve workspace credentials."""
        with self.lock:
            for path, root in ((self.headers_path, self.data_dir), (self.audit_log_path, self.data_dir)):
                if not path.resolve().is_relative_to(root):
                    raise ValueError(f'邮箱文件超出目录：{path}')
            for directory in (self.public_bodies_dir, self.public_att_dir, self.audit_att_dir):
                if not directory.resolve().is_relative_to(self.data_dir):
                    raise ValueError(f'邮箱附件目录超出数据目录：{directory}')
            for player in self.players.values():
                workspace = player['ws_dir']
                paths = [player[key] for key in ('inbox_path', 'cursor', 'sent', 'attachments_dir')]
                if not all(path == path.resolve() and path.is_relative_to(workspace) for path in paths):
                    raise ValueError(f'邮箱状态路径超出工作区：{workspace}')
            for path in (self.headers_path, self.audit_log_path):
                atomic_write_bytes(path, b'')
            for player in self.players.values():
                atomic_write_bytes(player['inbox_path'], b'')
                player['cursor'].unlink(missing_ok=True)
                player['sent'].unlink(missing_ok=True)
                for key in ('inbox_path', 'cursor', 'sent'):
                    path = player[key]
                    for temp in path.parent.glob(f'.{path.name}.tmp.*'):
                        temp.unlink(missing_ok=True)
            for path in (self.headers_path, self.audit_log_path):
                for temp in path.parent.glob(f'.{path.name}.tmp.*'):
                    temp.unlink(missing_ok=True)
            directories = [self.public_bodies_dir, self.public_att_dir, self.audit_att_dir]
            directories.extend(p['attachments_dir'] for p in self.players.values())
            generated = re.compile(r'\.?(?:m|pub)_\d+_[0-9a-f]{6}(?:[_.].+|\.json)')
            for directory in dict.fromkeys(directories):
                for file in directory.iterdir():
                    if (file.is_file() or file.is_symlink()) and generated.fullmatch(file.name):
                        file.unlink()
            return {'cleared': True}


    def auth_player(self, token):
        if not token:
            return None
        with self.lock:
            for tk, pid in self.tokens.items():
                if hmac.compare_digest(tk, token):
                    return pid
        return None

    def _append_jsonl_locked(self, path, obj):
        path = Path(path)
        path.parent.mkdir(parents=True, exist_ok=True)
        line = json.dumps(obj, ensure_ascii=False) + '\n'
        with open(path, 'a', encoding='utf-8') as f:
            f.write(line)
            f.flush()

    def _read_jsonl_locked(self, path):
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

    def _decode_attachment(self, att, sender_id):
        if att is None or att == {}:
            return None, None, None
        if not isinstance(att, dict):
            raise ValueError('attachment 必须是一个 JSON 对象')
        fname = safe_attachment_name(att.get('filename', ''))
        if not fname:
            raise ValueError('附件只允许 .exe、.cpp、.cc、.cxx、.h、.hpp、.hxx、.txt')
        b64 = att.get('content_b64', '')
        if not isinstance(b64, str) or not b64:
            raise ValueError('附件内容不能为空')
        try:
            raw = base64.b64decode(b64.encode('ascii'), validate=True)
        except (ValueError, binascii.Error) as e:
            raise ValueError(f'附件 base64 解码失败: {e}') from e
        if len(raw) > self.max_exe_bytes:
            raise ValueError(f'附件超过大小上限 ({self.max_exe_bytes // (1024 * 1024)} MB)')
        custom = att.get('tags', {})
        if not isinstance(custom, dict):
            raise ValueError('attachment.tags 必须是一个 JSON 对象')
        tags = {'player_id': str(sender_id)}
        for key in ('team', 'ver'):
            if key in custom:
                value = custom[key]
                if not isinstance(value, str) or not value.strip() or not value.isprintable():
                    raise ValueError(f'附件标签 {key} 必须是非空的单行文本')
                tags[key] = value.strip()
        if 'seat' in custom:
            seat = custom['seat']
            if type(seat) not in (int, str) or str(seat) not in ('0', '1', '2'):
                raise ValueError('附件标签 seat 必须为 0、1 或 2')
            tags['seat'] = int(seat)
        meta = {'filename': fname, 'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest(), 'tags': tags}
        return fname, raw, meta

    def status_for(self, pid):
        with self.lock:
            pids = sorted(self.players.keys(), key=lambda s: (0, int(s)) if s.isdigit() else (1, s))
            pub_cnt = len(self._read_jsonl_locked(self.headers_path))
            return {'player_id': pid, 'player_ids': pids, 'public_total': pub_cnt}

    def send_private(self, sender_id, to_id, subject, body, attachment=None):
        validate_message(subject, body)
        to_id = str(to_id).strip()
        fname, raw, att_meta = self._decode_attachment(attachment, sender_id)
        with self.lock:
            if to_id not in self.players:
                raise KeyError(f'收件人编号未注册: {to_id}')
            target = self.players[to_id]
            msg_id = f"m_{int(time.time() * 1000)}_{uuid.uuid4().hex[:6]}"
            if raw is not None:
                disk_name = f"{msg_id}_{fname}"
                dst_file = target['attachments_dir'] / disk_name
                atomic_write_bytes(dst_file, raw)
                atomic_write_bytes(self.audit_att_dir / disk_name, raw)
                rel_saved = dst_file.relative_to(target['ws_dir']).as_posix()
                att_meta['saved_path'] = rel_saved

            msg = {
                'id': msg_id,
                'ts': now_iso(),
                'from': sender_id,
                'to': to_id,
                'subject': str(subject or '').strip() or '(无标题)',
                'body': str(body or ''),
                'attachment': att_meta,
            }
            self._append_jsonl_locked(target['inbox_path'], msg)
            audit_rec = dict(msg)
            audit_rec['kind'] = 'private'
            self._append_jsonl_locked(self.audit_log_path, audit_rec)
            return msg

    def post_public(self, sender_id, subject, body, attachment=None):
        validate_message(subject, body)
        fname, raw, att_meta = self._decode_attachment(attachment, sender_id)
        with self.lock:
            msg_id = f"pub_{int(time.time() * 1000)}_{uuid.uuid4().hex[:6]}"
            if raw is not None:
                disk_name = f"{msg_id}_{fname}"
                atomic_write_bytes(self.public_att_dir / disk_name, raw)
                atomic_write_bytes(self.audit_att_dir / disk_name, raw)

            body_text = str(body or '')
            header = {
                'id': msg_id,
                'ts': now_iso(),
                'from': sender_id,
                'subject': str(subject or '').strip() or '(无标题)',
                'body_len': len(body_text),
                'preview': body_text.replace('\r', ' ').replace('\n', ' ')[:60],
                'attachment': att_meta,
            }
            full = dict(header)
            full['body'] = body_text
            if att_meta:
                full['attachment_disk_name'] = disk_name
            atomic_write_json(self.public_bodies_dir / f'{msg_id}.json', full)
            self._append_jsonl_locked(self.headers_path, header)

            audit_rec = dict(full)
            audit_rec['kind'] = 'public'
            self._append_jsonl_locked(self.audit_log_path, audit_rec)
            return header

    def list_public_headers(self, since_id=None, last=50):
        with self.lock:
            headers = self._read_jsonl_locked(self.headers_path)
            if since_id:
                idx = next((i for i, h in enumerate(headers) if h.get('id') == since_id), -1)
                if idx >= 0:
                    headers = headers[idx + 1:]
            if last is not None and last > 0:
                headers = headers[-last:]
            return headers

    def read_public_body(self, msg_id):
        safe_id = str(msg_id).strip()
        if '/' in safe_id or '\\' in safe_id or '..' in safe_id:
            raise ValueError('非法消息 ID')
        p = self.public_bodies_dir / f'{safe_id}.json'
        if not p.is_file():
            raise KeyError(f'找不到公共消息: {safe_id}')
        data = json.loads(p.read_text(encoding='utf-8'))
        data.pop('attachment_disk_name', None)
        return data

    def read_public_attachment(self, msg_id):
        safe_id = str(msg_id).strip()
        if '/' in safe_id or '\\' in safe_id or '..' in safe_id:
            raise ValueError('非法消息 ID')
        p = self.public_bodies_dir / f'{safe_id}.json'
        if not p.is_file():
            raise KeyError(f'找不到公共消息: {safe_id}')
        data = json.loads(p.read_text(encoding='utf-8'))
        disk_name = data.get('attachment_disk_name')
        att = data.get('attachment')
        if not disk_name or not att:
            raise KeyError(f'该公共消息没有附件: {safe_id}')
        fpath = self.public_att_dir / disk_name
        if not fpath.is_file():
            raise KeyError(f'附件文件丢失: {disk_name}')
        return att['filename'], att['sha256'], fpath.read_bytes()

    def admin_send(self, to_id, subject, body):
        targets = sorted(self.players.keys()) if str(to_id).upper() == 'ALL' else [str(to_id).strip()]
        sent = []
        for t in targets:
            sent.append(self.send_private('HOST', t, subject, body, attachment=None))
        return sent


def make_handler(hub):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def log_message(self, fmt, *args):
            pass

        def _send_json(self, code, obj):
            raw = json.dumps(obj, ensure_ascii=False).encode('utf-8')
            self.send_response(code)
            self.send_header('Content-Type', 'application/json; charset=utf-8')
            self.send_header('Content-Length', str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def _read_json_body(self):
            cl = int(self.headers.get('Content-Length') or 0)
            if cl <= 0 or cl > hub.max_exe_bytes * 2 + (1 << 20):
                raise ValueError('请求体大小超出限制或为空')
            raw = self.rfile.read(cl)
            return json.loads(raw.decode('utf-8'))

        def _require_player(self):
            tok = self.headers.get('X-Mail-Token', '')
            pid = hub.auth_player(tok)
            if not pid:
                self._send_json(401, {'error': '无效或缺失 X-Mail-Token'})
                return None
            return pid

        def _require_admin(self):
            tok = self.headers.get('X-Admin-Token', '')
            if not tok or not hmac.compare_digest(tok, hub.admin_token):
                self._send_json(401, {'error': '无效或缺失 X-Admin-Token'})
                return False
            return True

        def do_GET(self):
            parsed = urllib.parse.urlparse(self.path)
            path = parsed.path
            qs = urllib.parse.parse_qs(parsed.query)

            if path == '/api/health':
                with hub.lock:
                    pids = sorted(hub.players.keys(), key=lambda s: (0, int(s)) if s.isdigit() else (1, s))
                return self._send_json(200, {'ok': True, 'players': pids})

            pid = self._require_player()
            if not pid:
                return

            if path == '/api/team-status':
                try:
                    return self._send_json(200, hub.team_status(pid))
                except (ValueError, OSError, SystemExit):
                    return self._send_json(503, {'error': '成队状态暂不可用，请联系主办方'})
            if path == '/api/status':
                return self._send_json(200, hub.status_for(pid))
            if path == '/api/public/headers':
                since = (qs.get('since') or [None])[0]
                last_raw = (qs.get('last') or ['50'])[0]
                last = int(last_raw) if last_raw.isdigit() else 50
                return self._send_json(200, {'headers': hub.list_public_headers(since_id=since, last=last)})
            if path.startswith('/api/public/body/'):
                mid = urllib.parse.unquote(path[len('/api/public/body/'):])
                try:
                    return self._send_json(200, hub.read_public_body(mid))
                except ValueError as e:
                    return self._send_json(400, {'error': str(e)})
                except KeyError as e:
                    return self._send_json(404, {'error': str(e)})
            if path.startswith('/api/public/attachment/'):
                mid = urllib.parse.unquote(path[len('/api/public/attachment/'):])
                try:
                    fname, sha, data = hub.read_public_attachment(mid)
                except ValueError as e:
                    return self._send_json(400, {'error': str(e)})
                except KeyError as e:
                    return self._send_json(404, {'error': str(e)})
                self.send_response(200)
                self.send_header('Content-Type', 'application/octet-stream')
                self.send_header('Content-Length', str(len(data)))
                self.send_header('X-Attachment-Name', fname)
                self.send_header('X-Attachment-Sha256', sha)
                self.end_headers()
                self.wfile.write(data)
                return

            return self._send_json(404, {'error': f'未知接口: {path}'})

        def do_POST(self):
            parsed = urllib.parse.urlparse(self.path)
            path = parsed.path

            if path.startswith('/api/admin/'):
                if not self._require_admin():
                    return
                if path == '/api/admin/reload':
                    info = hub.reload()
                    return self._send_json(200, info)
                if path == '/api/admin/send':
                    try:
                        data = self._read_json_body()
                        sent = hub.admin_send(data.get('to', ''), data.get('subject', ''), data.get('body', ''))
                        return self._send_json(200, {'sent': len(sent), 'ids': [m['id'] for m in sent]})
                    except (ValueError, KeyError) as e:
                        return self._send_json(400, {'error': str(e)})
                return self._send_json(404, {'error': f'未知管理接口: {path}'})

            pid = self._require_player()
            if not pid:
                return

            try:
                data = self._read_json_body()
            except (ValueError, json.JSONDecodeError) as e:
                return self._send_json(400, {'error': str(e)})

            if path == '/api/send':
                try:
                    msg = hub.send_private(pid, data.get('to', ''), data.get('subject', ''),
                                           data.get('body', ''), data.get('attachment'))
                    return self._send_json(200, msg)
                except ValueError as e:
                    return self._send_json(400, {'error': str(e)})
                except KeyError as e:
                    return self._send_json(404, {'error': str(e)})

            if path == '/api/post':
                try:
                    hdr = hub.post_public(pid, data.get('subject', ''), data.get('body', ''), data.get('attachment'))
                    return self._send_json(200, hdr)
                except ValueError as e:
                    return self._send_json(400, {'error': str(e)})

            return self._send_json(404, {'error': f'未知接口: {path}'})

    return Handler


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        try:
            sys.stdout.reconfigure(encoding='utf-8')
        except Exception:
            pass
    ap = argparse.ArgumentParser(
        description='HexArena 宿主机 HTTP 邮局服务',
        epilog='发送与发布接口支持 attachment.tags 中的 team、seat（0/1/2）、ver，player_id 由认证选手编号自动填写。',
    )
    ap.add_argument('--host', default='127.0.0.1')
    ap.add_argument('--port', type=int, default=18765)
    ap.add_argument('--scan-root', action='append', default=[], help='扫描工作区的根目录（可传多次）')
    ap.add_argument('--workspaces', nargs='*', default=[], help='显式指定工作区目录列表')
    ap.add_argument('--data-dir', default=str(ROOT / 'host' / 'mail_data'))
    ap.add_argument('--max-exe-mb', type=int, default=20)
    ap.add_argument('--admin-token', default=None)
    ap.add_argument('--team-seed-ranks', type=Path, help='团队赛正式排名 JSON')
    ap.add_argument('--tournament-dir', type=Path, help='赛务输出目录，用于锁队后查看收卷状态')
    ap.add_argument('command', nargs='?', choices=('serve', 'clear-mail'), default='serve')
    ap.add_argument('--force', action='store_true', help='确认清空上一场邮局数据，先停止服务')

    a = ap.parse_args()

    if a.command == 'clear-mail' and not a.force:
        ap.error('clear-mail 需要 --force')
    scan_roots = a.scan_root or ([] if a.workspaces else [str(ROOT)])
    hub = MailHub(scan_roots, a.workspaces, a.data_dir, max_exe_mb=a.max_exe_mb, admin_token=a.admin_token,
                  team_seed_ranks=a.team_seed_ranks, tournament_dir=a.tournament_dir)
    if a.command == 'clear-mail':
        # Bind the usual endpoint to detect a running service and prevent concurrent restart.
        with ThreadingHTTPServer((a.host, a.port), make_handler(hub)):
            hub.clear_mail()
        print('[MailHub] 已清空上场邮件、附件与读信状态')
        return
    print(f'[MailHub] 监听 http://{a.host}:{a.port}')
    print(f'[MailHub] 审计数据目录: {hub.data_dir}')
    print(f'[MailHub] Admin Token: {hub.admin_token}')
    for pid in sorted(hub.players.keys(), key=lambda s: (0, int(s)) if s.isdigit() else (1, s)):
        print(f'  [OK] 选手 {pid:<4s} -> {hub.players[pid]["ws_dir"]}')
    for ws, why in hub.reload()['skipped']:
        print(f'  [SKIP] {ws} ({why})')

    srv = ThreadingHTTPServer((a.host, a.port), make_handler(hub))
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print('\n[MailHub] 正在关闭...')
    finally:
        srv.server_close()


if __name__ == '__main__':
    main()
