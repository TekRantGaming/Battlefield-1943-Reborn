"""Our copy of the original Battlefield 1943 records (battlefield.rip's archive), made from its database dump.

The dump (bf1943-stats-archive.sql.gz) is somebody else's file, so it is only ever read as text here: nothing in it is run
as SQL. Out comes one SQLite file the backend opens read only (server/careers.py, Archive): for each player their
platform, name, place by score, and the career values the game knows, packed. Neither file goes into git or a package.
    python -I tools/stats_archive_import.py make <dump.sql.gz> <archive.db> [--jobs 6]
    python -I tools/stats_archive_import.py remove <archive.db> ps3|xbox <name>     (a player who wants theirs gone)
A removed record is listed in <archive.db>.removed (platform and number only), and the next "make" leaves it out too.
"""
import argparse
import datetime
import gzip
import hashlib
import multiprocessing
import os
import re
import shutil
import sqlite3
import sys
import tempfile
import time
import zlib

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'server'))
import careers as C

TABLES = ('stats_awards', 'stats_general', 'stats_vehicles', 'stats_weapons')
KEPT = {'rank', 'score'}  # of the values the game only sets: what a player is shown before they claim
PLAYER = re.compile(rb"\((\d+),(-?\d+),'((?:[^'\\]|\\.)*)',(-?\d+),(NULL|-?\d+),(\d+),")
LIMIT = 2 ** 31 - 1


def rows_of(job):
    """One INSERT line of a stats table: the players in it and their values that are not 0 (worker)."""
    table, columns, line = job
    text = line[line.index(b'('):].rstrip().rstrip(b';,')
    if not re.fullmatch(rb'[-+0-9.eE,()]*', text):
        raise ValueError('%s: something else than numbers' % table)
    a = np.fromstring(text[1:-1].replace(b'),(', b',').decode(), dtype=np.float64, sep=',')
    if a.size % (len(columns) + 1):
        raise ValueError('%s: a row with another number of columns' % table)
    a = a.reshape(-1, len(columns) + 1)
    want = np.array([i for i, c in enumerate(columns) if c >= 0])
    v = np.rint(np.nan_to_num(a[:, 1 + want]))
    big = int((np.abs(v) > LIMIT).sum())
    v = np.clip(v, -LIMIT, LIMIT).astype(np.int32)
    r, c = np.nonzero(v)
    return table, a[:, 0].astype(np.int64), np.bincount(r, minlength=len(a)).astype(np.int32), \
        np.array(columns)[want][c].astype(np.uint16), v[r, c], big


def pack_rows(job):
    """Players from..to: their values out of all four tables, packed (worker)."""
    folder, start, end = job
    player, index, value = [], [], []
    for t in TABLES:
        offset, idx, val = (np.load('%s/%s.%s.npy' % (folder, t, n), mmap_mode='r') for n in ('offset', 'idx', 'val'))
        o = np.array(offset[start:end + 1])
        player.append(np.repeat(np.arange(end - start), np.diff(o)))
        index.append(np.array(idx[o[0]:o[-1]]))
        value.append(np.array(val[o[0]:o[-1]]))
    player, index, value = (np.concatenate(x) for x in (player, index, value))
    order = np.lexsort((index, player))
    player, index, value = player[order], index[order], value[order]
    cut = np.searchsorted(player, np.arange(end - start + 1))
    out = []
    for i in range(end - start):
        a, b = cut[i], cut[i + 1]
        raw = index[a:b].astype('<u2').view(np.uint8).reshape(-1, 2).T.tobytes() + \
            value[a:b].astype('<i4').view(np.uint8).reshape(-1, 4).T.tobytes()
        out.append(zlib.compress(raw, 6))
    return start, out


