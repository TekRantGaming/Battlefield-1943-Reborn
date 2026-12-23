"""Made-up careers to look at the stats, medals, leaderboards and old stats screens with: nobody's real numbers.

    python -I tools/test_progression.py <folder> [--name Soldier43] [--players 60]

Makes in <folder>: careers.db and accounts.json for a backend of one's own (server/plasma.py --careers, --accounts),
originals.db with a few made-up "old records" to claim (--career-archive; try "Old Soldier" on PS3, "Taken Name" for one that
is taken, "Top Player" for one that waits for approval), and settings.txt: the player's name and recovery code (an example,
never a real one) to put in the test game's bf1943-settings.txt.
"""
import argparse
import hashlib
import json
import os
import random
import sqlite3
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'server'))
import careers as C
import ed25519

CODE = 'ABCDEFGHJKMNPQRSTVWX'
FIRST = ('Rusty', 'Island', 'Reef', 'Palm', 'Tide', 'Coral', 'Sandy', 'Ridge', 'Mango', 'Harbour', 'Storm', 'Salty', 'Quiet', 'Lucky')
LAST = ('Pilot', 'Gunner', 'Scout', 'Marine', 'Sailor', 'Medic', 'Driver', 'Hawk', 'Fox', 'Otter', 'Turtle', 'Crab')
ONCE = 'p5 p22 op88 op3 op5 op1 op12 op6 op4 p2 p3 p4 p1 p12 p11 op7 pq4 pq2 op2 op9 op10 op11 p7 p10'.split()
STAMPS = 's5 s7 s8 s4 s3 s2 s6 s1 s20 s23 s22 s18 s21 s17 s19 s9 s24 s16 s10 s11 s13 sq85 sq1 sq564'.split()
GUNS = 'Thompson Nambu100 garand Type5 Springfield K98 m1911 Nambupistol HGUS HGJAP USrf JAPrf M18US M18JAP ExpackUS Knife'.split()


def key_of(code):
    return ed25519.public_key(hashlib.sha512(('BF1943 Reborn account\n' + code).encode()).digest()[:32]).hex()


