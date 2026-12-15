#!/usr/bin/env python3
"""Standard-library integration tests: real sockets, bytes, files and lock events.
No fixtures in the user's server_files/ or client_files/ are modified.
"""
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import socket
import struct
import subprocess
import tempfile
import time
import traceback
import sys

ROOT = Path(__file__).resolve().parents[1]
ART = ROOT / 'tests' / 'artifacts'
ART.mkdir(exist_ok=True)
RESULTS = []
RECORDS = []
SERVERS = []
BUILD = {}
USERS = ['Ken', 'Barbie', 'Alice', 'Bob', 'David', 'Carol']


def check(condition, message='assertion failed'):
    if not condition:
        raise AssertionError(message)


class Peer:
    def __init__(self, server, user='Ken', fragment=False):
        self.s = socket.create_connection(('127.0.0.1', server.port), timeout=8)
        self.s.settimeout(25)
        self.line_send('HELLO ' + user, fragment)
        self.greeting = self.line()

    def line_send(self, line, fragment=False):
        data = (line + '\n').encode()
        if fragment:
            for b in data:
                self.s.sendall(bytes([b]))
        else:
            self.s.sendall(data)

    def line(self):
        data = bytearray()
        while not data.endswith(b'\n'):
            b = self.s.recv(1)
            if not b:
                raise EOFError('unexpected socket EOF')
            data += b
        return data[:-1].decode()

    def exact(self, n):
        data = bytearray()
        while len(data) < n:
            chunk = self.s.recv(min(65536, n - len(data)))
            if not chunk:
                raise EOFError('short transfer')
            data += chunk
        return bytes(data)

    def cmd(self, text):
        self.line_send(text)
        return self.line()

    def ok(self, text):
        response = self.cmd(text)
        check(response.startswith('OK'), response)
        return response

    def error(self, text, reason=''):
        response = self.cmd(text)
        check(response.startswith('ERR') and reason in response, response)
        return response

    def upload(self, name, data, mode='o', fragment=False):
        check(self.cmd(f'write {name} {mode} {len(data)}') == 'READY')
        if fragment:
            for offset in range(0, len(data), 137):
                self.s.sendall(data[offset:offset + 137])
        else:
            self.s.sendall(data)
        self.line_send('COMMIT')
        response = self.line()
        check(response == 'OK Write complete', response)

    def begin_read(self, name):
        header = self.cmd('read ' + name)
        check(header.startswith('DATA '), header)
        return self.exact(int(header.split()[1]))

    def finish_read(self):
        self.line_send('ACK')
        check(self.line() == 'OK Read complete')

    def download(self, name):
        data = self.begin_read(name)
        self.finish_read()
        return data

    def close(self):
        self.s.close()


class Server:
    def __init__(self, demo=False, label=None):
        self.tmp = tempfile.TemporaryDirectory(prefix='aos-hw2-')
        self.cwd = Path(self.tmp.name)
        self.label = label or ('demo' if demo else 'normal')
        self.path = ART / (self.label + '_server.log')
        self.log = self.path.open('w')
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        self.process = subprocess.Popen([str(ROOT / 'server'), str(self.port)] + (['--demo'] if demo else []),
                                        cwd=self.cwd, stdout=self.log, stderr=subprocess.STDOUT)
        self.peers = []
        SERVERS.append(self)
        self.wait('[SERVER] listening')

    def peer(self, user='Ken', **kwargs):
        p = Peer(self, user, **kwargs)
        self.peers.append(p)
        return p

    def text(self):
        return self.path.read_text()

    def wait(self, needle, start=0):
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            text = self.text()[start:]
            if needle in text:
                return text
            if self.process.poll() is not None:
                raise AssertionError('server exited: ' + self.text()[-2000:])
            time.sleep(.005)
        raise AssertionError('missing event: ' + needle)

    def mark(self):
        return len(self.text())

    def lock(self, event, name, user, mode, start=0):
        return self.wait(f'[LOCK] {event} file={name} user={user} mode={mode}', start)

    def close(self):
        for p in self.peers:
            p.close()
        # Let EOF cleanup finish so the retained log records every lock release.
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            text = self.text()
            if text.count('[LOCK] ACQUIRED ') == text.count('[LOCK] RELEASED '):
                break
            time.sleep(.005)
        self.process.terminate()
        try:
            self.process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        self.log.close()
        self.tmp.cleanup()