def make(dump, out, jobs):
    t = time.time()
    where = {k: i for i, k in enumerate(C.ORDER)}
    columns, seen, players, unknown, big = {}, {k: [] for k in TABLES}, {}, set(), 0
    folder = tempfile.mkdtemp(prefix='archive_import_', dir=os.path.dirname(os.path.abspath(out)))
    parts = {k: (open('%s/%s.idx' % (folder, k), 'wb'), open('%s/%s.val' % (folder, k), 'wb')) for k in TABLES}
    removed = removed_ones(out)

    def lines():
        table = making = None
        with gzip.open(dump, 'rb') as f:
            for line in f:
                if line.startswith(b'CREATE TABLE `'):
                    making = line[14:line.index(b'`', 14)].decode()
                    columns[making] = []
                elif making:
                    if line.startswith(b')'):
                        making = None
                    elif line.strip().startswith(b'`'):
                        columns[making].append(line.strip()[1:].split(b'`')[0].decode())
                elif line.startswith(b'INSERT INTO `'):
                    table = line[13:line.index(b'`', 13)].decode()
                if making or not table or b'(' not in line or not line.startswith((b'INSERT', b'(')):
                    continue
                if table == 'players':
                    for m in PLAYER.finditer(line):
                        name = re.sub(rb'\\(.)', rb'\1', m[3]).decode('utf-8', 'replace')
                        players[int(m[1])] = (int(m[6]), name)
                elif table in TABLES:
                    names = columns[table][1:]
                    assert columns[table][0] == 'player_id'
                    unknown.update(n for n in names if n not in where)
                    yield table, [where[n] if n in where and (n not in C.K.SET or n in KEPT) else -1 for n in names], line
    try:
        with multiprocessing.Pool(jobs) as pool:
            for table, ids, counts, idx, val, b in pool.imap(rows_of, lines(), 1):
                seen[table].append((ids, counts))
                parts[table][0].write(idx.tobytes())
                parts[table][1].write(val.tobytes())
                big += b
            print('read: %d players, %.0f s' % (len(players), time.time() - t), flush=True)
            for a, b in parts.values():
                a.close(), b.close()
            first = None
            score = None
            for k in TABLES:
                ids = np.concatenate([x[0] for x in seen[k]])
                counts = np.concatenate([x[1] for x in seen[k]]).astype(np.int64)
                if first is None:
                    first = ids
                if not np.array_equal(ids, first):
                    raise ValueError('the tables hold other players, or in another order')
                offset = np.concatenate(([0], np.cumsum(counts)))
                idx = np.fromfile('%s/%s.idx' % (folder, k), np.uint16)
                val = np.fromfile('%s/%s.val' % (folder, k), np.int32)
                hit = np.flatnonzero(idx == where['score'])
                if len(hit):
                    score = np.zeros(len(ids), np.int64)
                    score[np.searchsorted(offset, hit, 'right') - 1] = val[hit]
                for n, x in (('offset', offset), ('idx', idx), ('val', val)):
                    np.save('%s/%s.%s.npy' % (folder, k, n), x)
                del idx, val
            tmp = out + '.tmp'
            if os.path.exists(tmp):
                os.remove(tmp)
            db = sqlite3.connect(tmp)
            db.executescript('pragma journal_mode=off; pragma synchronous=off; create table info(name text primary key, value text);'
                             'create table record(id integer primary key, platform int not null, name text not null, '
                             'name_key text not null, place int not null, data blob not null);')
            platform = np.array([players.get(int(i), (0, ''))[0] for i in first])
            place = np.zeros(len(first), np.int64)
            for p in C.PLATFORMS.values():
                who = np.flatnonzero(platform == p)
                place[who[np.argsort(-score[who], kind='stable')]] = np.arange(1, len(who) + 1)
            step, kept = 20000, {p: 0 for p in C.PLATFORMS.values()}
            work = [(folder, a, min(a + step, len(first))) for a in range(0, len(first), step)]
            for start, blobs in pool.imap(pack_rows, work, 1):
                rows = []
                for n, blob in enumerate(blobs, start):
                    p, i = int(platform[n]), int(first[n])
                    if p in kept and score[n] > 0 and (p, i) not in removed:   # nothing played: nothing to claim
                        name = players[i][1]
                        rows.append((i, p, name, C.name_key(name), int(place[n]), blob))
                        kept[p] += 1
                db.executemany('insert into record values(?,?,?,?,?,?)', rows)
        db.execute('create index record_name on record(platform, name_key, place)')
        digest = hashlib.sha256()
        with open(dump, 'rb') as f:
            for block in iter(lambda: f.read(1 << 24), b''):
                digest.update(block)
        info = {'order': C.order_id(), 'made': datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds'),
                'dump_sha256': digest.hexdigest(), 'ps3': kept[2], 'xbox': kept[3]}
        db.executemany('insert into info values(?,?)', [(k, str(v)) for k, v in info.items()])
        db.commit()
        same = db.execute('select count(*) from (select 1 from record group by platform, name_key having count(*)>1)').fetchone()[0]
        db.close()
        os.replace(tmp, out)
    finally:
        for a, b in parts.values():
            a.close(), b.close()
        shutil.rmtree(folder, ignore_errors=True)
    print('kept: %d on PlayStation 3, %d on Xbox 360 (of %d); names held twice: %d; values cut to the limit: %d; unknown columns: %s' % (
        kept[2], kept[3], len(first), same, big, sorted(unknown) or 'none'))
    print('%s: %d MB, %.0f s' % (os.path.basename(out), os.path.getsize(out) >> 20, time.time() - t))


def removed_ones(out):
    try:
        with open(out + '.removed', encoding='utf-8') as f:
            return {tuple(int(x) for x in line.split()) for line in f if line.strip()}
    except OSError:
        return set()


def remove(path, platform, name):
    p = C.PLATFORMS[platform]
    db = sqlite3.connect(path)
    ids = [r[0] for r in db.execute('select id from record where platform=? and name_key=?', (p, C.name_key(name)))]
    with open(path + '.removed', 'a', encoding='utf-8') as f:
        f.writelines('%d %d\n' % (p, i) for i in ids)
    db.execute('pragma secure_delete=on')
    db.executemany('delete from record where id=?', [(i,) for i in ids])
    db.commit()
    db.close()
    return ids


if __name__ == '__main__':
    a = argparse.ArgumentParser()
    s = a.add_subparsers(dest='what', required=True)
    m = s.add_parser('make')
    m.add_argument('dump'), m.add_argument('out'), m.add_argument('--jobs', type=int, default=6)
    r = s.add_parser('remove')
    r.add_argument('archive'), r.add_argument('platform', choices=sorted(C.PLATFORMS)), r.add_argument('name')
    a = a.parse_args()
    if a.what == 'make':
        make(a.dump, a.out, a.jobs)
    else:
        print('%d removed' % len(remove(a.archive, a.platform, a.name)))