def career(r, kills, tags=False):
    """A believable career with that many kills."""
    today = time.time() / 86400 - 13879     # the game counts days from 1 January 2008
    v = {'kills': kills, 'deaths': int(kills * r.uniform(.5, 1.6)), 'time': kills * r.randint(40, 90)}
    wins, rounds = 0, max(1, v['time'] // 900)
    left = kills
    for g in GUNS:
        n = min(left, int(kills * r.uniform(0, .085)))
        left -= n
        shots = n * r.randint(12, 40)
        v.update({'c_%s__kw_g' % g: n, 'c_%s__sfw_g' % g: shots, 'c_%s__shw_g' % g: int(shots * r.uniform(.1, .35)),
                  'c__%s_hsh_g' % g: int(n * r.uniform(0, .3))})
    for m in ('Corsair', 'Zero', 'Sherman', 'Chiha', 'Willys', 'Kuregane', 'boav', 'mgstat', 'aav', 'bombers'):
        n = min(left, int(kills * r.uniform(0, .05)))
        left -= n
        v.update({'c__%s_ki_g' % m: n, 'c__%s_db_g' % m: n // 4, 'c_%s__si_g' % m: n * r.randint(20, 90)})
    for k in ('ass', 'spe', 'sup'):
        v['c__%s_ko_g' % k] = int(kills * r.uniform(.1, .4))
    for m in ('wake', 'iwo', 'guadalcanal', 'coral'):
        won = r.randint(0, rounds // 4 + 1)
        wins += won
        v.update({'r_%s_kills' % m: kills // 4, 'r_%s_deaths' % m: v['deaths'] // 4, 'r_%s_wins' % m: won,
                  'r_%s_losses' % m: max(0, rounds // 4 - won), 'r_map_' + m: v['time'] // 4})
    v.update(wins=wins, losses=max(0, rounds - wins), r_rounds=rounds, r_captures=kills // 9, r_defends=kills // 14,
             r_headshots=sum(x for k, x in v.items() if k.endswith('_hsh_g')), r_botkills=kills * 2, r_streak=min(31, 3 + kills // 60),
             r_repairs=kills // 20, r_heals=kills // 30, r_melee=kills // 25, r_assists=kills // 5, r_vk_plane=v['c__Corsair_ki_g'] + v['c__Zero_ki_g'],
             r_vk_tank=v['c__Sherman_ki_g'] + v['c__Chiha_ki_g'], r_kit_infantry=v['time'] // 3, r_kit_rifleman=v['time'] // 3,
             r_kit_scout=v['time'] // 5, c_p2_smg__kw_g=min(41, kills // 6), c_op1___ccp_g=min(26, kills // 9), c_p7___ko_g=min(10000, kills),
             c_op12___ccp_g=min(44, kills // 9), c_op10___out_g=min(50, rounds), c_op11___out_g=min(130, rounds), c_op3___dk_g=min(13, kills // 14),
             c_op9_win_wake_out_g=min(2, wins), c_op6_planes__si_g=min(1200, v['c_Corsair__si_g']), c_pq4___sqs_g=min(100, kills // 7))
    for a in r.sample(ONCE, min(len(ONCE), kills // 70)):
        v.update({a + '_00': 1, a + '_01': round(today - r.uniform(0, 20), 2)})
    for a in r.sample(STAMPS, min(len(STAMPS), kills // 12)):
        v.update({a + '_00': r.randint(1, kills // 40 + 1), a + '_01': round(today - r.uniform(0, 20), 2)})
    if tags:    # Reborn only
        v.update(r_tag_bronze=kills // 90, r_tag_silver=kills // 150, r_tag_gold=kills // 400, r_bottags=kills // 30, dogr=kills // 110)
        v['dogt'] = v['r_tag_bronze'] + v['r_tag_silver'] + v['r_tag_gold']
    v.update(sc_general=kills * 10, sc_objective=kills * 3, sc_team=kills, sc_squad=kills, sc_bonus=sum(20 * x for k, x in v.items() if k in [
        s + '_00' for s in STAMPS]))
    return {k: x for k, x in v.items() if x}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('folder')
    ap.add_argument('--name', default='Soldier43')
    ap.add_argument('--players', type=int, default=60)
    a = ap.parse_args()
    os.makedirs(a.folder, exist_ok=True)
    paths = {n: os.path.join(a.folder, n) for n in ('careers.db', 'accounts.json', 'originals.db', 'settings.txt')}
    for p in paths.values():
        for end in ('', '-wal', '-shm'):
            if os.path.exists(p + end):
                os.remove(p + end)
    r, now = random.Random(1943), int(time.time())
    db = sqlite3.connect(paths['originals.db'])
    db.executescript('create table info(name text primary key, value text); create table record(id integer primary key, '
                     'platform int, name text, name_key text, place int, data blob);')
    db.execute("insert into info values('order', ?)", (C.order_id(),))
    for n, (platform, name, place, kills) in enumerate(((2, 'Old Soldier', 5200, 4100), (3, 'Old Soldier', 91000, 700),
                                                        (2, 'Taken Name', 7000, 900), (2, 'Top Player', 12, 60000))):
        v = {k: x for k, x in career(r, kills).items() if k in C.KNOWN}
        v['score'] = C.score_of(v)
        v['rank'] = 50 if kills > 10000 else 36 if kills > 4000 else 20
        db.execute('insert into record values(?,?,?,?,?,?)', (n + 1, platform, name, C.name_key(name), place, C.pack(v)))
    db.commit()
    db.close()
    c = C.Careers(paths['careers.db'], paths['originals.db'], clock=lambda: now)
    accounts = []

    def player(key, name, n, both):
        c.account(key, name, True)
        for kind, kills in both:
            if kills:
                v = career(r, kills, kind == 1)
                with c.step():
                    c._count(c.account(key), 'test', kind, v, {}, now - r.choice((0, 0, 9, 40)) * 86400 if n else now)
        accounts.append({'key': key, 'name': name, 'created': now, 'seen': now, 'progress': {'achievements': r.sample(range(1, 13), 4)}})
    player(key_of(CODE), a.name, 0, ((0, 640), (1, 950)))
    for n in range(a.players):
        player(hashlib.sha256(b'%d' % n).hexdigest(), (r.choice(FIRST) + r.choice(LAST))[:12] + str(n), n + 1,
               ((0, int(r.paretovariate(.8) * 20) % 9000), (1, int(r.paretovariate(.8) * 15) % 5000)))
    c.claim(accounts[1]['key'], 'ps3', 'Taken Name')
    c.close()
    with open(paths['accounts.json'], 'w', encoding='utf-8') as f:
        json.dump({'accounts': accounts}, f)
    with open(paths['settings.txt'], 'w', encoding='utf-8') as f:
        f.write('player_name = %s\nplayer_name_chosen = 1\naccount_code = %s\naccount_name = %s\n' % (a.name, CODE, a.name))
    print('%d made-up players in %s' % (len(accounts), a.folder))


if __name__ == '__main__':
    main()
