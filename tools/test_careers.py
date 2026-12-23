"""Checks of the career database (server/careers.py), with made-up players only.  python tools/test_careers.py"""
import os
import re
import sqlite3
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'server'))
import career_keys as K
import careers as C

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')

T0 = 1766000000  # 17 Dec 2025, a Wednesday


class Clock:
    def __init__(self):
        self.t = T0

    def __call__(self):
        return self.t


def make_archive(path, records):
    db = sqlite3.connect(path)
    db.executescript('create table info(name text primary key, value text);'
                     'create table record(id integer primary key, platform int, name text, name_key text, place int, data blob);')
    db.execute("insert into info values('order', ?)", (C.order_id(),))
    for r in records:
        db.execute('insert into record values(?,?,?,?,?,?)', (r[0], C.PLATFORMS[r[1]], r[2], C.name_key(r[2]), r[3], C.pack(r[4])))
    db.commit()
    db.close()


class CareerTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        path = os.path.join(self.dir.name, 'archive.db')
        old = {'sc_general': 5000, 'kills': 400, 'deaths': 200, 'time': 3600, 'rank': 7, 'score': 5000, 'elo': 1300}
        make_archive(path, [(1, 'ps3', 'Old Soldier', 5000, old), (2, 'ps3', 'Champion', 3, dict(old, sc_general=9e6)),
                            (3, 'xbox', 'Old Soldier', 7000, old)])
        self.clock = Clock()
        self.c = C.Careers(os.path.join(self.dir.name, 'careers.db'), path, clock=self.clock)

    def tearDown(self):
        self.c.close()
        self.dir.cleanup()

    def put(self, n, key='a', server='s1', kind='classic', stream='x', **more):
        return self.c.put(stream, n, server, [{'key': key, 'kind': kind, 'add': more}])

    def test_counts_and_score(self):
        self.assertEqual(self.put(1, kills=3, sc_general=30, deaths=1), 'ok')
        v = self.c.values('a', 'classic')
        self.assertEqual((v['kills'], v['deaths'], v['score']), (3, 1, 30))
        self.assertEqual(self.c.values('a', 'reborn'), {})

    def test_repeat_not_counted(self):
        self.put(1, kills=3)
        self.assertEqual(self.put(1, kills=3), 'again')
        self.assertEqual(self.c.values('a', 'classic')['kills'], 3)

    def test_sets_apart(self):
        self.put(1, kills=3)
        self.put(2, kills=5, kind='reborn')
        self.assertEqual(self.c.values('a', 'classic')['kills'], 3)
        self.assertEqual(self.c.values('a', 'reborn')['kills'], 5)

    def test_bad_values(self):
        rows = [{'key': 'a', 'add': {'kills': float('nan'), 'deaths': -4, 'nonsense': 9, 'score': 99999, 'rank': 50}},
                {'key': 5, 'add': {'kills': 1}}, 'x', {'key': 'b', 'add': ['kills']}, {'key': 'c', 'add': {'kills': True}}]
        rows = [dict(x, kind='classic') if isinstance(x, dict) else x for x in rows] + [{'key': 'a', 'kind': 'golf', 'add': {'kills': 1}}]
        self.assertEqual(self.c.put('x', 1, 's1', rows), 'ok')
        for key in 'abc':
            self.assertFalse(self.c.values(key, 'classic').get('kills'))
        self.assertFalse(self.c.values('a', 'classic').get('score'))
        self.assertEqual(self.c.put('x', 0, 's1', []), 'bad')
        self.assertEqual(self.c.put('', 2, 's1', []), 'bad')

    def test_made_up_names_and_numbers(self):
        """What a server made up cannot make a career long, sink it, or stand in it for ever."""
        date = sorted(C.DATES)[0]
        today = (self.clock.t - C.AWARD_DAY_0) / 86400
        self.c.put('x', 1, 's1', [{'key': 'a', 'kind': 'reborn', 'add': dict({'r_junk%d' % i: 1 for i in range(500)}, r_veh_tank=5),
                                   'top': {date: today + 30, 'r_streak': 1e9}}])
        self.assertEqual(self.c.values('a', 'reborn'), {'r_veh_tank': 5})
        self.c.put('x', 2, 's1', [{'key': 'a', 'kind': 'reborn', 'top': {date: today, 'r_streak': 40}}])
        self.assertEqual(self.c.values('a', 'reborn')['r_streak'], 40)
        self.assertAlmostEqual(self.c.values('a', 'reborn')[date], today, 3)
        self.put(3, sc_general=100, sc_team=-20)
        self.assertEqual(self.c.values('a', 'classic')['score'], 80)
        self.put(4, sc_general=-1e9)
        self.put(5, sc_general=-1e9, sc_team=1e9)
        self.assertEqual(self.c.values('a', 'classic')['score'], 80)

    def test_every_name_of_ours_is_known(self):
        """The names the game's own code counts under (server_stats.cpp, careers.cpp) are all taken here."""
        text = open(os.path.join(ROOT, 'bf', 'src', 'server_stats.cpp'), encoding='utf-8').read()
        names = set(re.findall(r'AddLocked\(\w+, "(\w+)"', text)) | set(re.findall(r'what = "(\w+)"', text)) - {''}
        names |= set(re.findall(r'server_stats::Add\([^,]+, "(\w+)"', text))
        names.discard('seconds')                                        # (sent as map_<map>)
        self.assertGreater(len(names), 9)
        self.assertEqual({'r_' + n for n in names} - C.OURS, set())
        for key in re.findall(r'return "(\w+)";', text):
            self.assertTrue(any(n.endswith('_' + key) for n in C.OURS), key)

    def test_held_rows_have_a_limit(self):
        most, C.HELD_A_SERVER = C.HELD_A_SERVER, 3
        try:
            for n in range(1, 9):
                self.put(n, kills=5000)
        finally:
            C.HELD_A_SERVER = most
        self.assertEqual(self.c.db.execute('select count(*) from held').fetchone()[0], 3)

    def test_an_archive_of_another_kind(self):
        """Never the reason the backend does not start."""
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'o.db')
            make_archive(path, [])
            db = sqlite3.connect(path)
            db.execute("update info set value='other' where name='order'")
            db.commit()
            db.close()
            said = []
            c = C.Careers(':memory:', path, self.clock, said.append)
            self.assertIsNone(c.archive)
            self.assertEqual(len(said), 1)
            c.close()
            with open(path, 'wb') as f:
                f.write(b'not a database' * 100)
            self.assertIsNone(C.Careers(':memory:', path, self.clock, said.append).archive)

    def test_limits(self):
        self.put(1, kills=100)
        self.put(2, kills=5000)
        self.assertEqual(self.c.values('a', 'classic')['kills'], 100)
        self.assertEqual(self.c.db.execute('select count(*) from held').fetchone()[0], 1)
        self.put(3, kills=100)               # the three minutes' allowance (180) is nearly used
        self.assertEqual(self.c.values('a', 'classic')['kills'], 100)
        self.clock.t += 120
        self.put(4, kills=100)
        self.assertEqual(self.c.values('a', 'classic')['kills'], 200)

    def test_late_results(self):
        """An evening played while the backend could not be reached arrives at once and counts, on its own day."""
        self.c.account('a', 'Ann', True)
        for n in range(1, 721):                                         # an hour of 5 s messages, 20 kills a minute
            self.c.put('x', n, 's1', [{'key': 'a', 'kind': 'classic', 'add': {'kills': n % 3, 'time': 5}}],
                       at=self.clock.t - 86400 + n * 5)
        self.assertEqual(self.c.values('a', 'classic')['kills'], 720)
        self.assertEqual(self.c.values('a', 'classic')['time'], 3600)
        days = [r[0] for r in self.c.db.execute('select distinct day from ledger')]
        self.assertEqual(days, ['2025-12-16'])

    def test_long_match_offline(self):
        """Weeks later, a message for half an hour each: all of it, though the player played online since."""
        self.put(1, stream='new', kills=100)                            # just now, on another server
        for n in range(1, 9):                                           # 4 hours, 20 kills a minute
            at = self.clock.t - 20 * 86400 + n * 1800
            r = self.c.put('x', n, 's2', [{'key': 'a', 'kind': 'classic', 'add': {'kills': 600, 'time': 1800}}], at=at, since=at - 1800)
            self.assertEqual(r, 'ok')
        self.assertEqual(self.c.values('a', 'classic')['kills'], 4900)
        self.assertEqual(self.c.db.execute('select count(*) from held').fetchone()[0], 0)
        self.assertEqual(self.c.card('a', 'classic')['week']['kills'], 100)             # (this week's board: today's alone)

    def test_long_message_has_a_limit(self):
        self.c.put('x', 1, 's1', [{'key': 'a', 'kind': 'classic', 'add': {'kills': 9000}}], at=self.clock.t, since=0)
        self.assertEqual(self.c.values('a', 'classic'), {})             # an hour's allowance at most, whatever it says
        self.assertEqual(self.c.release('s1'), 1)                       # (and a person can count it after all)
        self.assertEqual(self.c.values('a', 'classic')['kills'], 9000)
        self.assertEqual(self.c.release('s1'), 0)

    def test_dates_and_sets(self):
        date = sorted(C.DATES)[0]
        self.c.put('x', 1, 's1', [{'key': 'a', 'kind': 'classic', 'top': {date: 50}, 'set': {'elo': 1100, 'score': 7}}])
        self.c.put('x', 2, 's1', [{'key': 'a', 'kind': 'classic', 'top': {date: 40}, 'set': {'elo': 1050}}])
        v = self.c.values('a', 'classic')
        self.assertEqual((v[date], v['elo'], v.get('score', 0)), (50, 1050, 0))

    def test_forget_server(self):
        self.put(1, kills=3, sc_general=30)
        self.put(1, kills=40, sc_general=400, server='bad', stream='y')
        self.put(2, key='b', kills=9, server='bad', stream='y')
        self.assertEqual(self.c.forget_server('bad'), 2)
        v = self.c.values('a', 'classic')
        self.assertEqual((v['kills'], v['score']), (3, 30))
        self.assertEqual(self.c.values('b', 'classic'), {})
        self.assertEqual(self.c.card('a', 'classic')['week']['kills'], 3)

    def test_block_server(self):
        self.c.block_server('s1', 'made up kills')
        self.assertEqual(self.put(1, kills=3), 'blocked')
        self.assertEqual(self.c.values('a', 'classic'), {})
        self.c.block_server('s1', '')
        self.assertEqual(self.put(2, kills=3), 'ok')

    def test_periods(self):
        self.c.account('a', 'Ann', True)
        self.put(1, kills=3, sc_general=30)
        self.clock.t += 8 * 86400
        self.put(2, kills=2, sc_general=20)
        self.assertEqual(self.c.board(period='week')['rows'][0]['kills'], 2)
        self.assertEqual(self.c.board(period='month')['rows'][0]['kills'], 5)
        self.assertEqual(self.c.board()['rows'][0]['kills'], 5)

    def test_board_only_protected(self):
        self.c.account('a', 'Ann', True)
        self.put(1, sc_general=30, kills=1)
        self.put(2, key='b', sc_general=90, kills=1)
        self.assertEqual([r['name'] for r in self.c.board()['rows']], ['Ann'])
        self.c.account('b', 'Bob', True)     # protected now: what was held counts
        b = self.c.board(me='a')
        self.assertEqual([r['name'] for r in b['rows']], ['Bob', 'Ann'])
        self.assertEqual((b['me']['place'], b['total']), (2, 2))
        self.assertEqual(self.c.card('a', 'classic')['places']['score'], [2, 2])

    def test_kd_board(self):
        for n, (k, kills, deaths) in enumerate((('a', 60, 30), ('b', 10, 1))):
            self.c.account(k, k, True)
            self.put(n + 1, key=k, kills=kills, deaths=deaths)
        self.assertEqual([r['name'] for r in self.c.board(sort='kd')['rows']], ['a'])

    def test_rename_keeps_career(self):
        self.c.account('a', 'Ann', True)
        self.put(1, kills=4)
        self.c.account('a', 'Anna')
        self.assertEqual(self.c.card('a', 'classic')['name'], 'Anna')
        self.assertEqual(self.c.values('a', 'classic')['kills'], 4)

    def test_unprotected_forgotten(self):
        self.c.account('a', 'Ann', True)
        self.put(1, kills=4)
        self.put(2, key='b', kills=4)
        self.clock.t += 31 * 86400
        self.assertEqual(self.c.forget_waiting(), 1)
        self.assertEqual(self.c.values('b', 'classic'), {})
        self.assertEqual(self.c.values('a', 'classic')['kills'], 4)

    def test_claim(self):
        self.assertEqual(self.c.claim('a', 'ps3', 'Old Soldier'), (False, 'protect_first'))
        self.c.account('a', 'Ann', True)
        self.put(1, kills=3, sc_general=30)
        self.put(2, kills=7, sc_general=70, kind='reborn')
        self.assertEqual(self.c.claim('a', 'ps3', 'nobody'), (False, 'not_found'))
        self.assertEqual(self.c.claim('a', 'ps3', 'old  soldier'), (True, ''))
        v = self.c.values('a', 'classic')
        self.assertEqual((v['kills'], v['score']), (403, 5030))
        self.assertEqual(self.c.values('a', 'reborn')['kills'], 7)      # Reborn stays our own
        self.assertEqual(self.c.board()['rows'][0]['score'], 30)        # the board opens on play since the reset
        self.assertEqual(self.c.board(original=True)['rows'][0]['score'], 5030)
        self.assertEqual(self.c.board('reborn', original=True)['rows'][0]['score'], 70)
        self.assertEqual(self.c.claim('a', 'ps3', 'Champion'), (False, 'have_one'))
        self.assertEqual(self.c.claim('a', 'xbox', 'Old Soldier'), (True, ''))
        self.assertEqual(self.c.values('a', 'classic')['kills'], 803)
        self.c.account('b', 'Bob', True)
        self.assertEqual(self.c.claim('b', 'ps3', 'Old Soldier'), (False, 'taken'))
        self.put(3, kills=1, sc_general=10)                             # play after a claim adds on top
        self.assertEqual(self.c.values('a', 'classic')['kills'], 804)

    def test_claim_review_and_report(self):
        for k in 'ab':
            self.c.account(k, k, True)
        self.put(1, kills=3, sc_general=30)
        self.assertEqual(self.c.claim('a', 'ps3', 'Champion'), (True, 'review'))
        self.assertEqual(self.c.values('a', 'classic')['kills'], 3)     # not until a person approves it
        self.c.decide_claim('ps3', 2, True)
        self.assertEqual(self.c.values('a', 'classic')['kills'], 403)
        self.assertFalse(self.c.report_claim('a', 'ps3', 'Champion', 'mine'))
        self.assertTrue(self.c.report_claim('b', 'ps3', 'Champion', 'mine'))
        self.assertFalse(self.c.report_claim('b', 'ps3', 'Champion', 'again'))
        self.assertEqual(self.c.values('a', 'classic')['kills'], 3)
        self.assertEqual(len(self.c.waiting_claims()), 1)
        self.c.decide_claim('ps3', 2, False)
        self.assertEqual(self.c.claim('b', 'ps3', 'Champion'), (True, 'review'))

    def test_reports_cannot_be_used_against_players(self):
        for k in 'abcd':
            self.c.account(k, k, True)
        self.assertTrue(self.c.claim('a', 'ps3', 'Champion')[0])
        self.c.decide_claim('ps3', 2, True)
        self.assertTrue(self.c.report_claim('b', 'ps3', 'Champion', 'mine'))
        self.assertEqual(self.c.waiting_claims()[0]['reports'][0]['text'], 'mine')
        self.c.decide_claim('ps3', 2, True)                              # a person looked: it is theirs
        self.assertEqual(self.c.waiting_claims(), [])
        self.assertTrue(self.c.report_claim('c', 'ps3', 'Champion', 'no, mine'))
        self.assertEqual(self.c.values('a', 'classic')['kills'], 400)    # stays theirs while a person looks again
        self.assertEqual(len(self.c.waiting_claims()), 1)
        for n in (71, 72):                                               # two open reports are the most for one account
            self.c.db.execute("insert into report(platform, record, account, at, text) values(2, ?, ?, 0, '')", (n, self.c.account('d')))
        self.assertFalse(self.c.report_claim('d', 'ps3', 'Champion', 'mine'))

    def test_failed_step_changes_nothing(self):
        self.put(1, kills=3)
        with self.assertRaises(ZeroDivisionError):
            with self.c.step():
                self.c.db.execute('delete from career')
                1 / 0
        self.assertEqual(self.c.values('a', 'classic')['kills'], 3)

    def test_keys(self):
        self.assertFalse(K.INCREMENT & K.HIGH or K.INCREMENT & K.SET or K.HIGH & K.SET)
        self.assertEqual(C.unpack(C.pack({'kills': 2, 'deaths': 0})), {'kills': 2})


if __name__ == '__main__':
    unittest.main()