def case(name, expected, func):
    started_ns = time.time_ns()
    started = time.monotonic()
    marks = {s.label: len(s.text().splitlines()) for s in SERVERS}
    details = {}
    try:
        actual = func() or '符合預期；已由實際 TCP／檔案／事件斷言驗證'
        if isinstance(actual, dict):
            details = actual.copy()
            actual = details.pop('actual')
        RESULTS.append((name, expected, str(actual).replace('|', '/'), 'PASS'))
        print('PASS ' + name, flush=True)
    except Exception as exc:
        RESULTS.append((name, expected, str(exc).replace('|', '/'), 'FAIL'))
        print('FAIL ' + name + ': ' + str(exc), flush=True)
        traceback.print_exc()
    row = RESULTS[-1]
    events = []
    for s in SERVERS:
        events.extend(parse_events(s, marks.get(s.label, 0)))
    RECORDS.append(dict(name=name, expected=expected, actual=row[2], status=row[3],
                        started_ns=started_ns, finished_ns=time.time_ns(),
                        duration_seconds=round(time.monotonic() - started, 6),
                        evidence=details, lock_events=events))


def parse_events(server, start_line=0):
    events = []
    pattern = (r'^\[(\d+)\.(\d{9})\] \[LOCK\] (REQUEST|WAITING|ACQUIRED|RELEASED) '
               r'file=(\S+) user=(\S+) mode=(READ|WRITE) ticket=(\d+) readers=(\d+) writer=(\S+)$')
    for index, line in enumerate(server.text().splitlines()[start_line:], start_line + 1):
        m = re.match(pattern, line)
        if m:
            sec, ns, event, name, user, mode, ticket, readers, writer = m.groups()
            events.append(dict(server=server.label, log_line=index, timestamp=f'{sec}.{ns}',
                               timestamp_ns=int(sec) * 1000000000 + int(ns), event=event,
                               filename=name, user=user, mode=mode, ticket=int(ticket),
                               active_readers=int(readers), active_writer=writer))
    return events


