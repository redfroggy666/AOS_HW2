"""Large-file acceptance scenarios using the existing real-TCP test helpers.
Normal mode has no artificial delay. Partial payload/ACK barriers keep a lock
held until a logged event establishes the relevant concurrent operation.
"""
import concurrent.futures
import hashlib
import re
import socket
import struct

SIZE = 10 * 1024 * 1024
PREFIX = 64 * 1024


def run(t, s):
    k = s.peer('Ken')
    data = bytes(range(256)) * (SIZE // 256)
    replacement = bytes(reversed(range(256))) * (SIZE // 256)
    initial_hash = hashlib.sha256(data).hexdigest()
    new_hash = hashlib.sha256(replacement).hexdigest()

    def digest(blob, expected):
        actual = hashlib.sha256(blob).hexdigest()
        t.check(actual == expected, f'SHA-256 mismatch: {actual} != {expected}')
        return actual

    # All 4 read/write combinations for each of Owner, Group and Others.
    k.ok('create matrix.bin rw----')
    k.upload('matrix.bin', b'matrix')
    matrix_peers = [k, s.peer('Barbie'), s.peer('Bob')]
    number = 0
    for category, offset, peer in zip(['Owner', 'Group', 'Others'], [0, 2, 4], matrix_peers):
        for rights in ['--', 'r-', '-w', 'rw']:
            number += 1

            def matrix(category=category, offset=offset, peer=peer, rights=rights):
                mode = list('------'); mode[offset:offset + 2] = rights
                mode = ''.join(mode)
                start = s.mark()
                k.ok('changemode matrix.bin ' + mode)
                text = s.wait('[CAPABILITY][AFTER] Carol:', start)
                t.check('[CAPABILITY][BEFORE]' in text)
                user = ['Ken', 'Barbie', 'Bob'][offset // 2]
                snapshot = next(line for line in text.splitlines() if f'[AFTER] {user}:' in line)
                if rights == '--':
                    t.check(' matrix.bin:' not in snapshot, snapshot)
                else:
                    t.check(f' matrix.bin:{rights}' in snapshot, snapshot)
                if rights[0] == 'r':
                    t.check(peer.download('matrix.bin') == b'matrix')
                else:
                    peer.error('read matrix.bin', 'No READ')
                if rights[1] == 'w':
                    peer.upload('matrix.bin', b'matrix')
                else:
                    peer.error('write matrix.bin o 6', 'No WRITE')
                text = s.text()[start:]
                for query, permitted in [('READ', rights[0] == 'r'), ('WRITE', rights[1] == 'w')]:
                    outcome = 'granted' if permitted else 'denied'
                    t.check(f'user={user} file=matrix.bin query={query} result={outcome} stage=initial' in text)
                return dict(actual=f'{category} {rights}: READ/WRITE 回應、Capability snapshot 與查詢日誌一致',
                            username=user, mode=mode, rights=rights, snapshot=snapshot)
            t.case(f'A{number:02d} {category} permissions {rights}',
                   '依 -- / r- / -w / rw 分別拒絕或允許 READ/WRITE，並核對實際 capability', matrix)

    def dynamic():
        p = matrix_peers[1]
        snapshots = []
        for mode, expected in [('rw----', None), ('rwr---', 'r-'), ('rwrw--', 'rw'),
                               ('rw-w--', '-w'), ('rw----', None), ('rwr---', 'r-')]:
            start = s.mark(); k.ok('changemode matrix.bin ' + mode)
            text = s.wait('[CAPABILITY][AFTER] Carol:', start)
            line = next(line for line in text.splitlines() if '[AFTER] Barbie:' in line)
            entries = re.findall(r' matrix.bin:([r-][w-])', line)
            t.check(entries == ([] if expected is None else [expected]), line)
            if expected and expected[0] == 'r':
                t.check(p.download('matrix.bin') == b'matrix')
            else:
                p.error('read matrix.bin', 'No READ')
            if expected and expected[1] == 'w':
                p.upload('matrix.bin', b'matrix')
            else:
                p.error('write matrix.bin o 6', 'No WRITE')
            snapshots.append(dict(mode=mode, expected_entry=expected, log=line))
        return dict(actual='entries 依序：移除 → 新增 r- → 更新 rw → 更新 -w → 移除 → 再新增 r-；每步讀寫結果正確',
                    capability_transitions=snapshots,
                    implementation='server authorize initial/recheck -> capability_check -> per-user entries; combined source inspection and TCP evidence')
    t.case('A13 Capability entries lifecycle', '新增、更新、撤銷、再次新增且讀寫授權立即改變', dynamic)

    def setup(name):
        k.ok(f'create {name} rwrwrw')
        k.upload(name, data)
        digest((s.cwd / 'server_files' / name).read_bytes(), initial_hash)
        return s.mark()

    def begin_read(p, name):
        t.check(p.cmd('read ' + name) == f'DATA {SIZE}')
        return p.exact(PREFIX)

    def end_read(p, prefix, expected=initial_hash):
        blob = prefix + p.exact(SIZE - len(prefix))
        result = digest(blob, expected)
        p.finish_read()
        return result

    def begin_write(p, name, mode='o'):
        t.check(p.cmd(f'write {name} {mode} {SIZE}') == 'READY')
        p.s.sendall(replacement[:PREFIX])

    def end_write(p):
        p.s.sendall(replacement[PREFIX:])
        p.line_send('COMMIT')
        t.check(p.line() == 'OK Write complete')

    def event_order(start, *needles):
        text = s.text()[start:]
        positions = [text.index(needle) for needle in needles]
        t.check(positions == sorted(set(positions)), str(positions))
        stamps = []
        for needle in needles:
            line = next(line for line in text.splitlines() if needle in line)
            sec, ns = line.split(']', 1)[0][1:].split('.')
            stamps.append(int(sec) * 1000000000 + int(ns))
        t.check(stamps == sorted(stamps), str(stamps))
        return [dict(event=needle, timestamp_ns=stamp) for needle, stamp in zip(needles, stamps)]

    def evidence(actual, order, **extra):
        return dict(actual=actual, file_bytes=SIZE, initial_sha256=initial_hash,
                    replacement_sha256=new_hash, ordered_events=order, **extra)

    def rr():
        name = 'large_rr.bin'; start = setup(name)
        a, b = s.peer('Barbie'), s.peer('Alice')
        try:
            pa = begin_read(a, name); pb = begin_read(b, name)
            text = s.lock('ACQUIRED', name, 'Alice', 'READ', start)
            t.check(re.search(r'ACQUIRED file=large_rr.bin user=Alice .*readers=2 writer=none', text))
            t.check('RELEASED file=large_rr.bin' not in text)
            # Both sockets have incomplete 10 MiB payloads at this barrier.
            with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                fa = pool.submit(end_read, a, pa); fb = pool.submit(end_read, b, pb)
                t.check(fa.result(timeout=20) == initial_hash)
                t.check(fb.result(timeout=20) == initial_hash)
            s.lock('RELEASED', name, 'Alice', 'READ', start)
            s.lock('RELEASED', name, 'Barbie', 'READ', start)
            order = event_order(start, 'ACQUIRED file=large_rr.bin user=Barbie', 'ACQUIRED file=large_rr.bin user=Alice')
            return evidence('兩條尚未收完的 10 MiB READ 同時持鎖，readers=2；並行接收後兩份 SHA-256 一致', order,
                            download_sha256=[initial_hash, initial_hash])
        finally:
            a.close(); b.close()
    t.case('L01 10 MiB Read + Read', '兩個完整 10 MiB 讀取重疊，Active Readers=2，SHA-256 一致', rr)

    def rw():
        name = 'large_rw.bin'; start = setup(name)
        a, b, w = s.peer('Barbie'), s.peer('Alice'), s.peer('Bob')
        try:
            pa = begin_read(a, name); pb = begin_read(b, name)
            w.line_send(f'write {name} o {SIZE}')
            s.lock('WAITING', name, 'Bob', 'WRITE', start)
            end_read(a, pa); s.lock('RELEASED', name, 'Barbie', 'READ', start)
            t.check('ACQUIRED file=large_rw.bin user=Bob' not in s.text()[start:])
            end_read(b, pb)
            t.check(w.line() == 'READY')
            w.s.sendall(replacement); w.line_send('COMMIT'); t.check(w.line() == 'OK Write complete')
            s.lock('RELEASED', name, 'Bob', 'WRITE', start)
            digest(k.download(name), new_hash)
            order = event_order(start, 'WAITING file=large_rw.bin user=Bob',
                                'RELEASED file=large_rw.bin user=Barbie', 'RELEASED file=large_rw.bin user=Alice',
                                'ACQUIRED file=large_rw.bin user=Bob', 'RELEASED file=large_rw.bin user=Bob')
            return evidence('Writer 等兩個 10 MiB Readers 釋放後才收到 READY；10 MiB 覆寫與下載 SHA-256 正確', order)
        finally:
            a.close(); b.close(); w.close()
    t.case('L02 10 MiB Read + Write', '兩 Reader 完整傳輸／ACK 後才允許 10 MiB Writer', rw)

    def wr():
        name = 'large_wr.bin'; start = setup(name)
        w, r = s.peer('Alice'), s.peer('Bob')
        try:
            begin_write(w, name)
            r.line_send('read ' + name)
            s.lock('WAITING', name, 'Bob', 'READ', start)
            end_write(w)
            t.check(r.line() == f'DATA {SIZE}')
            digest(r.exact(SIZE), new_hash); r.finish_read()
            s.lock('RELEASED', name, 'Bob', 'READ', start)
            order = event_order(start, 'ACQUIRED file=large_wr.bin user=Alice', 'WAITING file=large_wr.bin user=Bob',
                                'RELEASED file=large_wr.bin user=Alice', 'ACQUIRED file=large_wr.bin user=Bob')
            return evidence('Reader 等 10 MiB Writer commit/釋鎖後，才取得完整新版 10 MiB 資料，SHA-256 正確', order)
        finally:
            w.close(); r.close()
    t.case('L03 10 MiB Write + Read', 'Reader 不能觀察未完成上傳，完整內容雜湊正確', wr)

    def ww():
        name = 'large_ww.bin'; start = setup(name)
        a, b = s.peer('Alice'), s.peer('Bob')
        try:
            begin_write(a, name)
            b.line_send(f'write {name} a {SIZE}')
            s.lock('WAITING', name, 'Bob', 'WRITE', start)
            end_write(a)
            t.check(b.line() == 'READY')
            b.s.sendall(data); b.line_send('COMMIT'); t.check(b.line() == 'OK Write complete')
            s.lock('RELEASED', name, 'Bob', 'WRITE', start)
            combined = hashlib.sha256(replacement + data).hexdigest()
            digest(k.download(name), combined)
            digest((s.cwd / 'server_files' / name).read_bytes(), combined)
            order = event_order(start, 'ACQUIRED file=large_ww.bin user=Alice', 'WAITING file=large_ww.bin user=Bob',
                                'RELEASED file=large_ww.bin user=Alice', 'ACQUIRED file=large_ww.bin user=Bob',
                                'RELEASED file=large_ww.bin user=Bob')
            return evidence('兩個 10 MiB Writer 無重疊，Overwrite 後 Append 得到精確 20 MiB；Server/下載雜湊一致', order,
                            final_bytes=2 * SIZE, final_sha256=combined)
        finally:
            a.close(); b.close()
    t.case('L04 10 MiB Write + Write', '兩個 Writer 不重疊，附加後 20 MiB SHA-256 正確', ww)

    def different():
        setup('large_diff_a.bin'); start = setup('large_diff_b.bin')
        a, b = s.peer('Alice'), s.peer('Bob')
        try:
            begin_write(a, 'large_diff_a.bin')
            digest(b.download('large_diff_b.bin'), initial_hash)
            s.lock('RELEASED', 'large_diff_b.bin', 'Bob', 'READ', start)
            t.check('RELEASED file=large_diff_a.bin user=Alice' not in s.text()[start:])
            end_write(a)
            s.lock('RELEASED', 'large_diff_a.bin', 'Alice', 'WRITE', start)
            digest(k.download('large_diff_a.bin'), new_hash)
            order = event_order(start, 'ACQUIRED file=large_diff_a.bin user=Alice',
                                'ACQUIRED file=large_diff_b.bin user=Bob', 'RELEASED file=large_diff_b.bin user=Bob',
                                'RELEASED file=large_diff_a.bin user=Alice')
            return evidence('A 的 10 MiB 上傳尚未完成時，B 的完整 10 MiB READ 已完成；兩檔 SHA-256 正確', order)
        finally:
            a.close(); b.close()
    t.case('L05 10 MiB Different files', '不同檔案的讀寫同時持鎖，B 完成不需等待 A', different)

    def disconnect_read():
        name = 'large_rst.bin'; start = setup(name)
        a, w = s.peer('Alice'), s.peer('Bob')
        try:
            begin_read(a, name)
            w.line_send(f'write {name} o {SIZE}')
            s.lock('WAITING', name, 'Bob', 'WRITE', start)
            a.s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0)); a.close()
            t.check(w.line() == 'READY')
            w.s.sendall(replacement); w.line_send('COMMIT'); t.check(w.line() == 'OK Write complete')
            s.lock('RELEASED', name, 'Bob', 'WRITE', start)
            digest(k.download(name), new_hash)
            t.check(s.process.poll() is None)
            t.check('file=large_rst.bin user=Alice READ FAILED' in s.text()[start:])
            order = event_order(start, 'WAITING file=large_rst.bin user=Bob',
                                'RELEASED file=large_rst.bin user=Alice', 'ACQUIRED file=large_rst.bin user=Bob')
            return evidence('10 MiB READ 僅收 64 KiB 即 TCP RST；後續 10 MiB Writer 成功、Server 存活、鎖釋放', order,
                            received_before_disconnect=PREFIX)
        finally:
            a.close(); w.close()
    t.case('L06 10 MiB mid-read disconnect', '傳輸中斷不崩潰，不留下永久 READ lock', disconnect_read)

    def disconnect_write():
        name = 'large_partial.bin'; setup(name)
        orders = []
        for mode in ['o', 'a']:
            start = s.mark(); w, r = s.peer('Alice'), s.peer('Bob')
            try:
                begin_write(w, name, mode)
                r.line_send('read ' + name)
                s.lock('WAITING', name, 'Bob', 'READ', start)
                w.close()
                t.check(r.line() == f'DATA {SIZE}')
                digest(r.exact(SIZE), initial_hash); r.finish_read()
                s.lock('RELEASED', name, 'Bob', 'READ', start)
                digest((s.cwd / 'server_files' / name).read_bytes(), initial_hash)
                orders.extend(event_order(start, 'WAITING file=large_partial.bin user=Bob',
                                          'RELEASED file=large_partial.bin user=Alice', 'ACQUIRED file=large_partial.bin user=Bob'))
                t.check(not list((s.cwd / 'server_files').glob('.upload-*')))
                t.check(s.process.poll() is None)
            finally:
                w.close(); r.close()
        return evidence('Overwrite/Append 各宣告 10 MiB，只送 64 KiB 後斷線；Reader 都恢復、原檔 SHA-256 不變、無暫存殘留', orders,
                        sent_before_disconnect=PREFIX, modes=['o', 'a'])
    t.case('L07 10 MiB mid-write disconnect', 'Overwrite 與 Append 中斷皆保留原始 10 MiB，並釋鎖', disconnect_write)

    def revoke_reader():
        name = 'large_revoke.bin'; start = setup(name)
        w, r = s.peer('Alice'), s.peer('Barbie')
        try:
            begin_write(w, name)
            r.line_send('read ' + name)
            s.lock('WAITING', name, 'Barbie', 'READ', start)
            k.ok(f'changemode {name} rw----')
            end_write(w)
            t.check(r.line() == 'ERR Capability revoked while waiting')
            s.lock('RELEASED', name, 'Barbie', 'READ', start)
            digest(k.download(name), new_hash)
            t.check(f'user=Barbie file={name} query=READ result=denied stage=recheck' in s.text()[start:])
            order = event_order(start, 'WAITING file=large_revoke.bin user=Barbie',
                                'RELEASED file=large_revoke.bin user=Alice', 'ACQUIRED file=large_revoke.bin user=Barbie',
                                'RELEASED file=large_revoke.bin user=Barbie')
            return evidence('進行中的 10 MiB Writer 可完成；等待 Reader recheck 後被拒絕，不開始內容傳輸', order)
        finally:
            w.close(); r.close()
    t.case('L08 10 MiB concurrent changemode', '等待 Reader 重新查 Capability；已開始 Writer 保持一致', revoke_reader)
