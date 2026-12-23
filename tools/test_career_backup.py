"""The backups of the players' stats and the way back (server/career_backup.py), on made up players.
    python -I tools/test_career_backup.py
The first part works on files alone, the second with a real backend (server/plasma.py) on loopback addresses of its own."""
import json
import os
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
import unittest
import zipfile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
sys.path.insert(0, os.path.join(ROOT, 'server'))
import career_backup as B  # noqa: E402
import careers as C  # noqa: E402

HOST, REG, FESL, THEATER = '127.0.0.176', 18297, 18298, 18299
START = 1766400000


def text(path):
    with open(path) as f:
        return f.read()


def spoil(path, whole=False):
    """A damaged database: rubbish over its pages, or no database at all."""
    size = os.path.getsize(path)
    with open(path, 'r+b') as f:
        if whole:
            f.write(b'\0' * size)
        else:
            f.seek(4096)
            f.write(os.urandom(max(4096, size - 4096)))


class Files(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix='bfbackup_')
        self.now = START
        self.db, self.acc, self.second = (os.path.join(self.dir, n) for n in ('careers.db', 'accounts.json', 'second'))
        self.said = []
        self.v = B.Vault(self.db, self.acc, self.second, self.said.append, lambda: self.now)
        self.count(3)
        self.accounts('one')

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def accounts(self, name):
        with open(self.acc, 'w') as f:
            json.dump({'version': 1, 'accounts': [{'key': 'a' * 64, 'name': name}]}, f)

    def count(self, kills, key='a', n=None):
        c = C.Careers(self.db, clock=lambda: self.now)
        c.account(key, key, True)
        n = n or (c.db.execute('select max(n) from stream').fetchone()[0] or 0) + 1
        self.assertEqual(c.put('s', n, 'server', [{'key': key, 'kind': 'classic', 'add': {'kills': kills}}]), 'ok')
        c.close()

    def kills(self, key='a'):
        c = C.Careers(self.db, clock=lambda: self.now)
        try:
            return c.values(key, 'classic').get('kills', 0)
        finally:
            c.close()

    def test_make_and_restore(self):
        name = self.v.make()
        self.assertTrue(os.path.exists(os.path.join(self.second, name)))
        self.now += 60
        self.count(5)
        self.assertEqual(self.kills(), 8)
        self.now += 60
        said = self.v.restore()
        self.assertEqual(self.kills(), 3)
        self.assertIn('kept as stats-', said)
        before = [b for b in self.v.list() if b['why'] == 'before']   # and forward again
        self.now += 60
        self.v.restore()                                             # "the newest" is what was restored, not what it put away
        self.assertEqual(self.kills(), 3)
        self.now += 60
        self.v.restore(before[0]['name'])
        self.assertEqual(self.kills(), 8)
        self.assertEqual([f for f in os.listdir(self.dir) if f.startswith('careers.db') and f != 'careers.db'], [])

    def test_while_open(self):
        """A copy taken while the backend counts is one moment of it."""
        c = C.Careers(self.db, clock=lambda: self.now)
        c.put('s', 2, 'server', [{'key': 'a', 'kind': 'classic', 'add': {'kills': 4}}])   # still in the side file
        self.v.make()
        self.assertTrue(B.in_use(self.db))
        with self.assertRaises(B.Bad):   # open, and nobody closes it: nothing changes (Windows), or it is refused by ask()
            if os.name != 'nt':
                raise B.Bad()
            self.v.restore()
        self.assertEqual(c.values('a', 'classic')['kills'], 7)
        c.close()
        self.assertFalse(B.in_use(self.db))
        self.assertEqual(self.kills(), 7)

    def test_heal_damaged(self):
        for whole in (False, True):
            with self.subTest(whole=whole):
                self.now += 3600
                want = self.kills()
                self.v.make()
                self.count(5)
                spoil(self.db, whole)
                self.now += 60
                with self.assertRaises(B.Bad):
                    self.v.make()          # no backup of a damaged one, and the good ones stay
                self.v.heal()
                self.assertEqual(self.kills(), want)
                self.assertTrue(any('RESTORED' in s for s in self.said), self.said)
        self.assertEqual(sum('.damaged-' in f and not f.endswith(('-wal', '-shm')) for f in os.listdir(self.dir)), 2)

    def test_heal_missing(self):
        self.v.make()
        os.remove(self.db)
        self.v.heal()
        self.assertEqual(self.kills(), 3)

    def test_heal_from_second(self):
        """The whole folder lost: the second place has everything."""
        self.v.make()
        os.remove(self.db)
        os.remove(self.acc)
        shutil.rmtree(self.v.folder)
        self.v.heal()
        self.assertEqual(self.kills(), 3)
        self.assertTrue(B.accounts_good(self.acc))

    def test_first_start_and_nothing_to_restore(self):
        os.remove(self.db)
        os.remove(self.acc)
        self.v.heal()
        self.assertFalse(os.path.exists(self.db) or self.said)
        self.count(1)
        spoil(self.db)
        self.v.heal()                       # no backup at all: a new one, and the damaged one is kept
        self.assertFalse(os.path.exists(self.db))
        self.assertTrue(any('.damaged-' in f for f in os.listdir(self.dir)))

    def test_whole_is_left_alone(self):
        self.v.make()
        self.count(5)
        self.v.heal()
        self.assertEqual((self.kills(), self.said), (8, []))

    def test_broken_backups(self):
        self.v.make()
        self.now += 3600
        self.count(5)
        name = self.v.make()
        for folder in (self.v.folder, self.second):
            with open(os.path.join(folder, name), 'r+b') as f:
                f.seek(200)
                f.write(os.urandom(300))
        with self.assertRaises(B.Bad):
            self.v.restore(name)
        self.assertEqual(self.kills(), 8)
        self.now += 60
        self.v.restore()                    # the newest good one is the one before
        self.assertEqual(self.kills(), 3)
        self.assertTrue(any('passed over' in s for s in self.said))

    def test_accounts(self):
        self.v.make()
        self.accounts('two')
        self.now += 60
        self.v.restore()
        self.assertIn('two', text(self.acc))    # left alone
        self.v.restore(self.v.list()[-1]['name'], accounts_too=True)
        self.assertIn('one', text(self.acc))
        with open(self.acc, 'w') as f:
            f.write('{"version": 1, "acc')
        self.v.heal()
        self.assertTrue(B.accounts_good(self.acc))
        self.assertTrue(any('.damaged-' in f for f in os.listdir(self.dir)))

    def test_second_fails(self):
        with open(self.second, 'w') as f:
            f.write('a file where the folder should be')
        self.v.make()
        self.assertEqual(len(self.v.list()), 1)
        self.assertTrue(any('SECOND COPY' in s for s in self.said))

    def test_kept(self):
        """What is there after 200 days of one an hour."""
        os.makedirs(self.v.folder)
        def fake(at, careers=10, why='auto'):
            name = 'stats-%s-%s.zip' % (time.strftime('%Y%m%d-%H%M%S', time.gmtime(at)), why)
            with zipfile.ZipFile(os.path.join(self.v.folder, name), 'w') as z:
                z.writestr('note.json', json.dumps({'players': 1, 'careers': careers, 'score': 1}))
            return name
        big = fake(START - 20 * 86400 - 7 * 3600 - 1800, 100)       # then most of it was lost: that one is kept
        for h in range(200 * 24):
            fake(START - h * 3600)
            if h % 240 == 0:
                self.v.prune(self.v.folder)
        self.v.prune(self.v.folder)
        ages = [(START - b['at']) / 86400 for b in self.v.list()]
        self.assertIn(big, [b['name'] for b in self.v.list()])
        self.assertEqual(sum(a < 2 for a in ages), 48)
        self.assertTrue(28 <= sum(2 <= a < 30 for a in ages) <= 31, ages)
        self.assertTrue(7 <= sum(a >= 30 for a in ages) <= 10, ages)
        self.assertLess(max(ages), 84)
        self.now += 400 * 86400
        self.v.prune(self.v.folder)
        self.assertEqual(len(self.v.list()), B.ALWAYS)

    def test_after_a_reset(self):
        """tools/stats_reset.py: what was before is not put back by itself, and "back" allows it again."""
        self.now = time.time()
        self.v.make()
        tool = [sys.executable, '-I', os.path.join(ROOT, 'tools', 'stats_reset.py')]
        kept = os.path.join(self.dir, 'kept')
        subprocess.run(tool + ['reset', '--accounts', self.acc, '--careers', self.db, '--kept', kept], check=True, capture_output=True)
        self.v.heal()
        self.assertFalse(os.path.exists(self.db))
        subprocess.run(tool + ['back', '--kept', kept], check=True, capture_output=True)
        self.assertEqual(self.kills(), 3)
        os.remove(self.db)
        self.v.heal()
        self.assertEqual(self.kills(), 3)

    def test_command(self):
        def run(*a):
            return subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'server', 'career_backup.py'), self.db] + list(a) +
                                  ['--accounts', self.acc], capture_output=True, text=True)
        self.assertIn('no backups yet', run('list').stdout)
        self.assertIn('made stats-', run('make').stdout)
        self.count(5)
        self.assertIn('good', run('check').stdout)
        time.sleep(1.1)
        r = run('restore')
        self.assertIn('done: ', r.stdout, r.stderr)
        self.assertEqual(self.kills(), 3)
        self.assertNotEqual(run('restore', '20000101').returncode, 0)


