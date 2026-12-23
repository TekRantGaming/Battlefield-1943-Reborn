"""TekRantGaming's tool for the careers (server/careers.py), on the backend's machine; the backend may be running.

    python -I tools/careers_admin.py <careers.db> state                   how many players, servers and waiting claims
    python -I tools/careers_admin.py <careers.db> servers                 each server that counted, the newest first
    python -I tools/careers_admin.py <careers.db> block <server> <why>    its counts are not taken from now on
    python -I tools/careers_admin.py <careers.db> unblock <server>
    python -I tools/careers_admin.py <careers.db> forget <server> --yes   everything it ever counted, out of every career
    python -I tools/careers_admin.py <careers.db> held                    counts kept aside: more than anyone can earn
    python -I tools/careers_admin.py <careers.db> release <server>        what was kept aside from that server counts after all
    python -I tools/careers_admin.py <careers.db> claims                  old records waiting for a decision, and why
    python -I tools/careers_admin.py <careers.db> decide <ps3|xbox> <record> yes|no

<server>: the start of its id from "servers", enough to be the only one. decide yes: the record joins the player's Classic
stats; no: it is free again. "forget" without --yes only says what it would change.
"""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'server'))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # beside careers.py, as a server is deployed
import careers as C  # noqa: E402

PLATFORM = {n: name for name, n in C.PLATFORMS.items()}


def day(t):
    return time.strftime('%Y-%m-%d %H:%M', time.gmtime(t)) if t else '-'


def the_server(c, start):
    found = [r[0] for r in c.db.execute('select id from server where substr(id, 1, ?)=?', (len(start), start))]
    if len(found) != 1 or len(start) < 6:
        raise SystemExit('%d servers begin with that: give the start of one id (6 letters or more)' % len(found))
    return found[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('db')
    ap.add_argument('do', choices=('state', 'servers', 'block', 'unblock', 'forget', 'held', 'release', 'claims', 'decide'))
    ap.add_argument('rest', nargs='*')
    ap.add_argument('--yes', action='store_true')
    a = ap.parse_args()
    if not os.path.exists(a.db):
        raise SystemExit('there is no %s' % a.db)
    c = C.Careers(a.db)
    q, rest = c.db.execute, a.rest
    need = {'block': 2, 'unblock': 1, 'forget': 1, 'release': 1, 'decide': 3}.get(a.do, 0)
    if len(rest) < need:
        ap.error('%s needs %d more' % (a.do, need - len(rest)))
    if a.do == 'state':
        for what, sql in (('players with a protected name', 'select count(*) from account where kept'),
                          ('players without one (kept %d days)' % C.HOLD_DAYS, 'select count(*) from account where not kept'),
                          ('servers that counted', 'select count(*) from server'),
                          ('of them blocked', "select count(*) from server where blocked!=''"),
                          ('counts kept aside', 'select count(*) from held'),
                          ('old records claimed', "select count(*) from claim where state='active'")):
            print('%-42s %d' % (what, q(sql).fetchone()[0]))
        print('%-42s %d' % ('old records waiting for a decision', len(c.waiting_claims())))
    elif a.do == 'servers':
        for sid, name, first, last, blocked in q('select * from server order by last desc'):
            days, players = q('select count(distinct day), count(distinct account) from ledger where server=?', (sid,)).fetchone()
            aside = q('select count(*) from held where server=?', (sid,)).fetchone()[0]
            print('%s  %-32s %s to %s  %d days, %d players%s%s' % (sid[:12], name[:32], day(first), day(last), days, players,
                  ', %d kept aside' % aside if aside else '', '  BLOCKED: ' + blocked if blocked else ''))
    elif a.do in ('block', 'unblock'):
        sid = the_server(c, rest[0])
        c.block_server(sid, ' '.join(rest[1:])[:200] if a.do == 'block' else '')
        print('%s: %s' % (sid[:12], 'its counts are not taken from now on' if a.do == 'block' else 'counts again'))
    elif a.do == 'forget':
        sid = the_server(c, rest[0])
        n = q('select count(distinct account) from ledger where server=?', (sid,)).fetchone()[0]
        if a.yes:
            print('%s: out of %d careers' % (sid[:12], c.forget_server(sid)))
        else:
            print('%s counted for %d players. With --yes that is taken out of their careers; it cannot be brought back.' % (sid[:12], n))
    elif a.do == 'release':
        sid = the_server(c, rest[0])
        print('%s: %d messages counted' % (sid[:12], c.release(sid)))
    elif a.do == 'held':
        for at, sid, name, kind, why in q('select h.at, h.server, account.name, h.kind, h.why from held h left join account on '
                                          'account.id=h.account order by h.at desc limit 100'):
            print('%s  %s  %-16s %-8s %s' % (day(at), sid[:12], name or '-', C.SETS[kind], why))
    elif a.do == 'claims':
        for w in c.waiting_claims():
            print('%-5s %-9d "%s" for %s since %s: %s' % (PLATFORM[w['platform']], w['record'], w['name'], w['account'] or '-', day(w['at']),
                  'one of the top %d' % C.CLAIM_HOLD_TOP if w['state'] == 'review' else 'reported'))
            for r in w['reports']:
                print('        %s, %s: %s' % (r['account'] or '-', day(r['at']), r['text'] or '(no words)'))
    elif a.do == 'decide':
        if rest[0] not in C.PLATFORMS or not rest[1].isdigit() or rest[2] not in ('yes', 'no'):
            ap.error('decide <ps3|xbox> <record> yes|no')
        if not c.decide_claim(rest[0], int(rest[1]), rest[2] == 'yes'):
            raise SystemExit('no such claim')
        print('decided: %s' % ('it joins their Classic stats' if rest[2] == 'yes' else 'the record is free again'))
    c.close()


if __name__ == '__main__':
    sys.exit(main())