def protection(s):
    peers = {}
    def six():
        for u in USERS:
            peers[u] = s.peer(u)
        for u, p in peers.items():
            check(p.greeting == f'OK {u} ' + ('AOS-students' if u in USERS[:3] else 'CSE-students'))
            p.ok('whoami')
        processes = []
        try:
            for u in USERS:
                process = subprocess.Popen([str(ROOT / 'client'), '127.0.0.1', str(s.port), u],
                                           cwd=s.cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                           stderr=subprocess.PIPE, text=True)
                processes.append(process)
                check(process.stdout.readline().startswith(f'OK {u} '))
            for process in processes:
                output, error = process.communicate('whoami\nexit\n', timeout=10)
                check(process.returncode == 0, output + error)
        finally:
            for process in processes:
                if process.poll() is None:
                    process.kill(); process.wait()
        return '六條協定連線及六個真正 C Client 同時保持開啟，username/group 均正確'
    case('P01 六個使用者同時連線', '六名使用者成功登入並可操作', six)
    k, g, other = peers['Ken'], peers['Barbie'], peers['Bob']
    def capabilities():
        start = s.mark()
        k.ok('create cap.txt rwr---')
        text = s.wait('[CAPABILITY][CREATE] Carol: Empty', start)
        for u, rights in [('Ken', 'rw'), ('Barbie', 'r-'), ('Alice', 'r-')]:
            check(f'[CREATE] {u}: cap.txt:{rights}' in text)
        for u in USERS[3:]:
            check(f'[CREATE] {u}: Empty' in text)
    case('P02 建立真正 per-user Capability Lists', 'Owner rw、同群 r-、其他 Empty', capabilities)
    data = b'Operating Systems\ntext\x00binary\xff\n'
    def owner():
        k.upload('cap.txt', data)
        check(k.download('cap.txt') == data)
    case('P03 Owner read/write', 'Owner 可完整上傳下載', owner)
    case('P04 Group read', '同群可讀', lambda: check(g.download('cap.txt') == data))
    case('P05 拒絕未授權 Group write', '缺少 WRITE capability，不傳資料', lambda: g.error('write cap.txt o 10', 'No WRITE'))
    case('P06 拒絕 Others read/write', '無 capability 拒絕讀寫', lambda: (other.error('read cap.txt', 'No READ'), other.error('write cap.txt o 2', 'No WRITE')) and None)
    def group_write():
        k.ok('changemode cap.txt rwrw--')
        g.upload('cap.txt', b'group')
        check(g.download('cap.txt') == b'group')
    case('P07 Group write', '權限改變後同群可寫', group_write)
    def others():
        k.ok('changemode cap.txt rwrwrw')
        other.upload('cap.txt', b'other')
        check(other.download('cap.txt') == b'other')
    case('P08 Others read/write', '其他群組可讀寫', others)
    def overwrite():
        k.upload('cap.txt', b'long old value')
        k.upload('cap.txt', b'new')
        check((s.cwd / 'server_files/cap.txt').read_bytes() == b'new')
    case('P09 Overwrite', '完整取代、不殘留舊尾端', overwrite)
    def append():
        k.upload('cap.txt', b'\x00append\xff', 'a')
        check(k.download('cap.txt') == b'new\x00append\xff')
    case('P10 Append', '精確串接二進位資料', append)
    def revoke():
        start = s.mark()
        k.ok('changemode cap.txt rw----')
        text = s.wait('[CAPABILITY][AFTER] Carol: Empty', start)
        check('[BEFORE] Barbie: cap.txt:rw' in text)
        check('[AFTER] Barbie: Empty' in text)
        g.error('read cap.txt', 'No READ')
        other.error('write cap.txt o 0', 'No WRITE')
    case('P11 changemode 立即撤銷及移除 entry', 'Before/After 正確，之後操作拒絕', revoke)
    case('P12 非 Owner changemode', '只有 Owner 可變更', lambda: g.error('changemode cap.txt rwrwrw', 'Only owner'))
    def invalid_modes():
        for mode in ['rwx---', 'wr----', 'rw---', 'rw-----', 'rrrrrr']:
            k.error('create invalid.txt ' + mode, 'Invalid permission')
            k.error('changemode cap.txt ' + mode, 'Invalid permission')
    case('P13 非法權限格式', 'create/changemode 均拒絕', invalid_modes)
    case('P14 不存在檔案', 'read/write/changemode 拒絕', lambda: (k.error('read missing', 'not found'), k.error('write missing o 0', 'not found'), k.error('changemode missing rw----', 'not found')) and None)
    case('P15 重複建立', '不覆寫現有檔案', lambda: k.error('create cap.txt rw----', 'already exists'))
    def empty():
        k.ok('create empty.bin rw----')
        check(k.download('empty.bin') == b'')
        k.upload('empty.bin', b'')
        k.upload('empty.bin', b'', 'a')
        check(k.download('empty.bin') == b'')
    case('P16 0-byte transfer', '空檔建立、讀、覆寫與附加正確', empty)
    large = bytes(range(256)) * (10 * 1024 * 1024 // 256)
    def ten_mb():
        k.ok('create large.bin rw----')
        k.upload('large.bin', large)
        downloaded = k.download('large.bin')
        digest = hashlib.sha256(large).hexdigest()
        check(hashlib.sha256(downloaded).hexdigest() == digest)
        check(hashlib.sha256((s.cwd / 'server_files/large.bin').read_bytes()).hexdigest() == digest)
        return f'10 MiB = {len(downloaded)} bytes；SHA-256={digest}'
    case('P17 10 MiB binary / SHA-256', '上傳、server 檔案、下載雜湊一致', ten_mb)
    def invalid_user():
        p = s.peer('Mallory')
        check(p.greeting.startswith('ERR Unknown'))
    case('P18 未知使用者', '拒絕登入', invalid_user)
    def paths():
        for name in ['../outside', '/tmp/outside', 'a/b', '.hidden', 'a..b', 'x' * 256, 'bad;name', 'a\\b']:
            k.error(f'create {name} rw----', 'Invalid filename')
        check(not (s.cwd / 'outside').exists())
    case('P19 Path traversal / illegal filename', '拒絕目錄、過長名稱與 shell 字元', paths)
    def malformed():
        for cmd in ['nonsense', 'read', 'read cap.txt extra', 'write cap.txt x 0', 'write cap.txt o -1', 'write cap.txt o 1073741825', 'whoami AOS-students']:
            k.error(cmd)
        p = s.peer()
        p.s.sendall(b'x' * 1100 + b'\n')
        check(p.line().startswith('ERR Invalid or overlong'))
        for bad in [b'whoami\x00bad\n', b'whoami\r\n']:
            p = s.peer(); p.s.sendall(bad)
            check(p.line().startswith('ERR'))
        k.ok('whoami')
    case('P20 無效指令與過長／NUL 輸入', '拒絕並維持其他連線正常', malformed)
    def fragmented():
        p = s.peer(fragment=True)
        p.line_send('create fragment.bin rw----', fragment=True)
        check(p.line().startswith('OK'))
        payload = os.urandom(32771)
        p.upload('fragment.bin', payload, fragment=True)
        check(p.download('fragment.bin') == payload)
        p.s.sendall(b'whoami\nhelp\n')
        check(p.line().startswith('OK Ken'))
        check(p.line().startswith('OK create'))
    case('P21 TCP fragmentation / coalescing', '逐 byte 指令、分塊 binary、合併指令邊界正確', fragmented)
    def listing():
        header = k.cmd('ls')
        check(header.startswith('LIST '))
        rows = [k.line().split() for _ in range(int(header.split()[1]))]
        row = next(row for row in rows if row[0] == 'cap.txt')
        check(row[1:4] == ['Ken', 'AOS-students', 'rw----'])
        check(int(row[4]) == len(b'new\x00append\xff') and int(row[5]) <= int(row[6]))
    case('P22 metadata / ls', 'Owner/Group/Mode/Size/Times 正確', listing)
    def cli():
        local = s.cwd / 'client_files/Ken'
        local.mkdir(parents=True, exist_ok=True)
        payload = b'C client round trip\x00\xff'
        (local / 'cli.bin').write_bytes(payload)
        result = subprocess.run([str(ROOT / 'client'), '127.0.0.1', str(s.port), 'Ken'], cwd=s.cwd,
                                input='create cli.bin rwr---\nwrite cli.bin o\nread cli.bin\nls\nwhoami\nhelp\nexit\n',
                                text=True, capture_output=True, timeout=15)
        check(result.returncode == 0, result.stdout + result.stderr)
        result2 = subprocess.run([str(ROOT / 'client'), '127.0.0.1', str(s.port), 'Barbie'], cwd=s.cwd,
                                 input='read cli.bin\nexit\n', text=True, capture_output=True, timeout=15)
        check(result2.returncode == 0, result2.stdout + result2.stderr)
        check((s.cwd / 'client_files/Barbie/cli.bin').read_bytes() == payload)
        check((local / 'cli.bin').read_bytes() == payload)
        (ART / 'c_client.log').write_text(result.stdout + '\n' + result2.stdout)
    case('P23 真正 C Client 與每人獨立下載目錄', 'C CLI 上下傳、輔助指令、不同使用者目錄正確', cli)
    def symlink():
        outside = s.cwd / 'outside.txt'; outside.write_text('protected')
        (s.cwd / 'server_files/link.txt').symlink_to(outside)
        k.error('create link.txt rw----', 'Cannot create')
        check(outside.read_text() == 'protected')
    case('P24 Server symlink rejection', '不透過符號連結覆寫外部檔案', symlink)
    def incomplete():
        k.ok('create atomic.bin rwrwrw'); k.upload('atomic.bin', b'original')
        for mode in ['o', 'a']:
            p = s.peer('Alice'); start = s.mark()
            check(p.cmd(f'write atomic.bin {mode} 100') == 'READY')
            p.s.sendall(b'partial'); p.close()
            s.lock('RELEASED', 'atomic.bin', 'Alice', 'WRITE', start)
            check(k.download('atomic.bin') == b'original')
        p = s.peer('Alice'); start = s.mark()
        check(p.cmd('write atomic.bin o 3') == 'READY')
        p.s.sendall(b'new'); p.close()  # complete bytes but missing COMMIT
        s.lock('RELEASED', 'atomic.bin', 'Alice', 'WRITE', start)
        check(k.download('atomic.bin') == b'original')
        check(not list((s.cwd / 'server_files').glob('.upload-*')))
    case('P25 Incomplete overwrite/append / COMMIT', '原始檔完整、暫存清除、鎖釋放', incomplete)
    def owner_permissions():
        k.ok('create owner_modes.bin -w----')
        k.upload('owner_modes.bin', b'write-only')
        k.error('read owner_modes.bin', 'No READ')
        k.ok('changemode owner_modes.bin ------')
        k.error('write owner_modes.bin o 0', 'No WRITE')
        k.ok('changemode owner_modes.bin r-----')
        check(k.download('owner_modes.bin') == b'write-only')
        k.error('write owner_modes.bin o 0', 'No WRITE')
    case('P26 Owner 亦依 Capability 授權', 'write-only、無權限、read-only 不互相混淆，Owner 可恢復 mode', owner_permissions)


def synchronization(s):
    k = s.peer('Ken')
    payload = os.urandom(128 * 1024)
    pool = concurrent.futures.ThreadPoolExecutor(max_workers=6)

    def setup(name):
        k.ok(f'create {name} rwrwrw'); k.upload(name, payload)
        return s.mark()

    def ordered(text, *events):
        positions = [text.index(event) for event in events]
        check(positions == sorted(positions) and len(set(positions)) == len(events), str(positions))

    def rr():
        name = 'rr.bin'; start = setup(name)
        a, b = s.peer('Barbie'), s.peer('Alice')
        check(a.begin_read(name) == payload)  # ACK withheld: lock remains held
        check(b.begin_read(name) == payload)
        text = s.lock('ACQUIRED', name, 'Alice', 'READ', start)
        check(re.search(r'ACQUIRED file=rr.bin user=Alice mode=READ .*readers=2 writer=none', text))
        check(f'RELEASED file={name}' not in text)
        a.finish_read(); b.finish_read()
        s.lock('RELEASED', name, 'Alice', 'READ', start)
        return '第二個 READ ACQUIRED 時 readers=2，兩個 ACK 前都沒有 RELEASED'
    case('S01 Read + Read overlap', '兩 Reader 同時持鎖，readers=2', rr)

    def rw():
        name = 'rw.bin'; start = setup(name)
        a, b, w = s.peer('Barbie'), s.peer('Alice'), s.peer('Bob')
        a.begin_read(name); b.begin_read(name)
        future = pool.submit(w.cmd, f'write {name} o 3')
        s.lock('WAITING', name, 'Bob', 'WRITE', start)
        a.finish_read(); s.lock('RELEASED', name, 'Barbie', 'READ', start)
        check(not future.done(), 'writer admitted with active reader')
        b.finish_read(); check(future.result(timeout=10) == 'READY')
        w.s.sendall(b'newCOMMIT\n'); check(w.line().startswith('OK'))
        text = s.lock('RELEASED', name, 'Bob', 'WRITE', start)
        ordered(text, 'ACQUIRED file=rw.bin user=Barbie', 'ACQUIRED file=rw.bin user=Alice',
                'WAITING file=rw.bin user=Bob', 'RELEASED file=rw.bin user=Barbie',
                'RELEASED file=rw.bin user=Alice', 'ACQUIRED file=rw.bin user=Bob')
        return 'Writer WAITING；兩名 Reader RELEASED 之後才 ACQUIRED'
    case('S02 Read + Write blocking', 'Writer 等待所有 Reader', rw)

    def wr():
        name = 'wr.bin'; start = setup(name)
        w, r = s.peer('Alice'), s.peer('Bob')
        check(w.cmd(f'write {name} o 3') == 'READY')
        future = pool.submit(r.download, name)
        s.lock('WAITING', name, 'Bob', 'READ', start)
        check(not future.done())
        w.s.sendall(b'newCOMMIT\n'); check(w.line().startswith('OK'))
        check(future.result(timeout=10) == b'new')
        text = s.lock('RELEASED', name, 'Bob', 'READ', start)
        ordered(text, 'ACQUIRED file=wr.bin user=Alice', 'WAITING file=wr.bin user=Bob',
                'RELEASED file=wr.bin user=Alice', 'ACQUIRED file=wr.bin user=Bob')
    case('S03 Write + Read blocking', 'Reader 等待 Writer 完整上傳', wr)

    def ww():
        name = 'ww.bin'; start = setup(name)
        a, b = s.peer('Alice'), s.peer('Bob')
        check(a.cmd(f'write {name} o 1') == 'READY')
        future = pool.submit(b.cmd, f'write {name} a 1')
        s.lock('WAITING', name, 'Bob', 'WRITE', start); check(not future.done())
        a.s.sendall(b'ACOMMIT\n'); check(a.line().startswith('OK'))
        check(future.result(timeout=10) == 'READY')
        b.s.sendall(b'BCOMMIT\n'); check(b.line().startswith('OK'))
        check(k.download(name) == b'AB')
        text = s.lock('RELEASED', name, 'Bob', 'WRITE', start)
        ordered(text, 'ACQUIRED file=ww.bin user=Alice', 'WAITING file=ww.bin user=Bob',
                'RELEASED file=ww.bin user=Alice', 'ACQUIRED file=ww.bin user=Bob')
    case('S04 Write + Write exclusion', 'Writer 不重疊且 append 結果 AB', ww)

    def different():
        setup('diff_a.bin'); start = setup('diff_b.bin')
        a, b = s.peer('Alice'), s.peer('Bob')
        check(a.cmd('write diff_a.bin o 1') == 'READY')
        check(b.download('diff_b.bin') == payload)
        text = s.lock('RELEASED', 'diff_b.bin', 'Bob', 'READ', start)
        check('ACQUIRED file=diff_a.bin user=Alice' in text)
        check('RELEASED file=diff_a.bin user=Alice' not in text)
        a.s.sendall(b'XCOMMIT\n'); check(a.line().startswith('OK'))
        return 'A 的 WRITE 鎖仍持有時，B 已 ACQUIRED 並完成 READ/RELEASED'
    case('S05 Different files concurrent', '不同檔案可並行', different)

    def disconnect():
        name = 'disconnect.bin'; start = setup(name)
        a, b = s.peer('Alice'), s.peer('Bob')
        a.begin_read(name)
        future = pool.submit(b.cmd, f'write {name} o 1')
        s.lock('WAITING', name, 'Bob', 'WRITE', start)
        a.close(); check(future.result(timeout=10) == 'READY')
        b.close(); s.lock('RELEASED', name, 'Bob', 'WRITE', start)
        check(k.download(name) == payload)
        return '未 ACK Reader 斷線後 Writer 取得鎖；未上傳 Writer 斷線後原檔可讀'
    case('S06 Client disconnect lock cleanup', '讀取/上傳失敗皆釋鎖', disconnect)

    def revoke():
        name = 'revoke.bin'; start = setup(name)
        holder, waiting = s.peer('Alice'), s.peer('Barbie')
        holder.begin_read(name)
        future = pool.submit(waiting.cmd, f'write {name} o 1')
        s.lock('WAITING', name, 'Barbie', 'WRITE', start)
        k.ok(f'changemode {name} rw----')
        check(not future.done())
        holder.finish_read()  # in-flight grant survives the mode update
        check('revoked while waiting' in future.result(timeout=10))
        text = s.lock('RELEASED', name, 'Barbie', 'WRITE', start)
        check(f'file={name} query=WRITE result=denied stage=recheck' in text)
        check(k.download(name) == payload)
    case('S07 Concurrent changemode / recheck', '正在讀取可完成；等待操作重新授權後拒絕', revoke)

    def fairness():
        name = 'fair.bin'; start = setup(name)
        a, w, r = s.peer('Alice'), s.peer('Bob'), s.peer('Carol')
        a.begin_read(name)
        writer = pool.submit(w.cmd, f'write {name} o 1')
        s.lock('WAITING', name, 'Bob', 'WRITE', start)
        reader = pool.submit(r.download, name)
        s.lock('WAITING', name, 'Carol', 'READ', start)
        a.finish_read(); check(writer.result(timeout=10) == 'READY')
        check(not reader.done())
        w.s.sendall(b'FCOMMIT\n'); check(w.line().startswith('OK'))
        check(reader.result(timeout=10) == b'F')
        text = s.lock('RELEASED', name, 'Carol', 'READ', start)
        ordered(text, 'WAITING file=fair.bin user=Bob', 'WAITING file=fair.bin user=Carol',
                'ACQUIRED file=fair.bin user=Bob', 'RELEASED file=fair.bin user=Bob', 'ACQUIRED file=fair.bin user=Carol')
        return '後到 Reader 無法插隊；Writer 先完成，再允許 Reader'
    case('S08 FIFO prevents writer starvation', '後到 Reader 不越過已排隊 Writer', fairness)

    def demo():
        data = bytes(range(256)) * (10 * 1024 * 1024 // 256)
        k.ok('create demo10.bin rw----')
        start = s.mark(); before = time.monotonic()
        k.upload('demo10.bin', data)
        duration = time.monotonic() - before
        check(k.download('demo10.bin') == data)
        text = s.lock('RELEASED', 'demo10.bin', 'Ken', 'READ', start)
        check('bytes=10485760/10485760' in text)
        return f'Demo 真實 10 MiB 上傳耗時 {duration:.3f}s；下載 bytes/SHA-256 一致；具有 chunk 進度及鎖事件'
    case('S09 Demo mode / 10 MiB', '4096-byte chunk、5ms 延遲、進度、完整傳輸', demo)
    def reset_during_send():
        name = 'reset.bin'; start = setup(name)
        reader, writer = s.peer('Alice'), s.peer('Bob')
        check(reader.cmd('read ' + name).startswith('DATA '))
        future = pool.submit(writer.cmd, f'write {name} o 1')
        s.lock('WAITING', name, 'Bob', 'WRITE', start)
        reader.s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
        reader.close()
        check(future.result(timeout=10) == 'READY')
        writer.s.sendall(b'RCOMMIT\n'); check(writer.line().startswith('OK'))
        check(k.download(name) == b'R')
        check(s.process.poll() is None)
        text = s.lock('RELEASED', name, 'Bob', 'WRITE', start)
        check('file=reset.bin user=Alice READ FAILED' in text)
    case('S11 TCP RST during active send', '傳輸中斷釋鎖；SIGPIPE 不終止 Server，後續 Writer 成功', reset_during_send)
    pool.shutdown(wait=True)


def audit_logs():
    """Replay all lock transitions independently of individual test expectations."""
    transitions = 0
    for path in [s.path for s in SERVERS]:
        active = {}
        for line in path.read_text().splitlines():
            m = re.search(r'^\[(\d+\.\d+)\] \[LOCK\] (ACQUIRED|RELEASED) file=(\S+) user=(\S+) mode=(READ|WRITE) ticket=\d+ readers=(\d+) writer=(\S+)$', line)
            if not m:
                continue
            stamp, event, name, user, mode, readers, writer = m.groups()
            float(stamp)  # timestamps are actual machine-generated wall-clock values
            state = active.setdefault(name, {'readers': 0, 'writer': 'none'})
            if event == 'ACQUIRED':
                if mode == 'WRITE':
                    check(state == {'readers': 0, 'writer': 'none'}, line)
                    state['writer'] = user
                else:
                    check(state['writer'] == 'none', line)
                    state['readers'] += 1
            elif mode == 'WRITE':
                check(state['writer'] == user, line); state['writer'] = 'none'
            else:
                check(state['readers'] > 0, line); state['readers'] -= 1
            check(state == {'readers': int(readers), 'writer': writer}, line)
            transitions += 1
        check(all(x == {'readers': 0, 'writer': 'none'} for x in active.values()), str(active))
    return f'重播 {transitions} 個 ACQUIRED/RELEASED 事件，readers/writer 狀態均一致且最終歸零'



def data_snapshot():
    result = {}
    for directory in ['server_files', 'client_files']:
        for path in sorted((ROOT / directory).rglob('*')):
            key = str(path.relative_to(ROOT))
            if path.is_symlink():
                result[key] = 'symlink:' + os.readlink(path)
            elif path.is_file():
                result[key] = hashlib.sha256(path.read_bytes()).hexdigest()
            elif path.is_dir():
                result[key] = 'directory'
    return result


def clean_build():
    compiler = subprocess.run(['cc', '--version'], capture_output=True, text=True, check=True)
    BUILD['compiler'] = compiler.stdout.splitlines()[0]
    BUILD['commands'] = []
    output = ''
    for command in [['make', 'clean'], ['make']]:
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=60)
        BUILD['commands'].append(dict(argv=command, returncode=result.returncode,
                                      stdout=result.stdout, stderr=result.stderr))
        output += '$ ' + ' '.join(command) + '\n' + result.stdout + result.stderr
        (ART / 'build.log').write_text(output)
        check(result.returncode == 0, output)
    check(not re.search(r'\b(?:warning|error):', output, re.IGNORECASE), output)
    return dict(actual=BUILD['compiler'] + '；make clean / make 均 exit=0，無 error/warning',
                build_log='tests/artifacts/build.log')


def write_reports():
    passed = sum(row[3] == 'PASS' for row in RESULTS)
    events = [e for s in SERVERS for e in parse_events(s)]
    combined = ''.join(f'# BEGIN server={s.label} port={s.port} source={s.path.relative_to(ROOT)}\n'
                       + s.text() + f'# END server={s.label}\n' for s in SERVERS)
    (ROOT / 'tests/server_test.log').write_text(combined)
    sources = list(ROOT.glob('*.c')) + list(ROOT.glob('*.h')) + [ROOT / 'Makefile', Path(__file__), ROOT / 'tests/acceptance_cases.py']
    document = dict(schema_version=1, generated_at=time.strftime('%Y-%m-%dT%H:%M:%S%z'),
                    platform=platform.platform(), build=BUILD,
                    summary=dict(passed=passed, failed=len(RESULTS) - passed, total=len(RESULTS)),
                    isolation='Server/Client cwd are tempfile.TemporaryDirectory; project data snapshots compared before/after',
                    servers=[dict(label=s.label, port=s.port, isolated_cwd=str(s.cwd), log=str(s.path.relative_to(ROOT))) for s in SERVERS],
                    source_sha256={str(p.relative_to(ROOT)): hashlib.sha256(p.read_bytes()).hexdigest() for p in sources},
                    results=RECORDS, synchronization_events=events,
                    timestamp_notes='timestamp_ns is Server CLOCK_REALTIME from actual logs; event log order plus active counters establish causality. RELEASED ticket=0 is a logger placeholder; pair release by server/file/user/mode.',
                    unverified=['Linux/GCC', 'physical cross-host network', '1 GiB boundary', '256-file capacity',
                                'power loss/crash recovery', 'all possible thread schedules', 'socket 30s transfer timeout expiry'])
    (ROOT / 'tests/test_results.json').write_text(json.dumps(document, ensure_ascii=False, indent=2) + '\n')
    lines = ['# Acceptance Testing — 實際驗收報告', '',
             '- 執行時間：' + document['generated_at'], '- 平台：' + document['platform'],
             '- 編譯器：' + BUILD.get('compiler', '未取得'),
             '- 執行方式：`make test`，會重新執行 `make clean` 與 `make`，再啟動真實 C Server / C Client / TCP 協定測試連線。',
             f'- **Passed / Total：{passed} / {len(RESULTS)}；FAIL：{len(RESULTS) - passed}**',
             '- B01 編譯結果與輸出、每個 case 的起迄時間、結構化證據及完整鎖事件都保存至 [test_results.json](tests/test_results.json)。', '',
             '| Test Case | Expected | Actual | PASS/FAIL |', '|---|---|---|---|']
    lines += ['| ' + ' | '.join(field.replace('\n', '<br>') for field in row) + ' |' for row in RESULTS]
    lines += ['', '## 五種至少 10 MB 同步驗收', '',
              '- L01–L05 每個初始檔與成功 Writer payload 均為 **10 MiB = 10,485,760 bytes**。L04 最後檔案為 20 MiB。',
              '- 這五項在 Normal Mode 執行，沒有 Server 人工延遲。Client 先讀／寫 64 KiB，再等待真實鎖事件才繼續傳輸；不是用 sleep 模擬互斥。',
              '- L01 在兩條連線都尚有未收完內容時檢查 readers=2，然後以兩個 threads 完成 10 MiB 接收與 SHA-256。',
              '- L02 等兩個 Readers 都釋放後才允許 Writer。L03/L04 驗證 Writer 完成與釋放先於等待者取得鎖。L05 在 A 未完成上傳時完成 B 的 10 MiB 下載。',
              '- 每項的 ordered_events 保留真實 timestamp_ns，並與原始日誌順序共同核對；不是僅以耗時推論。',
              '- L06/L07 驗證 10 MiB 傳輸僅完成 64 KiB 時斷線的鎖清理與原檔保護。L08 驗證等待 Reader 被撤銷權限，S07 涵蓋等待 Writer。', '',
              '## Capability 授權證據', '',
              '- A01–A12 對 Owner / Group / Others 分別測試 --、r-、-w、rw，合計 24 次真實 READ/WRITE 授權結果，並核對六人列表快照與 initial query 日誌。',
              '- A13 依序移除、新增 r-、更新 rw、更新 -w、撤銷、再新增；每次實際測試讀寫。Owner 無讀寫權限時仍可 changemode。',
              '- 原始碼核對：server.c 的 authorize 在初查與取得 file lock 後呼叫 capability_check；capability.c 的該函式查詢 users[u].entries。此結論同時依據程式路徑與上述實測，並非只憑原始碼判定通過。', '',
              '## 原始證據', '',
              '- [合併 Server log](tests/server_test.log)；各段保留原始時間戳記，標示 normal/demo/acceptance Server，跨 Server 不以合併檔順序比較時間。',
              '- [結構化結果與事件](tests/test_results.json)、[clean build log](tests/artifacts/build.log)、[C Client output](tests/artifacts/c_client.log)。',
              '- JSON 內每個 event 的 server/log_line 對應 [各 Server 原始紀錄](tests/artifacts/)。',
              '- S10 重播所有 Server ACQUIRED/RELEASED，逐步核對 readers/writer 互斥、計數與最終歸零。',
              '- I01 比對原有 server_files/client_files 目錄、檔案 SHA-256 與符號連結，確認測試沒有覆蓋使用者資料。', '',
              '## 失敗原因與修復內容', '']
    failures = [row for row in RESULTS if row[3] == 'FAIL']
    lines += (['- ' + row[0] + ': ' + row[2] for row in failures] if failures else ['- 本次完整執行無失敗項目。'])
    lines += ['- 驗收前發現的測試缺口：舊同步案例主要為 128 KiB，缺少指定 JSON／合併日誌，編譯描述為寫死字串；已新增 L01–L08、完整權限矩陣、真實編譯結果與結構化事件輸出。',
              '- 本次未修改 C 服務程式；測試工具及文件的修訂已經實際執行驗證。', '',
              '## 尚未驗證與已知限制', '',
              '- Linux/GCC、實體跨電腦網路、1 GiB 邊界、256 檔容量邊界、傳輸 timeout 實際到期尚未測試。',
              '- 本次測試不能證明所有可能 thread schedules；未進行長時間壓力測試、斷電測試或外部程序竄改檔案測試。',
              '- 系統只以 username 識別，無密碼/TLS；Capability/metadata 不跨重啟保存；無 fsync 崩潰復原、配額或連線限流。',
              '- RELEASED 事件的 ticket 欄固定為 0，因此釋放配對使用 server/file/user/mode 與事件順序，不將其誤認為真正 ticket。', '']
    (ROOT / 'TEST_REPORT.md').write_text('\n'.join(lines))
    print(f'\nPassed / Total Tests: {passed}/{len(RESULTS)}', flush=True)
    return 0 if passed == len(RESULTS) else 1


def main():
    before = data_snapshot()
    case('B01 clean build', 'make clean && make 成功，無編譯錯誤或警告', clean_build)
    if RESULTS[-1][3] == 'FAIL':
        return write_reports()
    try:
        normal = Server()
        protection(normal)
        idle = normal.peer('David'); idle_started = time.monotonic()
        demo = Server(True)
        synchronization(demo)
        def idle_cli():
            remaining = 31 - (time.monotonic() - idle_started)
            if remaining > 0:
                time.sleep(remaining)
            idle.ok('whoami')
            return f'登入後閒置 {time.monotonic() - idle_started:.3f}s，仍可執行 whoami'
        case('P27 Interactive CLI idle connection', 'CLI 閒置超過 30 秒仍保持連線，傳輸 timeout 不影響提示列', idle_cli)
        import acceptance_cases
        acceptance = Server(label='acceptance')
        acceptance_cases.run(sys.modules[__name__], acceptance)
    except Exception as exc:
        def infrastructure_failure():
            raise RuntimeError(str(exc))
        case('INFRA test execution', 'Server 與測試基礎設施正常', infrastructure_failure)
    finally:
        for server in reversed(SERVERS):
            server.close()
    case('S10 全事件鎖狀態 invariant audit', '無 Reader/Writer 或 Writer/Writer 重疊，最終無殘留鎖', audit_logs)
    def isolation():
        after = data_snapshot()
        check(before == after, 'project data snapshot changed')
        return dict(actual=f'原有 {len(before)} 個目錄／檔案／連結項目完全相同；檔案 SHA-256 未改變',
                    before=before, after=after)
    case('I01 project data isolation', '原有 server_files/client_files 完全不變', isolation)
    return write_reports()


if __name__ == '__main__':
    raise SystemExit(main())