class Running(unittest.TestCase):
    """With the backend itself."""
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix='bfbackup_')
        self.db, self.acc, self.log = (os.path.join(self.dir, n) for n in ('careers.db', 'accounts.json', 'plasma.log'))
        key = 'ab' * 32
        with open(self.acc, 'w') as f:
            json.dump({'version': 1, 'accounts': [{'key': key, 'name': 'Tester', 'seen': 1}]}, f)
        c = C.Careers(self.db)
        c.account(key, 'Tester', True)
        c.put('s', 1, 'server', [{'key': key, 'kind': 'classic', 'add': {'kills': 3, 'sc_general': 30}}])
        c.close()
        self.key, self.p = key, None

    def tearDown(self):
        self.stop()
        shutil.rmtree(self.dir, ignore_errors=True)

    def start(self):
        self.p = subprocess.Popen([sys.executable, '-I', os.path.join(ROOT, 'server', 'plasma.py'), '--host', HOST, '--port', str(FESL),
                                   '--theater-host', HOST, '--theater-port', str(THEATER), '--registry-port', str(REG), '--accounts', self.acc,
                                   '--careers', self.db, '--careers-second', os.path.join(self.dir, 'second'), '--log', self.log],
                                  stdout=subprocess.DEVNULL, stderr=open(os.path.join(self.dir, 'err.txt'), 'a'))
        self.until(lambda: self.score() is not None)

    def stop(self):
        if self.p:
            self.p.terminate()
            self.p.wait()
            self.p = None

    def until(self, what, seconds=20):
        end = time.time() + seconds
        while not what():
            self.assertLess(time.time(), end, text(self.log)[-1500:] + text(os.path.join(self.dir, 'err.txt'))[-1500:])
            time.sleep(0.1)

    def score(self):
        try:
            with socket.create_connection((HOST, REG), 5) as s:
                s.sendall(b'{"op": "career_card", "set": "classic", "name": "Tester"}\n')
                r = json.loads(s.makefile('rb').readline())
                return r.get('values', {}).get('score', 0)
        except OSError:
            return None

    def test_all(self):
        self.start()
        v = B.Vault(self.db, self.acc, os.path.join(self.dir, 'second'))
        self.until(lambda: len(v.list()) == 1)                      # one at the start, in both places
        self.assertEqual(len(os.listdir(os.path.join(self.dir, 'second'))), 1)
        self.assertEqual(self.score(), 30)
        c = C.Careers(self.db)                                      # more is earned
        c.put('s', 2, 'server', [{'key': self.key, 'kind': 'classic', 'add': {'sc_general': 100}}])
        c.close()
        self.assertEqual(self.score(), 130)
        time.sleep(1.1)
        r = subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'server', 'career_backup.py'), self.db, 'restore'],
                           capture_output=True, text=True, timeout=60)
        self.assertIn('done: the stats are as at', r.stdout, r.stderr)
        self.assertEqual(self.score(), 30)                          # the same backend, never stopped
        self.assertIsNone(self.p.poll())
        c = C.Careers(self.db)                                      # and it goes on counting
        self.assertEqual(c.put('s', 3, 'server', [{'key': self.key, 'kind': 'classic', 'add': {'sc_general': 7}}]), 'ok')
        c.close()
        self.assertEqual(self.score(), 37)
        with self.assertRaises(B.Bad):
            v.ask('stats-20000101-000000-auto.zip')
        self.assertEqual(self.score(), 37)
        self.stop()
        spoil(self.db)                                              # the disk went bad, and the power with it
        with open(self.acc, 'w') as f:
            f.write('{"acc')
        self.start()
        self.assertEqual(self.score(), 30)                          # the newest good one: made after the restore, not what it put away
        self.assertIn('RESTORED', text(self.log))


if __name__ == '__main__':
    unittest.main()
