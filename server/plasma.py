"""Exploratory EA Plasma backend for the Xbox 360 build of Battlefield 1943: FESL (login, accounts) on 18241 and
Theater (game lists, joining) on 18246. Our own code.

The 360 client talks plain TCP (no ProtoSSL: on the console the Xbox security gateway encrypted the link) to the
address the port gives XOnlineGetServiceInfo (bf/src/online_services.cpp), port 18241. Packets:

    4 bytes   type ("fsys", "acct", ...)
    4 bytes   big endian: transmission type in the top byte (0xC0 request, 0x80 response, 0xF0 and 0xB0 multi
              part, 0x00 ping), packet id in the low 24 bits
    4 bytes   big endian total length, header included
    payload   "key=value" lines joined by "\\n", values with spaces in double quotes, a zero byte at the end

Theater uses the same framing; the 4 letters are the command (CONN, USER, ...), requests carry 0x40000000 and
replies 0, the request's TID comes back in the reply.

Every packet in and out is logged. Unknown transactions are logged and answered with their TXN (FESL) or TID
(Theater) only, so the next step the client asks for shows up in the log.

    python -I server/plasma.py [--theater-host 127.0.0.1] [--log runs/plasma.log] [--seconds N]
"""
import argparse
import asyncio
import base64
import datetime
import faulthandler
import itertools
import json
import os
import random
import struct
import sys
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I leaves the script's folder out
import bans  # noqa: E402
import gmhost  # noqa: E402
import player_stats  # noqa: E402
import stats  # noqa: E402
import text_filter  # noqa: E402

HEADER = 12
MULTI_LIMIT = 8064   # packets larger than this go as multi part (the client says fragmentSize=8096)
MULTI_CHUNK = 6000   # raw payload bytes per part
MULTI = (0xB0000000, 0xF0000000)  # multi part response, request
# The most a client's packet, a multi part request's whole payload and a stats request's keys may be (the game splits
# anything over fragmentSize=8096 into parts and asks for up to 201 stats); more ends the connection or is cut.
MAX_PACKET = 65536
MAX_MULTI = 262144
MAX_STAT_KEYS = 1024
# One address can be several players (a household, a LAN party), so a join's state goes by who: (address, the player id
# the game says with "reserve"; '' for a game that says none, which shares that one). An address keeps its newest
# ADDRESS_RESERVATIONS picks, ADDRESS_PICKS of them counted as on their way, and ADDRESS_QUEUED places waiting in queues.
ADDRESS_RESERVATIONS = 64
ADDRESS_PICKS = 4
ADDRESS_QUEUED = 8
RESERVATIONS = {}  # who -> (GID, time): the server picked in our menu, for the next Quick Match
# A full server refuses new joins (TekRantGaming, 15 Nov 2026: players joining a full server; the game itself lets in up
# to 64, and a join over the game's own cap crashed a test server). A server is full when the players its host last
# reported (every 5 s) and the players who picked it in the last JOIN_WINDOW seconds and are still on their way reach
# its MAX-PLAYERS. PICKS keeps each player's first pick of a server (a renewal of the same pick keeps its place).
PICKS = {}  # who -> (GID, time of the first pick, the server's players then, seconds it counts as on the way)
JOIN_WINDOW = 30
# A pick whose game got the server's address (Theater EGAM) is in the host's player count from the host's next status
# on (its link is up within 2 s of the address: 424 joins on Hetzner, 17 Nov 2026). Until 0.4.7.4 it was counted as on
# its way for the whole JOIN_WINDOW: when another player left meanwhile, the count did not rise and the slot stayed
# held for nobody (99 of the 144 picks counted on their way in a "full" refusal there had their address already).
ARRIVED = {}  # who -> (GID, time its game got the server's address)
ARRIVED_COUNTED = 3  # a host's status this long after the address counts the player
# The join queue (TekRantGaming, 18 Nov 2026: "a server que system with a popup showing you your position in the que
# that updates there should also be a close button"). A game that says "queue": 1 in its "reserve" gets a place in the
# full server's queue instead of the refusal ({"op": "queued", "token", "position", "total"}) and asks again with
# "queue" every few seconds: its place, or "reserved" once one is free for it (its next Quick Match joins, as after
# "reserve"). A free slot goes to the queue's first player: nobody gets in past a waiting one (a game without the queue
# is refused as full while players wait, a pick of a server with room for everyone waiting and one more goes in).
# A place whose game stops asking for QUEUE_TIMEOUT seconds is given up, "queue_leave" gives it up at once (the pop-up's
# Close), and a pick of another server leaves it. A queue outlives its server's lost link for SERVER_GONE_GRACE
# seconds (the host registers again, as a new game: the queue follows it by the server's address).
QUEUE = []  # the waiting players, oldest first: {'token', 'gid', 'address', 'id', 'server', 'since', 'seen'}
QUEUE_TIMEOUT = 15
QUEUE_MOST = 64        # a server's queue holds at most this many
MOST_PLAYERS = 128     # lists of a server's players are cut at this
BIGGEST_SERVER = 64    # server sizes: 24 (the game's own) and less, 32, 64 (docs/SERVER-SIZES.md)
ADMIT_WINDOW = 90      # a player let in from the queue counts as on the way this long (from Home, the game starts first)
SERVER_GONE_GRACE = 30
GONE = {}  # GID -> when its server's link ended
NAMES = {}  # a name, lower case -> (player id, held until: None while its player is online), see free_name
MATCH_SCORES = {}  # a game's GID -> {name, lower case -> {'name', 'score', 'at'}}: the scoreboard, from the players' games
# The website's totals (server/stats.py): players who joined a match, this month's, hours played. Kept in --stats.
STATS = stats.Stats()
# Each player's career, Classic and Reborn (career_desk.py, careers.py), with --careers (the main backend). None on a LAN or
# a package's own backend: its hosts ask the main backend themselves (gmhost.py, a voucher the player's game signs).
CAREERS = None
CAREERS_WRONG = [0.0, 0.0]  # when the careers' database last failed a question, and when a failed question was last noted


def careers(what, *args, **more):
    """A question to the careers (career_desk.py), or None when it fails: a database that cannot answer (a full disk, a damaged
    file) must never end a server's or a game's connection. The upkeep looks at the database soon after (careers_kept)."""
    try:
        return getattr(CAREERS, what)(*args, **more)
    except Exception as e:
        now = time.time()
        if type(e).__module__ == 'sqlite3':
            CAREERS_WRONG[0] = now
        if now - CAREERS_WRONG[1] > 60:
            CAREERS_WRONG[1] = now
            print('careers: %s FAILED: %r' % (what, e), flush=True)
        return None


CAREERS_SYNC = {'n': 0, 'task': None}


async def careers_on_disk():
    """True once everything counted until now is on the disk itself (careers.py sync), False when the disk refuses. One write
    for everybody who waits; nobody else's connection waits for it."""
    before = CAREERS_SYNC['n']  # (a write that already runs may have begun before what we counted)
    while CAREERS_SYNC['n'] == before:
        task = CAREERS_SYNC['task']
        if task and not task.done():
            await asyncio.wait({task})
        elif CAREERS:
            CAREERS_SYNC.update(n=before + 1, task=asyncio.ensure_future(asyncio.to_thread(CAREERS.c.sync)))
        else:
            return False
    try:
        await asyncio.shield(CAREERS_SYNC['task'])
        return True
    except Exception as e:
        print('careers: THE DISK REFUSED: %r' % e, flush=True)
        return False

# A LAN backend's word for its players' games: 'yes' (its servers reach the main backend, --careers-main), 'later' (no answer
# from there now: what is played waits on its servers' disk), 'no' (nothing is recorded).
LAN_COUNTS = 'no'
LAN_NOW = None          # the main backend's clock less ours, in seconds, once it said

# ---- Protect your name (TekRantGaming, 15 Nov 2026: "a secure your username option ... prevents anyone else from
# taking that name ... store long term progression tracking for the user", with no email and no setup from players).
# An account is an Ed25519 public key (the game makes the key from the player's recovery code, bf/src/account_key.cpp)
# with a name and the player's progress. Every account request is signed over a one time challenge from here
# ({"op": "challenge"}), so a request seen on the network cannot be used again and the code never leaves the player's
# PC. A protected name is the account's alone: a name check or a login under it from anyone who did not sign in for
# it gets a number (Name2), and stats for it are only taken signed. A protected name is its owner's for good (TekRantGaming,
# 21 Dec 2026: "Protected name should now be permanent"; until 0.4.8.12 one unused for 180 days was free again).
ACCOUNTS = {}       # public key (hex) -> {'key', 'name', 'created', 'seen', 'progress': {'stats', 'seconds',
                    #                      'score', 'captures', 'achievements'}}
ACCOUNT_NAMES = {}  # a protected name, lower case -> its account's key
ACCOUNTS_FILE = None  # --accounts: kept here (written within --accounts-save-every seconds of a change)
ACCOUNTS_DIRTY = [False]
CHALLENGES = {}     # nonce -> time given (a minute and a half to use it, once)
CHALLENGES_BY_IP = {}  # address -> [times]: at most 120 a minute
VERIFIED = {}       # key -> (player id, address, until): who signed in for the account's name, and from where
CLAIMS = {}         # address -> [times]: new and renamed names, at most CLAIMS_AN_HOUR
CLAIMS_AN_HOUR = 5
VERIFIED_FOR = 12 * 3600  # a sign in holds the name for the game's FESL login for this long (same id and address)

# ---- Team names (TekRantGaming, 16 Nov 2026: "permanently secure TekRantGaming and ZALIAS names and all variations of
# these names ... and provide a key for both users to keep that will allow them to use their names in the launcher").
# Each owner's account is the public half of the key their recovery code makes (the codes are only with them). It holds
# the owner's name, every name below and every lookalike of them (team_owner): nobody else can protect, sign in for or
# log in under one (they get Soldier with a number), stats for them come only signed by the owner, they never
# expire, and the owner plays under any of them with the same code (signed_name, claim). Lookalikes: any case,
# underscores, leetspeak (0 o, 1 i, l i, 3 e, 4 a, @ a, 5 s, 7 t, 2 z), doubled letters, anything before or after a
# "contains" stem, up to "typos" edits of a stem once prefixes and suffixes (xX, The, Real, Its, digits, TV...) are
# off, and "parts": a name made of a "before" word (or none), a "middle" word and an "after" word, with a slip in each
# (one edit each, two in all; with no "before" the middle exactly as written; the middle starting with the middle
# word's letter, or for a Z its lookalike S or its neighbour X; no letter of the middle taken as an "after" word's
# extra first letter), so
# ThatZalisGai, ThatSaliasGuy and ZaliaGai are ZALIAS's while ThatTallGuy, ThatSaladGuy and ZaidGuy are not. TekRantGaming's watchlist of variations is in "names", each entry with spaces,
# dots and hyphens left out (names are 3 to 15 letters, digits and underscores). --team-names FILE replaces this list.
TEAM_OWNERS = [
    {'owner': 'TekRantGaming', 'key': 'a183dac812d9732ea9982188b799feb4eb2f8e074977568b3f8f690a9c63b18a',
     'contains': ['TekRantGaming', 'TekRant', 'TekRG'], 'typos': {'TekRantGaming': 2},
     'names': ['TekRantGaming', 'TekRant', 'TekRG', 'TekRantG', 'TekRantGame', 'TekRantGames', 'TekRantGamer',
               'TekRantGamers', 'TekRantGamingTV', 'TekRantGamingOfficial', 'TekRantGamingUK', 'TekRantGamingDev',
               'TekRantGamingProject', 'TekRantGamingTeam', 'TekRantGamingCommunity', 'TekRantGamingNetwork',
               'TekRantGamingServer', 'TekRantGamingServers', 'TekRantGamingOrg', 'TekRantGamingCom',
               'Tek_Rant_Gaming', 'TekRant_Gaming', 'TekRantGaming_', '_TekRantGaming', 'TekRantGaming1',
               'TekRantGaming2', 'TekRantGaming01', 'TekRantGaming123', 'TekRantGamingX', 'xTekRantGaming',
               'TheTekRantGaming', 'RealTekRantGaming', 'ItsTekRantGaming', 'ImTekRantGaming', 'OfficialTekRantGaming',
               'TechRantGaming', 'TekRankGaming', 'TekRantGamng', 'TekRantGming', 'TekRantGamin', 'TekRantGamming',
               'TekRantGamimg', 'TekRantGamig', 'TekRantGaiming', 'TekRantGmaing', 'TekRantGamingg', 'TekRanttGaming',
               'TekkRantGaming', 'TekRanntGaming', 'TekRantGam1ng', 'TekRantG4ming', 'T3kRantGaming', 'TekR4ntGaming',
               'TekR@ntGaming', 'T3kR4ntG4ming', 'TekRantG4m1ng', 'TekRantGm', 'TekRGaming', 'TekRantGamez',
               'TekRantGmz', 'TekRantGng', 'TekRant_G', 'tekrantgamingcom', 'wwwtekrantgamingcom',
               'chattekrantgamingcom', 'tek_rant']},
    {'owner': 'ZALIAS', 'key': 'da315ef804e4b95c28113f41e930b9a9227a88b227f480dd43b52505193f3bfb',
     'contains': ['ZALIAS', 'ThatZalia', 'ZaliaGuy'],
     'typos': {'ZALIAS': 1},
     # ThatZaliaSGuy (16 Nov 2026, TekRantGaming: "do the same for the following name too ThatZaliaSGuy"): ZALIAS's
     # own other name, so under this key too; its 25073 entry variation list is caught by these rules but for the
     # generic short forms in TEAM_NAMES_LEFT_FREE (tools/test_accounts.py team checks a sample)
     'parts': {'before': ['That', 'Dat', 'Tha', 'Da', 'The', 'Tht', ''], 'middle': ['Zalias', 'Zalia'],
               'after': ['Guy', 'Gai', 'Gui', 'Guey', 'Guys', 'Dude', 'Boy', 'Man']},
     'names': ['ZALIAS', 'ZAlias', 'ZALIAS_', '_ZALIAS', 'ZALIAS1', 'ZALIAS01', 'ZALIAS123', 'ZALIASX', 'TheZALIAS',
               'ItsZALIAS', 'ImZALIAS', 'RealZALIAS', 'OfficialZALIAS', 'ZALIASOfficial', 'ZALIASGaming',
               'ZALIASGamer', 'ZALIASDev', 'ZALIASTeam', 'ZALIASProject', 'ZALIASNetwork', 'Z_A_L_I_A_S', 'Zaliass',
               'Zaliasss', 'Zallias', 'Zalais', 'Zaliasz', 'Zalials', 'Zalius', 'Zaleas', 'Zaleis', 'Zalies', 'Zalyas',
               'Zalyass', 'Zaliash', 'Zalias2', 'Zalias3', 'ZaliasYT', 'ZaliasTV', 'ZaliasUK', 'ZaliasGames',
               'ZaliasG', 'ZAL1AS', 'ZALlAS', 'Z4LIAS', 'Z@LIAS', 'Z4L1AS', 'ZALl4S', '2ALIAS', 'ZALIA5', 'ZALlA5',
               'ZALIASSSS', 'ZALIAScom', 'wwwzaliascom', 'z_alias', 'ThatZaliaSGuy', 'ThatZaliaGuy', 'ThatZalia',
               'TZalia', 'TZaliaGuy', 'ZaliaGuy', 'ThatZalGuy', 'ThatZaliGuy', 'DatZaliaGuy', 'ThatxZaliaxSxGu']},
]
# The watchlist's generic entries, left free for everyone (they would block normal players): TekRantGaming decides.
TEAM_NAMES_LEFT_FREE = ['TRG', 'TRGaming', 'TRGGaming', 'TR_Gaming', 'TekGaming', 'Tek_Gaming', 'RantGaming', 'Rant',
                        'Gaming', 'TechRant', 'Tech_Rant',
                        # ThatZaliaSGuy's short forms
                        'TZG', 'TZSG', 'TZAG', 'ThatZ', 'ThatZG', 'ThtZG', 'ThatZGuy', 'ZGuy', 'ZSGuy', 'TZGuy', 'TZSGuy',
                        'Zal', 'Zali', 'Zals', 'Zalia', 'ZalGuy', 'ZalsGuy', 'ZaliGuy', 'TZalGuy', 'ThatSGuy', 'ThatGuy']
TEAM = {'owners': [], 'by_key': {}, 'exact': {}, 'free': set(), 'cache': {}}  # set_team_names, below the accounts

# ---- The version players need (TekRantGaming, 13 Nov 2026: "server version check for latest version and only to allow
# latest version on and reject and prompt outdated clicnt connections give them a popup advising and a button to update
# now or close"). The newest release, from the same feed the game's own updater reads (--version-feed, asked every few
# minutes), or a version given by hand (--required-version). With neither there is no gate, as before v0.4.0.
#   - A game older than it is refused at "reserve", the step every join from our menus takes: {"op": "outdated",
#     "required", "yours"}. The game (v0.4.0 and newer) shows its update pop-up with Update now and Close.
#   - The server list says the version ("required_version"), so the game can ask before it tries.
#   - Quick Match gives a server only to a game our menu reserved one for, so a game that never asked is not let in.
#   - A game from before the gate says no version and has no pop-up: its server list is one line telling the player to
#     restart the game, which updates itself at the start.
# A release without a download for a platform (the game's updater looks for a file ending in windows-x64.zip or
# linux-x86_64.AppImage) asks nothing of that platform's players: they could not update to it.
VERSION_GATE = {'required': '', 'platforms': None, 'source': ''}  # platforms None: every platform
PLATFORM_FILES = (('windows', 'windows-x64.zip'), ('linux', 'linux-x86_64.AppImage'))


def version_parts(v):
    """'v0.2.0-beta.3' -> ([0, 2, 0], 3); the second is -1 without a suffix, 0 for a suffix without a number (the
    game's VersionParts, bf/src/update_files.cpp). A hotfix is the fourth number: '0.4.5.10' -> ([0, 4, 5, 10], -1)."""
    v = str(v).strip()
    if v[:1] in ('v', 'V'):
        v = v[1:]
    pre = -1
    if '-' in v:
        v, suffix = v.split('-', 1)
        digits = ''
        for c in suffix:
            if c.isdigit():
                digits += c
            elif digits:
                break
        pre = int(digits) if digits else 0
    # A hotfix is a fourth number (14 Nov 2026): 0.4.5 < 0.4.5.1 < 0.4.5.10 < 0.4.6, as the game.
    parts = []
    for piece in v.split('.'):
        digits = ''
        for c in piece.strip():
            if not c.isdigit():
                break
            digits += c
        parts.append(int(digits) if digits else 0)
    return parts, pre


def is_newer(a, b):
    """True when version a is newer than b, as the game's updater decides it (IsNewerVersion): the numbers first, a
    version with a suffix before the same numbers without one, suffixes with numbers counting up."""
    pa, pre_a = version_parts(a)
    pb, pre_b = version_parts(b)
    for i in range(max(len(pa), len(pb))):
        x = pa[i] if i < len(pa) else 0
        y = pb[i] if i < len(pb) else 0
        if x != y:
            return x > y
    if pre_a == pre_b:
        return False
    if pre_a < 0 or pre_b < 0:
        return pre_a < 0
    return pre_a > pre_b


def required_version(platform=''):
    """The version a player's game on `platform` ('windows', 'linux'; '' when it did not say) needs, or ''."""
    need = VERSION_GATE['required']
    platforms = VERSION_GATE['platforms']
    if need and platforms is not None and platform and platform not in platforms:
        return ''
    return need


def outdated(version, platform=''):
    """True when a game of `version` (None or '' when it did not say: one from before the gate) may not join."""
    need = required_version(str(platform or ''))
    return bool(need) and (not version or is_newer(need, str(version)))


# ---- Community servers that have not updated yet (TekRantGaming, 1 Dec 2026: at a release the official servers change
# with the game, but a community host can take minutes, hours or days to install the new server package; a player on
# the new game must not join one until it has, and is pointed to the official Reborn servers instead). Only where this
# backend runs the build check (--check-servers: the official one), whose listed servers' versions are their packages'
# verified ones; a LAN, private or test backend never blocks. Never an official server or a match hosted from a game
# (Custom Match). The list's rows say each server's "version" and, for this player, "needs_update": true; "reserve"
# answers such a server {"op": "server_outdated", "title", "message"} (a game from before this shows the words in its
# notice pop-up). A server newer than the player's game is not refused here: the version gate sends that player to
# update.
SERVER_OUTDATED_TITLE = 'SERVER NOT UPDATED YET'
SERVER_OUTDATED_TEXT = ("This community server has not updated to the new version yet, so you can't join it. Play on "
                        "the official Reborn servers instead.")


def reported_version(m):
    """The version a registration says (the game's own host: "version"; a server package: its build report's), or None
    when it says none (a package from before both)."""
    if 'version' in m:
        return str(m.get('version') or '')
    build = m.get('build')
    if isinstance(build, dict) and 'version' in build:
        return str(build.get('version') or '')
    return None


def server_needs_update(g, yours, platform=''):
    """True when game g is a community server older than the version a player's game of version `yours` plays: that
    version, or the one players need (the newest release) when the player's game is newer still (a test build)."""
    if g.get('TYPE') != 'G' or g.get('official') or not yours:
        return False
    if str(g.get('description', '')).startswith('[player host]'):  # a match hosted from a game (Custom Match)
        return False
    want = str(yours)
    need = required_version(str(platform or ''))
    if need and is_newer(want, need):
        want = need
    have = g.get('server_version', '')
    # A server that says no version (a package from before version.txt) or an empty one cannot be told apart from an
    # old one: out of date.
    return not have or is_newer(want, have)


def read_release(body):
    """A releases feed's answer (GitHub's releases/latest) as (version, platforms with a download)."""
    release = json.loads(body)
    version = str(release.get('tag_name', '')).strip()
    if version[:1] in ('v', 'V'):
        version = version[1:]
    names = [str(a.get('name', '')) for a in release.get('assets', []) if isinstance(a, dict)]
    platforms = {name for name, tail in PLATFORM_FILES if any(n.endswith(tail) for n in names)}
    return version, platforms


def fetch_feed(url):
    import urllib.request
    request = urllib.request.Request(url, headers={'Accept': 'application/vnd.github+json', 'User-Agent': 'bf1943-backend'})
    with urllib.request.urlopen(request, timeout=15) as reply:
        return reply.read(1 << 20)


async def watch_feed(url, every, note):
    """Keeps VERSION_GATE at the feed's newest release. An answer that cannot be read changes nothing (the last
    version known stays; none known yet: no gate), so a feed that is down never locks the players out."""
    while True:
        try:
            body = await asyncio.get_running_loop().run_in_executor(None, fetch_feed, url)
            version, platforms = read_release(body)
            if version and platforms:
                if version != VERSION_GATE['required'] or platforms != VERSION_GATE['platforms']:
                    note('version gate: players need v%s (%s) from %s' % (version, ', '.join(sorted(platforms)), url))
                VERSION_GATE.update(required=version, platforms=platforms, source=url)
            else:
                note('version gate: the feed names no release with a download (%r): unchanged' % version)
        except Exception as e:  # the network, the feed's answer: tried again at the next turn
            note('version gate: no answer from %s (%s: %s): unchanged' % (url, type(e).__name__, e))
        await asyncio.sleep(every)


def update_notice(mode):
    """A server list line for a game from before the gate, which has no update pop-up: its browser shows this."""
    need = VERSION_GATE['required']
    return {'gid': 'update-' + mode, 'name': 'UPDATE NEEDED: RESTART THE GAME', 'address': ['0.0.0.0', 0],
            'map': 'Wake Island', 'players': 0, 'max_players': 0, 'mode': mode, 'official': True, 'next_map': '',
            'maps': [], 'night': False,
            'description': 'This version can no longer join: version %s is out. Close the game and start it again, or '
                           'choose Update on the main menu. It updates itself.' % need}


# ---- Maintenance mode (TekRantGaming, 15 Nov 2026: maintenance periods that players learn about in the game, not only
# on Discord). A file the server manager writes (manager.py maintenance on|off, --maintenance-file here), read again
# when it changes: {"on", "kind", "text" (custom only), "until" (UTC seconds, 0: none), "allow" [addresses]}. While it
# is on, new connections are refused with its text: "reserve" (every join from our menus) answers {"op": "closed",
# "kind", "title", "message"}, Quick Match finds no server, and the list carries the notice (notice_kind, notice_title,
# notice_text, notice_seconds; a game from before it gets one row in place of the servers). Players in a match never
# ask again and are not touched, nor are the servers' registrations, logins and Direct connect's find. The addresses in
# "allow" (admins) are let in. With an end time the mode switches itself off then.
NOTICE_PRESETS = {
    'deploy': ('MAINTENANCE', 'Unable to connect: maintenance period. Check Discord for details and try again in a few '
                              'minutes.'),
    'update': ('UPDATE IN PROGRESS', 'Unable to connect: the servers are being updated to a new version. Check Discord '
                                     'for details and try again in a few minutes.'),
    'restart': ('SERVERS RESTARTING', 'Unable to connect: the servers are restarting. Try again in a few minutes.'),
    'emergency': ('EMERGENCY FIX', 'Unable to connect: the servers are down for an urgent fix. Check Discord for '
                                   'details and try again soon.'),
    'custom': ('MAINTENANCE', ''),
}
NOTICE_TEXT_MAX = 200
NOTICE_CHARS = set('abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 .,:;!?\'()/&+%#@-')
MAINTENANCE = {'file': '', 'mtime': None, 'looked': 0.0, 'state': None, 'note': None}


def notice_text_problem(text):
    """Why a maintenance text cannot be shown to every player, or '' when it can. Characters every game font has, no
    quotes or braces (the games read the replies with a small parser), and never the word "reserved": a game from
    before this takes any answer to "reserve" that holds it as a yes."""
    if not text or len(text) > NOTICE_TEXT_MAX:
        return 'the text must be 1 to %d characters' % NOTICE_TEXT_MAX
    bad = sorted(set(c for c in text if c not in NOTICE_CHARS))
    if bad:
        return 'the text has characters that cannot be shown: %s' % ' '.join(repr(c) for c in bad)
    if 'reserved' in text.lower():
        return 'the text may not hold the word "reserved"'
    return ''


def clean_maintenance(raw):
    """A maintenance file's contents as the backend uses them, or None (off, or a file that does not check)."""
    if not isinstance(raw, dict) or raw.get('on') is not True:
        return None
    kind = str(raw.get('kind', 'deploy'))
    if kind not in NOTICE_PRESETS:
        return None
    title, text = NOTICE_PRESETS[kind]
    if kind == 'custom':
        text = ' '.join(str(raw.get('text', '')).split())
    if notice_text_problem(text):
        return None
    try:
        until = float(raw.get('until') or 0)
    except (TypeError, ValueError):
        until = 0.0
    allow = raw.get('allow', [])
    allow = {str(a)[:45] for a in allow if isinstance(a, str)} if isinstance(allow, list) else set()
    return {'kind': kind, 'title': title, 'text': text, 'until': until, 'allow': allow}


def maintenance_now(address=None):
    """The maintenance notice for a player at `address` now ({'kind', 'title', 'text', 'seconds'}), or None: off, past
    its end time, or the player is one of its allowed addresses. The file is looked at at most once a second."""
    path, now = MAINTENANCE['file'], time.time()
    if path and now - MAINTENANCE['looked'] >= 1.0:
        MAINTENANCE['looked'] = now
        try:
            mtime = os.stat(path).st_mtime
        except OSError:
            mtime = None
        if mtime != MAINTENANCE['mtime']:
            MAINTENANCE['mtime'] = mtime
            try:
                with open(path, encoding='utf-8') as f:
                    MAINTENANCE['state'] = clean_maintenance(json.load(f)) if mtime is not None else None
            except (OSError, ValueError):
                MAINTENANCE['state'] = None
    state = MAINTENANCE['state']
    note = MAINTENANCE['note']
    if state and state['until'] and now >= state['until']:
        state = None
    if note:
        word = ('on (%s%s)' % (state['kind'], ', until %s UTC' % time.strftime('%H:%M', time.gmtime(state['until']))
                               if state['until'] else '') if state else 'off')
        if word != note.get('said'):
            note['said'] = word
            note['say']('maintenance: %s' % word)
    if not state or (address and address in state['allow']):
        return None
    text, seconds = state['text'], 0
    if state['until']:
        seconds = max(1, int(state['until'] - now))
        minutes = (seconds + 59) // 60
        text += ' Expected back in about %d minute%s.' % (minutes, '' if minutes == 1 else 's')
    return {'kind': state['kind'], 'title': state['title'], 'text': text, 'seconds': seconds}


def notice_row(notice):
    """The server list's one row for a game from before maintenance mode (as update_notice): its browser shows it."""
    return {'gid': 'notice-' + notice['kind'], 'name': 'SERVERS CLOSED: ' + notice['title'], 'address': ['0.0.0.0', 0],
            'map': 'Wake Island', 'players': 0, 'max_players': 0, 'mode': 'classic', 'official': True, 'next_map': '',
            'maps': [], 'night': False, 'region': '', 'tick': 60, 'description': notice['text']}


def who_asks(m, address):
    """The key of the player asking with "reserve" or "queue" (RESERVATIONS and the rest)."""
    return (address, bans.clean_id(m.get('id')))


def who_signed_in(table, address, xuid):
    """The key a signed in game's state is under: its player id's, else the one of a game that said no id."""
    who = (address, player_id_of(xuid))
    return who if who in table else (address, '')


def keep(table, who, value, most):
    """table[who] = value, with the newest `most` of that address kept."""
    table.pop(who, None)
    table[who] = value
    for old in [w for w in table if w[0] == who[0]][:-most]:
        del table[old]


def server_full(gid, who, ahead=None):
    """(full, players, arriving, most): whether one more player would go over the server's MAX-PLAYERS. The players
    waiting in its queue take their places first: `ahead` is how many wait before this one (None: every one of them,
    as for a player not in the queue)."""
    g = GAMES.get(gid, {})
    try:
        most = int(g.get('MAX-PLAYERS') or 24)
        players = int(g.get('AP') or 0)
    except (TypeError, ValueError):
        return False, 0, 0, 0
    now = time.time()
    # The picks still on their way: those of their window (JOIN_WINDOW, a queue's ADMIT_WINDOW) whose game has not got
    # the server's address and been counted by the host since (ARRIVED), less the players who arrived since the oldest
    # of them (each pick keeps the player count it was made at), so an arrived player is not counted twice.
    status_at = g.get('status_at', 0)
    pending = []
    for a, (pg, at, ap, window) in PICKS.items():
        if pg != gid or a == who or now - at >= window:
            continue
        got = ARRIVED.get(a)
        if got and got[0] == gid and got[1] >= at and status_at >= got[1] + ARRIVED_COUNTED:
            continue
        pending.append(ap)
    arriving = max(0, len(pending) - max(0, players - min(pending))) if pending else 0
    waiting = len([e for e in queue_line(gid) if (e['address'], e['id']) != who]) if ahead is None else ahead
    return players + arriving + waiting >= most, players, arriving, most


def queue_line(gid):
    """The players waiting for this server, oldest first."""
    return [e for e in QUEUE if e['gid'] == gid]


def queue_sweep(now=None):
    """The places given up: their game stopped asking (QUEUE_TIMEOUT), or their server is gone for good. Returns them
    with the reason."""
    now = now or time.time()
    out = []
    for e in list(QUEUE):
        why = 'its game stopped asking' if now - e['seen'] > QUEUE_TIMEOUT else \
            'the server is gone' if e['gid'] not in GAMES and now - GONE.get(e['gid'], now) > SERVER_GONE_GRACE else ''
        if why:
            QUEUE.remove(e)
            out.append((e, why))
    for gid in [k for k, at in GONE.items() if now - at > 600]:
        del GONE[gid]
    return out


def queue_entry(who):
    return next((e for e in QUEUE if (e['address'], e['id']) == who), None)


def queue_reply(e):
    line = queue_line(e['gid'])
    return {'op': 'queued', 'gid': e['gid'], 'token': e['token'], 'position': line.index(e) + 1, 'total': len(line)}


def let_in(gid, who, players, window=JOIN_WINDOW, renewal=False):
    """A player's reservation of a server: its next Quick Match joins it (and counts on its way meanwhile)."""
    now = time.time()
    if not renewal:
        keep(PICKS, who, (gid, now, players, window), ADDRESS_PICKS)
    keep(RESERVATIONS, who, (gid, now), ADDRESS_RESERVATIONS)


def give_up_own(who):
    """A refused player's reservation and place in a queue. Only their own: others may share the address."""
    RESERVATIONS.pop(who, None)
    mine = queue_entry(who)
    if mine:
        QUEUE.remove(mine)


def forget_old():
    """What the tables keep for players gone a while: a server that runs for weeks keeps no list of every login, every
    browser pick and every name it has seen. Run at each login."""
    now = time.time()
    for name in [n for n, held in NAMES.items() if held[1] is not None and held[1] <= now]:
        del NAMES[name]
    for who in [w for w, (_, at) in RESERVATIONS.items() if now - at > 300]:
        del RESERVATIONS[who]
    for who in [w for w, (_, at, _, _) in PICKS.items() if now - at > 300]:
        del PICKS[who]
    for who in [w for w, (_, at) in ARRIVED.items() if now - at > 300]:
        del ARRIVED[who]
    # A login's key: kept 10 minutes after its FESL connection closed (Theater reads it when the game links).
    for lkey in [k for k, at in Client.closed.items() if now - at > 600]:
        for table in (Client.sessions, Client.user_ids, Client.xuids, Client.addresses, Client.closed):
            table.pop(lkey, None)


def name_holder(name):
    """The player id holding a name now, or None."""
    held = NAMES.get(name.lower())
    if held and (held[1] is None or held[1] > time.time()):
        return held[0]
    NAMES.pop(name.lower(), None)
    return None


def free_name(name, pid, address=None):
    """The player's name, or it with the smallest number nobody else holds: TekRantGaming, TekRantGaming2, TekRantGaming3 (TekRantGaming, 7 Nov 2026:
    two players with the same name in a server). Names are 15 characters at most, as gamertags; a name differing only
    in case counts as the same one. A protected name (an account's) is free only to the player who signed in for it
    from this address."""
    name = name[:15]
    if name_free_for(name, pid, address):
        return name
    owner = team_owner(name)
    if owner and not signed_in_for(team_account(owner), pid, address):
        name = 'Soldier'  # a team name with a number is the team's too (team_owner)
        if name_free_for(name, pid, address):
            return name
    for n in range(2, 1000):
        suffix = str(n)
        candidate = name[:15 - len(suffix)] + suffix
        if name_free_for(candidate, pid, address):
            return candidate
    return name[:9] + str(random.randint(100000, 999999))


# ---- accounts (Protect your name, above)
def protected_by(name):
    """The account whose protected name this is, or None. A team name (any of an
    owner's, team_owner) is always its owner's account."""
    owner = team_owner(name)
    if owner:
        return team_account(owner)
    acct = ACCOUNTS.get(ACCOUNT_NAMES.get(name.lower(), ''))
    if acct and acct.get('name', '').lower() == name.lower():
        return acct
    return None


def signed_in_for(acct, pid, address):
    v = VERIFIED.get(acct['key'])
    return bool(v) and v[0] == pid and v[1] == address and v[2] > time.time()


def name_free_for(name, pid, address=None):
    acct = protected_by(name)
    if acct and not signed_in_for(acct, pid, address):
        return False
    holder = name_holder(name)
    if acct and holder not in (None, pid):
        # The owner signed in (from another PC, say): a 10 minute hold from an earlier name check gives way; a player
        # online under the name now does not (two players with one name break joining, Client.handle).
        return NAMES[name.lower()][1] is not None
    return holder is None or holder == pid


def valid_name(name):
    """A name the game's name page allows: 3 to 15 letters, digits and underscores, and since v0.4.7.4 one trademark
    sign at its end, all within 15 bytes of UTF-8 (bf/src/player_name.h)."""
    if not isinstance(name, str):
        return False
    core = name[:-1] if name.endswith(player_stats.TM) else name
    return (3 <= len(core) <= 15 and len(name.encode('utf-8')) <= 15 and
            all(c.isascii() and (c.isalnum() or c == '_') for c in core))


# ---- team names (TEAM_OWNERS, above)
_LOOKALIKE = str.maketrans({'0': 'o', '1': 'i', 'l': 'i', '|': 'i', '!': 'i', '3': 'e', '4': 'a', '@': 'a', '5': 's',
                            '$': 's', '7': 't', '2': 'z', '6': 'g', '9': 'g', '8': 'b'})
_PREFIXES = ('official', 'real', 'the', 'its', 'iam', 'im', 'mr', 'og', 'ttv', 'yt', 'xx', 'x')
_SUFFIXES = ('official', 'gaming', 'gamers', 'gamer', 'games', 'game', 'team', 'live', 'dev', 'ttv', 'tv', 'yt', 'uk',
             'us', 'hd', 'pro', 'xx', 'x', 'g')


def name_skeleton(text):
    """What a name looks like with case, separators, leetspeak and doubled letters taken out: T3kRantGaminggg and
    tek_rant_gaming are both tekrantgaming; Z4L1AS and Zallias are both zaias (l and i count as one letter)."""
    s = ''.join(c for c in str(text).lower() if c.isalnum() or c in '@$!|').translate(_LOOKALIKE)
    out = []
    for c in s:
        if not out or out[-1] != c:
            out.append(c)
    return ''.join(out)


def _cores(raw):
    """The name (lower case, separators out) with prefixes, suffixes and digits at either end taken off, in every
    order: xXTheZaliusTVXx gives zalius among others. As skeletons."""
    seen, todo = set(), [raw]
    while todo:
        s = todo.pop()
        if not s or s in seen or len(seen) > 64:
            continue
        seen.add(s)
        todo.append(s.strip('0123456789'))
        todo.extend(s[len(p):] for p in _PREFIXES if s.startswith(p))
        todo.extend(s[:-len(q)] for q in _SUFFIXES if s.endswith(q))
    return {name_skeleton(s) for s in seen}


def _edits(a, b, most):
    """The edits (a letter added, dropped, changed, or two side by side swapped) from a to b, or most + 1 when more."""
    if abs(len(a) - len(b)) > most:
        return most + 1
    prev2, prev = None, list(range(len(b) + 1))
    for i in range(1, len(a) + 1):
        cur = [i] + [0] * len(b)
        for j in range(1, len(b) + 1):
            cur[j] = min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] != b[j - 1]))
            if i > 1 and j > 1 and a[i - 1] == b[j - 2] and a[i - 2] == b[j - 1]:
                cur[j] = min(cur[j], prev2[j - 2] + 1)
        if min(cur) > most:
            return most + 1
        prev2, prev = prev, cur
    return prev[-1]


def set_team_names(owners, left_free):
    """The team names in use: TEAM_OWNERS (or --team-names) indexed by skeleton."""
    TEAM.update(owners=[], by_key={}, exact={}, free={name_skeleton(n) for n in left_free}, cache={})
    for o in owners:
        key = str(o['key']).lower()
        if len(key) != 64:
            raise ValueError('a team name owner needs a 64 hex digit key: %s' % o.get('owner'))
        int(key, 16)
        e = {'owner': str(o['owner']), 'key': key,
             'contains': [name_skeleton(s) for s in o.get('contains', [])],
             'typos': [(name_skeleton(s), int(n)) for s, n in o.get('typos', {}).items()],
             'parts': {k: sorted({name_skeleton(w) for w in o['parts'].get(k, [])})
                       for k in ('before', 'middle', 'after')} if o.get('parts') else None}
        TEAM['owners'].append(e)
        TEAM['by_key'][key] = e
        for n in [o['owner']] + list(o.get('names', [])):
            TEAM['exact'].setdefault(name_skeleton(n), e)


def team_owner(name):
    """The team owner (TEAM_OWNERS) whose name this is or looks like, or None."""
    if not isinstance(name, str) or not name:
        return None
    raw = ''.join(c for c in name.lower()[:32] if c.isalnum() or c in '@$!|')
    cache = TEAM['cache']
    if raw in cache:
        return cache[raw]
    if len(cache) > 20000:
        cache.clear()
    cache[raw] = found = _team_owner(raw)
    return found


def _team_owner(raw):
    skel = name_skeleton(raw)
    if not skel or skel in TEAM['free']:
        return None
    if skel in TEAM['exact']:
        return TEAM['exact'][skel]
    for o in TEAM['owners']:
        if any(stem in skel for stem in o['contains']):
            return o
    cores = None
    for o in TEAM['owners']:
        for stem, most in o['typos']:
            if len(skel) < len(stem) - most:
                continue
            if cores is None:
                cores = _cores(raw)
            looks = set(cores)
            if len(stem) >= 8:  # a long name: also with anything around it (MyTekRankGamingFan)
                looks.update(skel[i:i + n] for n in range(len(stem) - most, len(stem) + most + 1)
                             for i in range(0, len(skel) - n + 1))
            # (Same first letter: Alias is not ZALIAS with a letter dropped. A short stem with no letter dropped
            # either: Zalia is a name of its own.)
            shortest = len(stem) - most if len(stem) >= 8 else len(stem)
            if any(c[:1] == stem[:1] and len(c) >= shortest and _edits(c, stem, most) <= most for c in looks):
                return o
    for o in TEAM['owners']:
        if o['parts'] and _in_parts(skel, o['parts']):
            return o
    return None


def _near(text, words):
    '''The fewest edits from text to one of the words (2 when more than one).'''
    return min([_edits(text, w, 1) for w in words] or [2])


def _in_parts(skel, parts):
    '''Whether the name is a "before" word (or none), a "middle" word and an "after" word, a slip in each (team_owner).'''
    middles = parts['middle']
    first = {w[:1] for w in middles} | ({'s', 'x'} if any(w[:1] == 'z' for w in middles) else set())  # S, 5, X for Z
    for j in range(len(skel) - 1, 0, -1):  # where the after word starts
        after = _near(skel[j:], parts['after'])
        if after > 1 or skel[j + 1:] in parts['after']:  # (ThatSaladGuy: the D is Salad's, not a slip of Guy)
            continue
        for i in range(0, j):  # where the middle word starts
            if skel[i] not in first or j - i < min(len(w) for w in middles) - 1:
                continue
            before = 0 if i == 0 and '' in parts['before'] else _near(skel[:i], [w for w in parts['before'] if w])
            middle = _near(skel[i:j], middles)
            if before <= 1 and middle <= (1 if i else 0) and before + middle + after <= 2:
                return True
    return False


def team_account(owner):
    """The owner's account, made the first time (it never expires)."""
    acct = ACCOUNTS.get(owner['key'])
    if acct is None:
        now = int(time.time())
        acct = ACCOUNTS[owner['key']] = {'key': owner['key'], 'name': owner['owner'], 'created': now, 'seen': now,
                                         'progress': {}}
        accounts_changed()
    return acct


def keep_team_names():
    """At the start: each owner has an account under one of their names, and no other account keeps a team name (one
    protected before the names were kept for the team loses it)."""
    for o in TEAM['owners']:
        acct = team_account(o)
        if team_owner(acct.get('name', '')) is not o:
            acct['name'] = o['owner']
            accounts_changed()
        ACCOUNT_NAMES[acct['name'].lower()] = o['key']
    for key, acct in ACCOUNTS.items():
        owner = team_owner(acct.get('name', ''))
        if owner and owner['key'] != key:
            if ACCOUNT_NAMES.get(acct['name'].lower()) == key:
                del ACCOUNT_NAMES[acct['name'].lower()]
            acct['name'] = ''
            accounts_changed()


set_team_names(TEAM_OWNERS, TEAM_NAMES_LEFT_FREE)


def accounts_changed():
    ACCOUNTS_DIRTY[0] = True


def save_accounts():
    if not ACCOUNTS_FILE or not ACCOUNTS_DIRTY[0]:
        return
    ACCOUNTS_DIRTY[0] = False
    try:
        with open(ACCOUNTS_FILE + '.tmp', 'w', encoding='utf-8') as f:
            json.dump({'version': 1, 'accounts': list(ACCOUNTS.values())}, f)
        os.replace(ACCOUNTS_FILE + '.tmp', ACCOUNTS_FILE)
    except OSError:
        ACCOUNTS_DIRTY[0] = True


def load_accounts(path):
    try:
        data = json.load(open(path, encoding='utf-8'))
    except (OSError, ValueError):
        return 0
    for a in data.get('accounts', []) if isinstance(data, dict) else []:
        try:
            key = str(a['key'])
            if len(key) != 64:
                continue
            int(key, 16)
        except (KeyError, TypeError, ValueError):
            continue
        ACCOUNTS[key] = a
        if a.get('name'):
            other = ACCOUNTS.get(ACCOUNT_NAMES.get(a['name'].lower(), ''))
            if not other or other.get('seen', 0) < a.get('seen', 0):
                ACCOUNT_NAMES[a['name'].lower()] = key
    return len(ACCOUNTS)


async def keep_accounts_saved(every):
    while True:
        await asyncio.sleep(every)
        save_accounts()


async def keep_stats_saved(every):
    """The website's totals (--stats), written when they changed: a backend stopped hard loses at most this long."""
    while True:
        await asyncio.sleep(every)
        STATS.save()


def challenge(address):
    """A one time nonce for a signed request; at most 120 a minute for one address."""
    now = time.time()
    times = [t for t in CHALLENGES_BY_IP.get(address, []) if now - t < 60]
    if len(times) >= 120:
        CHALLENGES_BY_IP[address] = times
        return ''
    times.append(now)
    CHALLENGES_BY_IP[address] = times
    if len(CHALLENGES) > 5000:
        for n in [n for n, t in CHALLENGES.items() if now - t > 90]:
            del CHALLENGES[n]
        for a in [a for a, ts in CHALLENGES_BY_IP.items() if not ts or now - ts[-1] > 60]:
            del CHALLENGES_BY_IP[a]
    nonce = os.urandom(16).hex()
    CHALLENGES[nonce] = now
    return nonce


def check_signed(m, op):
    """The signed request's key and fields after "op|nonce|", or None: a signature by that key over the text, on a
    challenge this backend gave in the last 90 seconds and never used before."""
    import ed25519
    key, sig, text = m.get('key'), m.get('sig'), m.get('signed')
    if not (isinstance(key, str) and isinstance(sig, str) and isinstance(text, str)) or len(text) > 8192:
        return None
    parts = text.split('|')
    if len(parts) < 2 or parts[0] != op:
        return None
    given = CHALLENGES.pop(parts[1], None)
    if given is None or time.time() - given > 90:
        return None
    try:
        public, signature = bytes.fromhex(key), bytes.fromhex(sig)
    except ValueError:
        return None
    if len(public) != 32 or not ed25519.verify(public, text.encode('utf-8'), signature):
        return None
    return key.lower(), parts[2:]


def parse_progress(fields):
    """A signed stats_put's fields: name, score, seconds, captures, stats ("Label=events,points;..."), achievements
    ("1,7,..."). None when any is not as the game sends it."""
    if len(fields) != 6:
        return None
    name, score, seconds, captures, stats_text, ach_text = fields
    try:
        score, seconds, captures = int(score), int(seconds), int(captures)
    except ValueError:
        return None
    if not (0 <= seconds < 10 ** 10 and 0 <= captures < 10 ** 9 and abs(score) < 10 ** 12):
        return None
    stats = {}
    for item in stats_text.split(';') if stats_text else []:
        label, _, value = item.partition('=')
        events, _, points = value.partition(',')
        if (not 1 <= len(label) <= 48 or not all(c.isascii() and (c.isalnum() or c == '_') for c in label)
                or not events.isdigit() or len(events) > 9 or not points.lstrip('-').isdigit() or len(points) > 13):
            return None
        stats[label] = '%d,%d' % (int(events), int(points))
    if len(stats) > 128:
        return None
    achievements = []
    for item in ach_text.split(',') if ach_text else []:
        if not item.isdigit() or not 0 < int(item) <= 0xFFFFFFFF:
            return None
        achievements.append(int(item))
    if len(achievements) > 256:
        return None
    return {'name': name, 'score': score, 'seconds': seconds, 'captures': captures, 'stats': stats,
            'achievements': sorted(set(achievements))}


def progress_text(p):
    """The account's achievements for the game: score|seconds|captures|stats|achievements, as games since 0.4.7 read it. The
    first four are always empty: what a game counted by itself counts nowhere since 0.4.8.13 (careers.py keeps the careers),
    and an older game must not take old totals back."""
    return '0|0|0||%s' % ','.join(str(a) for a in p.get('achievements', []))


def merge_progress(acct, got):
    """The achievements a game sent, joined with the account's."""
    p = acct.setdefault('progress', {})
    p['achievements'] = sorted(set(p.get('achievements', [])) | set(got['achievements']))
    return p


GAMES = {}  # GID -> game fields: --game (a dedicated server started with --server), later Theater CGAM
# Game wide stats (owner type 11). global_kills unlocks Coral Sea at 1,000,000 (Arcadia's notes). pm_minplayers
# is read with it: 0.0 hangs the game's main thread right after the reply (run qm3), so it is left empty.
STAT_DEFAULTS = {'global_kills': os.environ.get('BF_GLOBAL_KILLS', '0.0'), 'pm_minplayers': os.environ.get('BF_PM_MINPLAYERS', '')}
REQUEST, RESPONSE = 0xC0000000, 0x80000000


def from_wire(text_):
    """A text field the game sent as UTF-8 bytes (read as Latin-1 by parse_payload) as the text it is: a soldier name's
    trademark sign (since v0.4.7.4). Anything that is not UTF-8 stays as it was read."""
    try:
        return text_.encode('latin-1').decode('utf-8')
    except UnicodeError:
        return text_


def wire(text_):
    """Text as the game's bytes: a character Latin-1 has as its one byte (what parse_payload read), any other (a
    soldier name's trademark sign) as UTF-8, as the game holds it."""
    try:
        return text_.encode('latin-1')
    except UnicodeEncodeError:
        return b''.join(c.encode('latin-1') if ord(c) < 256 else c.encode('utf-8') for c in text_)


def parse_payload(data):
    out = {}
    for line in data.rstrip(b'\0').decode('latin-1').split('\n'):
        if '=' in line:
            k, v = line.split('=', 1)
            if len(v) >= 2 and v[0] == '"' and v[-1] == '"':
                v = v[1:-1]
            out[k] = v
    return out


def build(kind, transmission, packet_id, fields):
    lines = ['%s=%s' % (k, '"%s"' % v if ' ' in str(v) else v) for k, v in fields.items()]
    body = wire('\n'.join(lines) + '\0')
    return kind.encode() + struct.pack('>II', (transmission & 0xFF000000) | (packet_id & 0xFFFFFF), HEADER + len(body)) + body


class Client:
    """One FESL connection."""
    ids = itertools.count(11)  # user ids; distinct from PIDs and LIDs, so logs show which is which
    sessions = {}  # lkey -> persona name, for Theater's USER
    user_ids = {}  # lkey -> user id
    xuids = {}  # lkey -> the console's XUID (decimal, from NuXBL360Login)
    addresses = {}  # lkey -> the address it logged in from (moderation: asker checks a "reserve"'s id against it)
    closed = {}  # lkey -> when its FESL connection closed (forget_old drops its entries 10 minutes later)
    online = set()  # the personas of the FESL connections open now (a name is free again when its player leaves)
    name_grace = 60  # seconds a player's name stays theirs after their connection closes (a reconnect keeps it)
    pnow_ids = itertools.count(1)

    def __init__(self, reader, writer, args, log):
        self.reader, self.writer, self.args, self.log = reader, writer, args, log
        self.peer = '%s:%d' % writer.get_extra_info('peername')[:2]
        self.user_id = next(Client.ids)
        self.persona = None
        self.holds_name = False
        self.lkey = None
        self.multi_id, self.multi_data, self.multi_b64 = None, b'', 0

    def note(self, text):
        line = '%s %s %s' % (time.strftime('%H:%M:%S'), self.peer, text)
        print(line, flush=True)
        self.log.write(line + '\n')
        self.log.flush()

    async def send(self, kind, transmission, packet_id, fields):
        self.note('<- %s %08X id %d %s' % (kind, transmission, packet_id, fields))
        packet = build(kind, transmission, packet_id, fields)
        if len(packet) <= MULTI_LIMIT:
            self.writer.write(packet)
        else:
            # Multi part: each part carries a base64 chunk of the payload ("=" written as %3d), the total base64
            # size and the decoded payload size.
            payload = packet[HEADER:]
            chunks = [base64.b64encode(payload[i:i + MULTI_CHUNK]).decode().replace('=', '%3d')
                      for i in range(0, len(payload), MULTI_CHUNK)]
            total = sum(len(c) for c in chunks)
            for c in chunks:
                self.writer.write(build(kind, MULTI[0], packet_id, {'data': c, 'size': total,
                                                                    'decodedSize': len(payload)}))
            self.note('   (sent as %d parts)' % len(chunks))
        await self.writer.drain()

    # Keepalive: the client sends none of its own and drops a connection that stays silent for 4 minutes (TekRantGaming, kicked
    # 4:00 after joining every time: "BF GM conn err -206", "TheaterConn broken", then a goodbye; run kick2). EA's
    # servers pinged it: FESL with an fsys Ping request, Theater with a PING.
    KEEPALIVE_SECONDS = 30

    async def keepalive(self):
        await self.send('fsys', REQUEST, 0, {'TXN': 'Ping'})

    async def keep_alive(self):
        try:
            while True:
                await asyncio.sleep(self.KEEPALIVE_SECONDS)
                await self.keepalive()
                await self.writer.drain()
        except (ConnectionError, asyncio.CancelledError):
            pass

    async def run(self):
        self.note('connected')
        pinger = asyncio.get_running_loop().create_task(self.keep_alive())
        try:
            while True:
                head = await self.reader.readexactly(HEADER)
                kind = head[:4].decode('latin-1')
                word, length = struct.unpack('>II', head[4:])
                if length > MAX_PACKET:
                    self.note('closed (a packet of %d bytes)' % length)
                    break
                body = await self.reader.readexactly(length - HEADER) if length > HEADER else b''
                transmission, packet_id = word & 0xFF000000, word & 0xFFFFFF
                fields = parse_payload(body)
                if transmission in MULTI:
                    part = fields.get('data', '').replace('%3d', '=')
                    if self.multi_id != packet_id:
                        self.multi_id, self.multi_data, self.multi_b64 = packet_id, bytearray(), 0
                    self.multi_data += base64.b64decode(part)
                    self.multi_b64 += len(part)
                    if len(self.multi_data) > MAX_MULTI:
                        self.note('closed (a multi part request over %d bytes)' % MAX_MULTI)
                        break
                    if self.multi_b64 < int(fields.get('size', '0')):
                        continue
                    self.multi_id = None
                    fields = parse_payload(bytes(self.multi_data))
                self.note('-> %s %08X id %d %s' % (kind, transmission, packet_id, fields))
                await self.handle(kind, transmission, packet_id, fields)
        except (asyncio.IncompleteReadError, ConnectionError) as e:
            self.note('closed (%s)' % type(e).__name__)
        finally:
            pinger.cancel()
            self.writer.close()
            if self.lkey:
                Client.closed[self.lkey] = time.time()
            if self.holds_name:
                Client.online.discard(self.persona)
                held = NAMES.get(self.persona.lower())
                if held and held[1] is None:
                    NAMES[self.persona.lower()] = (held[0], time.time() + Client.name_grace)

    async def handle(self, kind, transmission, packet_id, f):
        txn = f.get('TXN', '')
        key = '%s/%s' % (kind, txn)
        if key == 'fsys/Hello':
            now = datetime.datetime.now(datetime.timezone.utc).strftime('%b-%d-%Y %H:%M:%S UTC')
            # Where Theater is, for this player (LAN only mode: the address it reached us on, own_address).
            theater = (own_address(self.writer, self.args.theater_host) if getattr(self.args, 'lan', False)
                       else self.args.theater_host)
            await self.send('fsys', RESPONSE, packet_id, {
                'domainPartition.domain': f.get('sku', 'xenon'),
                'messengerIp': theater,
                'messengerPort': 0,
                'domainPartition.subDomain': f.get('clientString', 'beach').split('-')[0].upper(),
                'TXN': 'Hello',
                'activityTimeoutSecs': 0,
                'curTime': now,
                'theaterIp': theater,
                'theaterPort': self.args.theater_port,
            })
            await self.send('fsys', REQUEST, 0, {'TXN': 'MemCheck', 'memcheck.[]': 0, 'type': 0,
                                                 'salt': random.randint(100000000, 999999999)})
        elif key in ('fsys/MemCheck', 'fsys/Ping'):
            pass
        elif key == 'fsys/Goodbye':
            await self.send(kind, RESPONSE, packet_id, {'TXN': txn})
            self.writer.close()
        elif key == 'acct/NuXBL360Login':
            # The menu opens its "Connecting" dialog through a queued command but hears "connected" directly; an
            # instant login reply closes the dialog before it opens and it then stays up. Real EA servers took
            # seconds, so wait a little (docs/01-online-flow.md).
            await asyncio.sleep(self.args.login_delay)
            self.persona = from_wire(f.get('gamertag') or f.get('name') or '') or 'Player%d' % self.user_id
            # Personas must differ: a host finds a joiner's user by name (sub_82507450), and two consoles with the
            # same gamertag (both "User" in our runs) made the host link the joiner under its own id (run duo10).
            # Only the players online now count: a player who left (or whose game closed) gets their name back.
            # A renamed player can't join a dedicated server (their game finds itself in the roster by its own
            # gamertag: an access violation at stage 5, TekRantGaming 6 Nov, run hetzner-rename2), so each game now has its
            # own name (bf_player_name, bf\src\live_layers.cpp) and this is the last resort.
            # The player id: the XUID's low word (the game's player_id, bf\src\game_menu.cpp). Our games ask the
            # registry for a free name before they log in ({"op": "name"}), so this rename is the last resort.
            try:
                pid = int(f.get('xuid', '0')) & 0xFFFFFFFF
            except ValueError:
                pid = 0
            if not pid:
                pid = 0x80000000 | self.user_id
            # A protected name (an account's) logs in only from the player id and address that signed in for it.
            address = self.writer.get_extra_info('peername')[0]
            if not name_free_for(self.persona, pid, address):
                renamed = free_name(self.persona, pid, address)
                if renamed == self.persona:
                    renamed = '%s%d' % ('Soldier' if team_owner(self.persona) else self.persona[:12], self.user_id)
                self.note('the name %s is in use: this player is renamed %s' % (self.persona, renamed))
                self.persona = renamed
            NAMES[self.persona.lower()] = (pid, None)
            Client.online.add(self.persona)
            self.holds_name = True
            lkey = 'BF1943LKEY%08d' % self.user_id
            forget_old()
            self.lkey = lkey
            Client.sessions[lkey] = self.persona
            Client.user_ids[lkey] = self.user_id
            Client.xuids[lkey] = f.get('xuid', '0')
            Client.addresses[lkey] = address
            seen(self.persona, player_id_of(f.get('xuid', '0')), address,
                 account_of(player_id_of(f.get('xuid', '0')), address))
            await self.send(kind, RESPONSE, packet_id, {
                'TXN': txn, 'lkey': lkey, 'userId': self.user_id, 'personaName': self.persona,
            })
        elif key == 'fsys/GetPingSites':
            await self.send(kind, RESPONSE, packet_id, {'TXN': txn, 'pingSite.[]': 0, 'minPingSitesToPing': 0})
        elif key == 'asso/GetAssociations':
            await self.send(kind, RESPONSE, packet_id, {
                'TXN': txn, 'domainPartition.domain': f.get('domainPartition.domain', 'xenon'),
                'domainPartition.subDomain': f.get('domainPartition.subDomain', 'BEACH'),
                'owner.id': self.user_id, 'owner.type': 1, 'type': f.get('type', ''),
                'owner.name': self.persona or 'Player', 'maxListSize': 100, 'members.[]': 0,
            })
        elif key == 'acct/GetTelemetryToken':
            # "host,port,locale," then an opaque part; nothing listens there, telemetry stays off.
            token = base64.b64encode(b'127.0.0.1,9946,enUS,bf1943-no-telemetry').decode()
            await self.send(kind, RESPONSE, packet_id, {'TXN': txn, 'filters': '', 'enabled': '', 'disabled': '',
                                                        'telemetryToken': token})
        elif key == 'rank/GetStats':
            count = min(int(f.get('keys.[]', '0') or 0), MAX_STAT_KEYS)
            # The player's own career for the game's medal screens (no owner: its own; owner type 11: the whole game's).
            career = {}
            if CAREERS and not f.get('owner'):
                at = self.peer.split(':')[0]
                career = careers('get_stats', careers('key_of', player_id_of(Client.xuids.get(self.lkey, '0')), at) or '') or {}
            out = {'TXN': txn, 'stats.[]': count}
            for i in range(count):
                stat = f.get('keys.%d' % i, '')
                out['stats.%d.key' % i] = stat
                out['stats.%d.value' % i] = STAT_DEFAULTS[stat] if stat in STAT_DEFAULTS else '%.1f' % career.get(stat, 0.0)
            await self.send(kind, RESPONSE, packet_id, out)
        elif key == 'pnow/Start':
            # Play now (Quick Match): the session id first, then the result. resultType is one of NOMATCH,
            # NOSERVER, JOIN, LIST, CREATE, CREATE_PROXY (the client's strings at 0x8202CE4C). The client asks with
            # sessionType findServer, and after NOSERVER again with resetServer: then CREATE makes it host a
            # public game itself (Theater CGAM), which the next player's findServer joins.
            session_id = next(Client.pnow_ids)
            partition = f.get('partition.partition', '/xenon/BEACH')
            session = f.get('players.0.props.{sessionType}', 'findServer')
            await self.send(kind, RESPONSE, packet_id, {'TXN': 'Start', 'id.id': session_id, 'id.partition': partition})
            status = {'TXN': 'Status', 'id.id': session_id, 'id.partition': partition, 'sessionState': 'COMPLETE'}
            # An unlisted server (a private match, Direct connect only) never takes a Quick Match the player did not
            # pick in our menu (its reservation below still joins it).
            games = [g for g in GAMES.values()
                     if (g.get('TYPE') != 'P' or self.args.list_private) and g.get('listed', True)]
            # A server picked in our menu's server browser (Registry "reserve"): this player's own, by its sign in.
            address = self.peer.split(':')[0]
            xuid = Client.xuids.get(self.lkey, '0')
            reserved = RESERVATIONS.get(who_signed_in(RESERVATIONS, address, xuid))
            gated = False
            if maintenance_now(address):
                # Maintenance mode: no server for a new connection, and no hosting either.
                games, gated = [], True
                self.note('Quick Match during maintenance: no server')
            elif reserved and time.time() - reserved[1] < 300 and reserved[0] in GAMES:
                games = [GAMES[reserved[0]]]
            elif VERSION_GATE['required']:
                # The version gate: every join from our menus reserves first, and "reserve" is where a game's version
                # is checked. A game that did not reserve (one from before the gate, pressing the game's own Quick
                # Match) gets no server, and is not asked to host one.
                games, gated = [], True
                self.note('Quick Match without a reservation: no server (players need v%s)' % VERSION_GATE['required'])
            else:
                # No reservation and no gate (a LAN or community backend): the full servers are left out (see PICKS).
                who = (address, player_id_of(xuid))
                full = [g for g in games if server_full(g['GID'], who)[0]]
                if full:
                    games = [g for g in games if g not in full]
                    self.note('Quick Match: %d full server(s) left out' % len(full))
                if games:
                    keep(PICKS, who, (games[0]['GID'], time.time(), int(games[0].get('AP') or 0), JOIN_WINDOW),
                         ADDRESS_PICKS)
            if games:
                status.update({'props.{}': 3, 'props.{resultType}': 'JOIN', 'props.{avgFit}': '1.0',
                               'props.{games}.[]': len(games)})
                for i, g in enumerate(games):
                    status['props.{games}.%d.gid' % i] = g['GID']
                    status['props.{games}.%d.lid' % i] = g['LID']
            elif session == 'resetServer' and not self.args.no_create and not gated:
                # The game's attributes (sub_824F3F78 reads props.{attrib}.N.name/value: "version", then U-*
                # attributes) from what the player asked for: filter-X values and pref-X values with their
                # prefToGame-X names.
                pre = 'players.0.props.{'
                attrib = [('version', f.get(pre + 'filter-version}', ''))]
                for k, v in f.items():
                    if k.startswith(pre + 'filterToGame-') and v.startswith('U-'):
                        attrib.append((v, f.get(pre + 'filter-' + k[len(pre + 'filterToGame-'):], '')))
                    elif k.startswith(pre + 'prefToGame-'):
                        attrib.append((v, f.get(pre + 'pref-' + k[len(pre + 'prefToGame-'):], '')))
                status.update({'props.{}': 4, 'props.{resultType}': 'CREATE',
                               'props.{maxGameSize}': f.get(pre + 'poolMaxPlayers}', '24'),
                               'props.{resetTag}': 'bf1943-%d' % session_id, 'props.{attrib}.[]': len(attrib)})
                for i, (name, value) in enumerate(attrib):
                    status['props.{attrib}.%d.name' % i] = name
                    status['props.{attrib}.%d.value' % i] = value
            else:
                status.update({'props.{}': 1, 'props.{resultType}': 'NOSERVER'})
            await self.send(kind, RESPONSE, packet_id, status)
        else:
            self.note('unknown transaction %s, answering with its TXN only' % key)
            await self.send(kind, RESPONSE, packet_id, {'TXN': txn})


class TheaterClient(Client):
    """One Theater connection.

    Games: --game servers (dedicated, not connected to Theater) and games a client hosts (Create Private Match:
    CGAM with RESERVE-HOST=1, then the host enters its own game with EGAM). Entering a hosted game: Theater asks
    the host (EGRQ), the host answers (EGRS, ALLOWED), and the joiner gets the host's address and Xbox secure
    address (EGEG: XNADDR, XNKID session id, XNKEY key). The field names are the ones the client reads (its tables
    at 0x8202543C to 0x8202589C).
    """
    gids = itertools.count(1)
    pids = itertools.count(7)

    async def keepalive(self):
        await self.send('PING', 0, 0, {'TID': '0'})

    def __init__(self, *a):
        super().__init__(*a)
        self.name, self.uid, self.xuid, self.xnaddr = 'Player', 0, '0', ''
        self.joins = {}  # PID -> (joiner, game) waiting for this host's EGRS

    async def handle(self, kind, transmission, packet_id, f):
        tid = f.get('TID', '')
        if kind == 'CONN':
            await self.send('CONN', 0, 0, {'TIME': int(time.time()), 'TID': tid, 'activityTimeoutSecs': 0,
                                           'PROT': f.get('PROT', '2')})
        elif kind == 'USER':
            lkey = f.get('LKEY', '')
            self.name, self.uid = Client.sessions.get(lkey, 'Player'), Client.user_ids.get(lkey, 0)
            self.xuid = Client.xuids.get(lkey, '0')
            await self.send('USER', 0, 0, {'NAME': self.name, 'TID': tid})
        elif kind == 'PING':
            pass
        elif kind == 'CGAM':
            gid = str(next(TheaterClient.gids) + 100)
            g = {'GID': gid, 'LID': '5', 'I': self.peer.split(':')[0], 'P': int(f.get('PORT', '1000')),
                 'INT-IP': f.get('INT-IP', ''), 'INT-PORT': f.get('INT-PORT', f.get('PORT', '1000')),
                 'HU': self.uid, 'HN': self.name, 'N': f.get('NAME', self.name), 'TYPE': f.get('TYPE', 'P'),
                 'JOIN': f.get('JOIN', 'O'), 'MAX-PLAYERS': f.get('MAX-PLAYERS', '16'), 'AP': 0,
                 'UGID': f.get('UGID') or 'NOGUID', 'SECRET': f.get('SECRET') or 'NOSECRET',
                 'B-version': f.get('B-version', ''), 'host': self,
                 'XNKID': base64.b64encode(os.urandom(8)).decode(), 'XNKEY': base64.b64encode(os.urandom(16)).decode()}
            for k, v in f.items():
                if k.startswith('B-') and k not in g:
                    g[k] = v
            GAMES[gid] = g
            await self.send('CGAM', 0, 0, {'TID': tid, 'LID': g['LID'], 'GID': gid, 'MAX-PLAYERS': g['MAX-PLAYERS'],
                                           'EKEY': self.args.ekey, 'UGID': g['UGID'], 'JOIN': g['JOIN'],
                                           'SECRET': g['SECRET'], 'J': g['JOIN']})
        elif kind == 'GDAT':
            g = GAMES.get(f.get('GID', ''))
            await self.send('GDAT', 0, 0, dict(public(for_player(g, self.writer, self.args)), TID=tid) if g
                            else {'TID': tid})
        elif kind == 'EGAM':
            g = GAMES.get(f.get('GID', ''))
            await self.send('EGAM', 0, 0, {'TID': tid, 'LID': f.get('LID', ''), 'GID': f.get('GID', '')})
            if not g:
                return
            # Moderation (join_refusal): a banned player gets no address. Our menus asked at "reserve" first and showed
            # the pop-up; this is for a game that did not.
            address = self.peer.split(':')[0]
            pid = player_id_of(self.xuid)
            account = account_of(pid, address) if pid else ''
            refused = join_refusal(g, [(self.name, pid, account)], address)
            if refused:
                self.note('EGAM refused: %s (%s) is %s' % (self.name, pid or 'no id', 'banned on the Reborn network' if
                                                          refused[3] else 'in game %s\'s ban list (%s)' % (
                                                              g['GID'], refused[4].get('id', ''))))
                tell_refused(g, refused[2], refused[3], refused[4])
                return
            if pid:
                JOINS.setdefault(g['GID'], {})[pid] = (self.name, address, account, time.time())
                seen(self.name, pid, address, account, g.get('N', ''))
            STATS.joined(self.xuid)  # the website's player counts (server/stats.py)
            # in the host's count soon (server_full)
            keep(ARRIVED, who_signed_in(PICKS, address, self.xuid), (g['GID'], time.time()), ADDRESS_RESERVATIONS)
            self.xnaddr = f.get('R-XNADDR', '')
            pid = next(TheaterClient.pids)
            # One ticket per join: the joiner shows the one from EGEG to the host, which compares it with the one
            # from EGRQ and drops the player when they differ (sub_824BDDF0).
            ticket = '0x%x' % random.getrandbits(31)
            host = g.get('host')
            if host is self:
                g['XNADDR'] = self.xnaddr
            if host:
                # Ask the host, also when the host enters its own game (it adds players to its list from EGRQ;
                # without that its PENT reply finds no player). EGEG goes to the joiner when the host allows it.
                host.joins[str(pid)] = (self, g, ticket)
                await host.send('EGRQ', 0, 0, {
                    # The host reads NAME, UID, PID, TICKET, PORT, R-XNADDR, XUID, R-U-*, R-XUID, R-UID,
                    # R-USER, GROUP.[], R-GROUPID, PTYPE (sub_824D8580).
                    'XUID': self.xuid, 'R-XUID': self.xuid, 'R-USER': self.name,
                    'R-NAME': self.name, 'R-UID': self.uid, 'R-U-accid': self.uid, 'R-XNADDR': self.xnaddr,
                    'R-INT-IP': f.get('R-INT-IP', self.peer.split(':')[0]), 'R-INT-PORT': f.get('PORT', '1000'),
                    'NAME': self.name, 'UID': self.uid, 'PID': pid, 'TICKET': ticket,
                    'IP': self.peer.split(':')[0], 'PORT': f.get('PORT', '1000'), 'PTYPE': f.get('PTYPE', 'P'),
                    'XNADDR': self.xnaddr, 'LID': g['LID'], 'GID': g['GID']})
            else:
                # A --game or --dedicated server: not connected to Theater, the address goes out at once. Our
                # GameManager host for a --dedicated server learns the player first; the client's hello names
                # the ticket.
                if g.get('gmhost'):
                    g['gmhost'].expect(ticket, pid, self.name, self.xuid, self.xnaddr, account)
                    key = CAREERS and (account or careers('key_of', player_id_of(self.xuid), address))
                    career = careers('career', key, self.name, pid, career_kind(g)) if key and isinstance(g['gmhost'], RemoteHost) else None
                    if career:
                        g['gmhost'].career(career)
                await self.send_egeg(g, pid, ticket)
        elif kind in ('PENT', 'PLVT'):
            # Player entered (or left) the host's game; the host looks the player up by the PID in the reply
            # (without it, sub_824B6CD0 writes through a null player).
            await self.send(kind, 0, 0, {'TID': tid, 'PID': f.get('PID', ''), 'LID': f.get('LID', ''),
                                         'GID': f.get('GID', '')})
        elif kind == 'EGRS':
            # The host's EGRS is a request: without the reply (sub_824BDD70 handles it) the host never starts its
            # link to the joiner, and the joiner's tunnel packets find no tunnel there.
            await self.send('EGRS', 0, 0, {'TID': tid, 'LID': f.get('LID', ''), 'GID': f.get('GID', ''),
                                           'PID': f.get('PID', '')})
            joiner, g, ticket = self.joins.pop(f.get('PID', ''), (None, None, None))
            if joiner and f.get('ALLOWED', '1') == '1':
                await joiner.send_egeg(g, f.get('PID', '0'), ticket)
            elif joiner:
                self.note('host refused PID %s: %s' % (f.get('PID'), f.get('REASON', '')))
        elif transmission == 0:
            pass  # not a request (UGAM, the host's game updates): no reply, or the client logs an unknown txn
        else:
            self.note('unknown Theater command %s, answering with its TID only' % kind)
            await self.send(kind, 0, 0, {'TID': tid})

    async def send_egeg(self, g, pid, ticket):
        g = for_player(g, self.writer, self.args)  # LAN only mode: the server's address this player can reach
        out = {'PL': 'xenon', 'TICKET': ticket, 'PID': pid, 'HUID': g['HU'],
               'I': g['I'], 'P': g['P'], 'INT-IP': g.get('INT-IP') or g['I'], 'INT-PORT': g.get('INT-PORT', g['P']),
               'EKEY': self.args.ekey, 'UGID': g['UGID'], 'LID': g['LID'], 'GID': g['GID']}
        for k in ('XNADDR', 'XNKID', 'XNKEY'):
            if g.get(k):
                out[k] = g[k]
        await self.send('EGEG', 0, 0, out)


class RemoteHost:
    """A registered server's GameManager host, reached over its registry connection."""

    def __init__(self, writer):
        self.writer = writer

    def expect(self, ticket, pid, name, xuid, xnaddr_b64, account=''):
        m = {'op': 'join', 'ticket': ticket, 'pid': int(pid), 'name': name, 'xuid': str(xuid), 'xnaddr': xnaddr_b64}
        if account:
            m['account'] = account  # the player's Protect your name key (public): its host's ban list matches it too
        self.writer.write((json.dumps(m) + '\n').encode())


    def career(self, m):
        """The joining player's career for the server's game (career_desk.py)."""
        self.writer.write((json.dumps(m) + '\n').encode())


def note_identity(key, pid, address, name, protected):
    if CAREERS:
        careers('signed_in', key, pid, address, name, protected)


def kind_of(g, preset):
    """The set a server counts for: "classic" for an untouched Classic server playing the original's mode, else "reborn".
    preset: plasma.world_preset's word for it at its registration. Once not Classic it stays so while registered.
    A match hosted from the game says itself whether its host changed anything (gm_host.cpp, "original_match"): listed as
    customised in any case, for its clock is always on."""
    if 'original_match' in g:
        if g['original_match'] is not True or g.get('night') or g.get('daybreak') or g.get('event') or g.get('christmas') \
                or g.get('match_mode', 'conquest') != 'conquest':
            return 'reborn'
        return 'classic'
    if preset != 'classic' or g.get('custom_world') or g.get('night') or g.get('daybreak') or g.get('event') \
            or g.get('christmas') or g.get('match_mode', 'conquest') != 'conquest':
        return 'reborn'
    return 'classic'


def career_kind(g):
    """The set a server counts for now, Classic or Reborn: Classic only while it is one, untouched."""
    if g.get('counts_as') != 'reborn':
        g['counts_as'] = kind_of(g, g.get('preset', ''))
    return g['counts_as']


def tell_kind(g):
    """A LAN backend's word to a server of its own, which has a link to the main backend (careers.cpp OwnLinkThread) and waits
    for this first: at once, when it changes, and every minute (its game may have started again)."""
    kind, now = career_kind(g), time.monotonic()
    if isinstance(g.get('gmhost'), RemoteHost) and (g.get('kind_told') != kind or now - g.get('kind_told_at', 0) > 60):
        g['kind_told'], g['kind_told_at'] = kind, now
        g['gmhost'].career({'op': 'career_kind', 'kind': kind})


def career_refused(g):
    """Why a server's counts are not taken, or '': its host is blocked. Any other server counts, listed or not (TekRantGaming,
    22 Dec 2026: "Players playing on any server must have their stats recorded. As long as that server is connected to our
    backend"); what one of them made up is taken back with careers_admin.py forget."""
    why = g.get('hidden_why', '')
    return why if 'blocked' in why else ''


def key_of_name(name):
    acct = protected_by(name)
    return acct['key'] if acct else None


def signed_host_key(m, name, digest):
    """A registration's host key when its signature checks (over this name and digest), else ''."""
    import ed25519
    h = m.get('host')
    if not isinstance(h, dict):
        return ''
    key, text, sig = str(h.get('key', '')), str(h.get('text', '')), str(h.get('sig', ''))
    parts = text.split('|')
    if len(text) > 512 or len(parts) < 4 or parts[0] != 'bf1943-register' or parts[2] != digest or \
            '|'.join(parts[3:]) != name:
        return ''
    try:
        public, signature = bytes.fromhex(key), bytes.fromhex(sig)
    except ValueError:
        return ''
    if len(public) != 32 or not ed25519.verify(public, text.encode('utf-8'), signature):
        return ''
    return key.lower()


class ServerCheck:
    """Which community servers the server list shows (TekRantGaming, 16 Nov 2026: a community server listed through our
    backend ran a modified build with bots; "go with option B": a server that is not an official build is hidden).
    On with --check-servers (the official backend); LAN and private backends list every server as before.

    A server registering (gmhost.py) says its package's version, platform and build digest (gmhost.build_report) and
    signs that with its host key (gmhost.host_proof). It is listed only when the digest is the official one for that
    version and platform: the manifests in the --check-servers folder (tools/build_manifest.py, one per release
    package). Anything else (an older package with no report, a changed file, an unknown version, a blocked host) is
    registered but not listed: Direct connect only, never in the list or Quick Match. Official servers (official.key)
    are not checked.

    --blocked-file: {"keys": [host keys], "addresses": [IP addresses], "names": [lower case parts of a name],
    "digests": [build digests]}, read again when it changes; a blocked server is taken off the list within a minute,
    even one listed before."""

    def __init__(self, folder, blocked_file, note):
        self.folder, self.blocked_file, self.note = folder, blocked_file, note
        self.seen, self.official, self.blocked = None, {}, {}
        self.blocked_stamp = None

    def reload(self):
        """The manifests and the block list again when a file of theirs changed."""
        try:
            names = sorted(n for n in os.listdir(self.folder) if n.endswith('.json'))
        except OSError:
            names = []
        stamps = {}
        for n in names:
            try:
                stamps[n] = os.path.getmtime(os.path.join(self.folder, n))
            except OSError:
                pass
        if stamps != self.seen:
            official = {}
            for n in stamps:
                try:
                    with open(os.path.join(self.folder, n), encoding='utf-8') as f:
                        m = json.load(f)
                    files = {str(k): str(v) for k, v in m['files'].items()}
                    # Hotfix 0.4.8.2: every manifest of a version and platform counts (a set, no longer the last one
                    # read): the Linux archive and the Linux server AppImage are both 'linux' (before, the AppImage's
                    # was overwritten and its servers hidden), and a package updated by an older manager keeps the old
                    # SDK's files (its own manifest, tools/build_manifest.py --leftovers).
                    official.setdefault((str(m['version']), str(m['platform'])), set()).add(gmhost.build_digest(files))
                except (OSError, ValueError, KeyError, TypeError, AttributeError) as e:
                    self.note('server check: manifest %s not read (%s)' % (n, e))
            self.seen, self.official = stamps, official
            self.note('server check: official builds %s' % (', '.join('%s %s' % k for k in sorted(official)) or 'none'))
        try:
            stamp = os.path.getmtime(self.blocked_file) if self.blocked_file else None
        except OSError:
            stamp = None
        if stamp != self.blocked_stamp:
            blocked = {}
            if stamp is not None:
                try:
                    with open(self.blocked_file, encoding='utf-8') as f:
                        raw = json.load(f)
                    for k in ('keys', 'addresses', 'names', 'digests'):
                        blocked[k] = [str(x).strip().lower() for x in raw.get(k, []) if str(x).strip()]
                except (OSError, ValueError, AttributeError) as e:
                    self.note('server check: block list not read (%s): the last one stays' % e)
                    self.blocked_stamp = stamp
                    return
            self.blocked_stamp, self.blocked = stamp, blocked
            self.note('server check: block list %s' % (', '.join('%d %s' % (len(v), k) for k, v in blocked.items())
                                                       or 'empty'))

    def host_key(self, m, name, digest):
        return signed_host_key(m, name, digest)

    def block_reason(self, name, address, key, digest):
        b = self.blocked
        if key and key in b.get('keys', []):
            return 'its host is blocked'
        if address and address.lower() in b.get('addresses', []):
            return 'its address is blocked'
        if any(part in name.lower() for part in b.get('names', [])):
            return 'its name is blocked'
        if digest and digest in b.get('digests', []):
            return 'its build is blocked'
        return ''

    def verdict(self, m, name, raw_name, address):
        """(why it is hidden, or '' when it may be listed; its host key). raw_name: the name as the host signed it."""
        self.reload()
        build = m.get('build') if isinstance(m.get('build'), dict) else {}
        digest = str(build.get('digest', '')).lower()
        key = self.host_key(m, raw_name, digest) if digest else ''
        blocked = self.block_reason(name, address, key, digest)
        if blocked:
            return blocked, key
        if not build:
            return 'an older server package with no build check', key
        version, platform = str(build.get('version', ''))[:24], str(build.get('platform', ''))[:16]
        want = self.official.get((version, platform))
        if want is None:
            return 'version %s (%s) is not an official server package' % (version, platform), key
        if digest not in want:
            return 'its files are not those of the official %s package' % version, key
        if not key:
            return 'no valid host key', key
        return '', key

    async def watch(self, every=60):
        """Takes a server that became blocked (the block list changed) off the list."""
        while True:
            await asyncio.sleep(every)
            try:
                self.reload()
                for gid, g in list(GAMES.items()):
                    if g.get('TYPE') != 'G' or g.get('official') or not g.get('listed', True):
                        continue
                    why = self.block_reason(g.get('N', ''), g.get('from', ''), g.get('host_key', ''),
                                            g.get('build_digest', ''))
                    if why:
                        g['listed'], g['hidden'] = False, why
                        self.note('server check: game %s "%s" taken off the list: %s' % (gid, g.get('N', ''), why))
            except Exception as e:  # never let the watch end
                self.note('server check: %r' % e)


class Promoted:
    """Community servers TekRantGaming shows with the official ones (16 Nov 2026: "promote some community servers at my
    leisure to become official, or at least show in the official. And at any time I can revoke that, and they can just
    simply go back to showing on the community tab"). Known by their host key (gmhost.host_proof, checked at their
    registration): an address or a name can be faked or change, the key cannot without the host's own key file. Every
    server of that host is promoted.

    --promoted-file: {"servers": [{"key": host key (64 hex), "note": "what it is", "since": "UTC time"}]}, written by
    the manager (manager.py promote, demote), read again when it changes (looked at every few seconds). A promoted
    server still has to pass the build check: one that is hidden or blocked is never listed, promoted or not. A
    promoted server is listed with "official": true (every game puts it on the Reborn tab) and "promoted": true (a game
    since v0.4.7 marks it PROMOTED, never as run by TRG Studios); inside the backend it stays a community server: its
    players' stats do not count, and the official network broadcasts do not go to it. Since 1 Dec 2026 (0.4.8.6) a
    promoted server is listed so only while it runs Classic untouched or Reborn Operations (world_preset,
    Registry.refresh_promoted; since 6 Dec 2026 Reborn Operations however it is set up): an older package that cannot
    say its world is listed as a normal community server, its host still in the list."""

    def __init__(self, path, note):
        self.path, self.note = path, note
        self.keys, self.stamp, self.looked = {}, None, 0.0

    def reload(self, force=False):
        now = time.monotonic()
        if not force and now - self.looked < 5:
            return
        self.looked = now
        try:
            stamp = os.path.getmtime(self.path)
        except OSError:
            stamp = None
        if stamp == self.stamp:
            return
        keys = {}
        if stamp is not None:
            try:
                with open(self.path, encoding='utf-8') as f:
                    raw = json.load(f)
                for e in raw.get('servers', []):
                    k = str(e.get('key', '')).strip().lower() if isinstance(e, dict) else ''
                    if len(k) == 64 and all(c in '0123456789abcdef' for c in k):
                        keys[k] = str(e.get('note', ''))[:80]
            except (OSError, ValueError, AttributeError) as err:
                self.note('promoted servers: %s not read (%s): the last list stays' % (self.path, err))
                self.stamp = stamp
                return
        self.stamp, self.keys = stamp, keys
        self.note('promoted servers: %d host%s%s' % (len(keys), '' if len(keys) == 1 else 's',
                                                     ' (%s)' % ', '.join(k[:16] for k in keys) if keys else ''))

    def has(self, key):
        return bool(key) and key in self.keys


class Pinned:
    """Servers TekRantGaming pins to the top of every game's server browser, in a group of their own (18 Dec 2026: "for
    things like events or community nights ... usually ... only for a couple of hours or a couple of days, and it's
    quite useful for visibility reasons"). Official or community, any listed server.

    --pinned-file: {"servers": [{"key": host key (64 hex, '' for a host without one), "addr": its address, "port": its
    port, "name": its name when pinned, "note": a line the players see on it, "since": UTC time, "until": UTC epoch
    seconds (0: until unpinned)}]}, written by the manager (manager.py pin, unpin, pinned), read again when it changes
    (looked at every few seconds). A server is known by its host key and port, or with no host key by its address and
    port: a name can be copied by anyone. A pin past its "until" is over by itself (Registry.refresh_pinned). A pinned
    server still has to pass the build check, and in the game the player's filters: the pin only lifts it to the top."""

    def __init__(self, path, note):
        self.path, self.note = path, note
        self.rows, self.stamp, self.looked = [], None, 0.0

    def reload(self, force=False):
        now = time.monotonic()
        if not force and now - self.looked < 5:
            return
        self.looked = now
        try:
            stamp = os.path.getmtime(self.path)
        except OSError:
            stamp = None
        if stamp == self.stamp:
            return
        rows = []
        if stamp is not None:
            try:
                with open(self.path, encoding='utf-8') as f:
                    raw = json.load(f)
                for e in raw.get('servers', []):
                    if not isinstance(e, dict):
                        continue
                    k = str(e.get('key', '')).strip().lower()
                    if k and not (len(k) == 64 and all(c in '0123456789abcdef' for c in k)):
                        continue
                    port, addr = int(e.get('port', 0) or 0), str(e.get('addr', '')).strip()
                    if not port or not (k or addr):
                        continue
                    rows.append({'key': k, 'addr': addr, 'port': port, 'name': str(e.get('name', ''))[:64],
                                 'note': ' '.join(str(e.get('note', '')).split())[:60],
                                 'until': max(0, int(float(e.get('until', 0) or 0)))})
            except (OSError, ValueError, AttributeError, TypeError) as err:
                self.note('pinned servers: %s not read (%s): the last list stays' % (self.path, err))
                self.stamp = stamp
                return
        self.stamp, self.rows = stamp, rows
        self.note('pinned servers: %d%s' % (len(rows), ' (%s)' % ', '.join(r['name'] or str(r['port']) for r in rows)
                                            if rows else ''))

    def find(self, g, now=None):
        """The pin on game g now (its row), or None: none, or its time is over."""
        now = time.time() if now is None else now
        key, port = g.get('host_key', ''), int(g.get('P', 0) or 0)
        for r in self.rows:
            if r['port'] != port or (r['until'] and now >= r['until']):
                continue
            if (r['key'] and r['key'] == key) or (not r['key'] and r['addr'] in (g.get('from', ''), g.get('I', ''))):
                return r
        return None


class BotData:
    """The shared bot data (botdata.py; TekRantGaming, 26 Nov 2026: the official servers only, live; community servers
    get it with each release). The official servers' hand-offs come in over their registry links in parts
    (gmhost.py BotShare: a file zlib-compressed, base64, at most CHUNK characters a line) and are kept for the merge;
    the merge runs in its own process every --bot-data-every seconds when something came in (so this loop never waits
    on it), and a new set goes to every official server over the same links (they check its signature)."""

    CHUNK = 48000         # base64 characters in a line: well under a reader's 64 KiB line limit
    MOST_PARTS = 900      # a hand-off's parts: about 32 MB of base64
    MOST_OPEN = 64        # hand-offs coming in at a time
    BIGGEST = 64 << 20    # a hand-off, uncompressed

    def __init__(self, root, key_file, every, note):
        self.root, self.key_file, self.every, self.note = root, key_file, every, note
        os.makedirs(root, exist_ok=True)
        self.parts = {}       # (gid, id) -> {'name', 'parts', 'got': {i: text}, 'at'}
        self.version = self.latest()
        self.lines = None     # (version, the encoded lines of its set), made once a version
        self.sending = set()  # gids a set is going to now
        note('bot data: %s, set %d' % (root, self.version))

    def latest(self):
        try:
            with open(os.path.join(self.root, 'out', 'latest.txt'), encoding='utf-8') as f:
                return int(f.read().strip() or 0)
        except (OSError, ValueError):
            return 0

    def put(self, gid, server, m):
        """One part of a hand-off; the acknowledgement when it is whole (or refused), else None."""
        import zlib
        import botdata
        ident = str(m.get('id', ''))[:32]

        def refuse(why):
            return {'op': 'bot_data_ack', 'id': ident, 'ok': False, 'why': why}
        try:
            name, part, parts, data = str(m.get('name', ''))[:80], int(m.get('part')), int(m.get('parts')), m.get('data')
        except (TypeError, ValueError):
            return refuse('a part that cannot be read')
        if len(ident) < 8 or any(c not in '0123456789abcdef' for c in ident) or not 0 <= part < parts <= self.MOST_PARTS \
                or not isinstance(data, str) or len(data) > self.CHUNK + 16:
            return refuse('a part that cannot be read')
        now = time.time()
        for k in [k for k, e in self.parts.items() if now - e['at'] > 600]:
            del self.parts[k]
        key = (gid, ident)
        e = self.parts.get(key)
        if e is None:
            if len(self.parts) >= self.MOST_OPEN:
                return refuse('too many hand-offs coming in')
            e = self.parts[key] = {'name': name, 'parts': parts, 'got': {}, 'at': now}
        if e['name'] != name or e['parts'] != parts:
            del self.parts[key]
            return refuse('parts of two hand-offs')
        e['got'][part] = data
        e['at'] = now
        if len(e['got']) < parts:
            return None
        del self.parts[key]
        try:
            packed = base64.b64decode(''.join(e['got'][i] for i in range(parts)), validate=True)
            z = zlib.decompressobj()
            raw = z.decompress(packed, self.BIGGEST)
            if z.unconsumed_tail or not z.eof:
                return refuse('a hand-off that is too big or cut short')
        except (ValueError, zlib.error):
            return refuse('a hand-off that cannot be unpacked')
        why = botdata.ingest(self.root, server, name, raw)
        self.note('bot data: game %s handed in %s (%d KB)%s' % (gid, name, len(raw) // 1024,
                                                                ': refused, %s' % why if why else ''))
        return {'op': 'bot_data_ack', 'id': ident, 'ok': not why, 'why': why}

    async def run(self):
        while True:
            await asyncio.sleep(self.every)
            try:
                await self.merge()
            except Exception as e:  # never the backend's end
                self.note('bot data: the merge failed (%r)' % e)

    async def merge(self):
        if not os.path.exists(os.path.join(self.root, 'in', '.changed')):
            return
        args = [sys.executable, '-I', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'botdata.py'), 'merge',
                '--root', self.root, '--key-file', self.key_file,
                # the package's shipped set (bin/data/bots): totals that start empty start from it (botdata.py _seed)
                '--seed', os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'bin', 'data', 'bots')]
        proc = await asyncio.create_subprocess_exec(*args, stdout=asyncio.subprocess.PIPE,
                                                    stderr=asyncio.subprocess.STDOUT)
        out, _ = await proc.communicate()
        for line in out.decode('utf-8', 'replace').splitlines()[-12:]:
            self.note('bot data: %s' % line)
        v = self.latest()
        if v > self.version:
            self.version, self.lines = v, None
            for g in list(GAMES.values()):
                if g.get('official'):
                    self.offer(g)

    def encoded(self):
        """The newest set as the lines that send it: its manifest and signature, then each file in parts."""
        import zlib
        if self.lines and self.lines[0] == self.version:
            return self.lines[1]
        d = os.path.join(self.root, 'out', str(self.version))
        with open(os.path.join(d, 'manifest.json'), encoding='utf-8') as f:
            manifest = f.read()
        with open(os.path.join(d, 'manifest.sig'), encoding='utf-8') as f:
            sig = f.read().strip()
        lines = [{'op': 'bot_data', 'version': self.version, 'manifest': manifest, 'sig': sig}]
        for name in sorted(json.loads(manifest)['files']):
            with open(os.path.join(d, name), 'rb') as f:
                b64 = base64.b64encode(zlib.compress(f.read(), 6)).decode()
            parts = max(1, -(-len(b64) // self.CHUNK))
            for i in range(parts):
                lines.append({'op': 'bot_data_file', 'version': self.version, 'name': name, 'part': i, 'parts': parts,
                              'data': b64[i * self.CHUNK:(i + 1) * self.CHUNK]})
        lines = [(json.dumps(x) + '\n').encode() for x in lines]
        self.lines = (self.version, lines)
        return lines

    def offer(self, g):
        if self.version <= 0 or self.version <= int(g.get('bot_data_have') or 0) or g['GID'] in self.sending:
            return
        if not isinstance(g.get('gmhost'), RemoteHost):
            return
        asyncio.get_running_loop().create_task(self.send(g))

    async def send(self, g):
        gid, version = g['GID'], self.version
        self.sending.add(gid)
        try:
            lines = self.encoded()
            writer = g['gmhost'].writer
            for line in lines:
                writer.write(line)
                await writer.drain()
            g['bot_data_have'] = version
            self.note('bot data: set %d sent to game %s (%d KB)' % (version, gid, sum(len(x) for x in lines) // 1024))
        except (OSError, ValueError, RuntimeError, KeyError) as e:
            self.note('bot data: set %d not sent to game %s (%r)' % (version, gid, e))
        finally:
            self.sending.discard(gid)


class Registry:
    """Dedicated servers register here (server/gmhost.py run by the server package) and stay listed while their
    connection lasts. One JSON object per line:
      server:  {"op": "register", "name", "port", "map", "max_players", "mode", "description", "maps", "listed",
                "official"?, "address"?, "night"?, "daybreak"?, "region"?, "tick"?, "version"?}
               region: where the server is, one of the game's region codes (bf/src/regions.h: "gb", "us-east"...);
               the browser shows its name and flag. tick: the server's simulation rate in Hz (30 today)
               mode: "classic" or "modern", the movement and aiming the server plays (default classic)
               night: true for a Night Ops server (its maps drawn at night in players' games; default false)
               daybreak: true for a Daybreak server (each round from sunrise, a storm building; default false)
               event: "reborn_ops" for Reborn Operations (Night Ops and Daybreak rounds dealt by its rotation), with
               "times" (["night", "dawn"] or one of them); night / daybreak then say the round now running, and its
               "status" keeps them, with "next_time", up to date
               custom_world, day_night, weather_system (1 Dec 2026): the server's world is customised (the host's own
               time of day and weather) or Classic (the original game's, locked); see world_is_custom. A customised
               server is listed as Reborn Operations ("event" "reborn_ops", "custom_world" true), never as Classic;
               a "status" with custom_world true makes it one from then on (a Custom Match's host changing its world)
               christmas (15 Dec 2026): the server runs the Christmas event now (gmhost.py christmas_listed, from its
               events.json); its "status" says it again each time. Listed as "christmas" true (the game's Christmas
               Event card, never Reborn Operations) for an official server only while COMMUNITY_EVENTS is off
               event_tag (18 Dec 2026): "event" or "community", the owner's tag (manager.py tag, gmhost.py
               --event-tag); listed as "event_tag", a chip in the game's browser (0.4.8.12 on; an older game skips it)
               the address: the one the registration came from (a loopback one: this backend's --theater-host);
               "address" [host, port] only from older packages and tests (SERVERS-PLAN.md section 6)
               listed false: not in the list, joined by Direct connect ("find") only
               official: {"stamp", "nonce", "mac"} from the official key (gmhost.official_code); checked against
               --official-key-file, else refused
               "resume" {"uid", "pid", "pids"}?: a host whose link to the backend dropped asks to keep its user id
               (its tunnel's id) and player id; pids: its players' ids (resume below)
      backend: {"op": "registered", "gid", "uid", "pid", "official", "listed", "address"}
      backend: {"op": "reachable", "ok", "address", "local"} after a UDP probe of the server's port; for a server on
               this backend's own machine ("local"), ok is null when it answers: a probe from here never passes
               the machine's incoming firewall, so whether players outside reach it cannot be told from here
      backend: {"op": "refused", "why"}                     an official code that does not check
      server:  {"op": "status", "players", "bots", "map", "next_map"}   every few seconds (bots: 21 Nov 2026)
      backend: {"op": "join", "ticket", "pid", "name", "xuid", "xnaddr"}   before the joiner gets EGEG
      anyone:  {"op": "list"} -> {"op": "servers", "servers": [...]}   for a server browser (listed servers only)
               with the version gate (VERSION_GATE): "required_version" too, and for a game that says no "version"
               (one from before the gate) the servers are one line telling the player to restart the game
      anyone:  {"op": "find", "address", "port"} -> {"op": "found", "server"|null}   Direct connect
      anyone:  {"op": "stats"} -> {"op": "stats", "players", "players_month", "month", "hours", "since"}   the
               website's totals (server/stats.py; its feed asks): counts only
      player:  {"op": "reserve", "gid", "id"?, "version"?, "platform"?} -> {"op": "reserved"}  the player's next
               Quick Match joins that game ("id": the player id, believed only where it signed in: asker)
               with the version gate a game older than the newest release (or one that says no version) gets
               {"op": "outdated", "required", "yours"} and no reservation
               a v0.4.0 or newer game says its "version" and "platform" ("windows", "linux") in list, find and reserve
               a full server (or one with players waiting): {"op": "full", "title", "message"}; with "queue": 1
               (v0.4.7.4) a place in its queue instead (QUEUE): {"op": "queued", "gid", "token", "position", "total"}
      player:  {"op": "queue", "gid", "token", "id"?} -> {"op": "queued", ...} | {"op": "reserved", "gid"} (its turn:
               as after reserve) | {"op": "queue_lost"} (no such place: reserve again) | {"op": "gone"|"closed", "title",
               "message"}   every few seconds while it waits; a place not asked for in QUEUE_TIMEOUT is given up
      player:  {"op": "queue_leave", "token"} -> {"op": "queue_left"}   the queue pop-up's Close
      player:  {"op": "tag", "name", "id", "tag"} -> {"op": "tag", "ok", "tag", "why"?, "text"?, "dev"?}  the
               player's clan tag (put_tag): "" for none; why "not_yours" (the name is not held for this player),
               "length", "chars", "reserved", "profanity", "with_name" (text_filter.py), with the player's words
      player:  {"op": "tags", "gid"?, "names"?, "me"?} -> {"op": "tags", "tags": {name: tag}}  the clan tags of a
               server's players and of the names asked about (tags_reply); scoreboard, players and leaderboard rows
               carry "tag" too
      player:  {"op": "name", "name", "id"} -> {"op": "name", "name"}  before logging in: the player's name, or it
               with a number when another player has it (free_name); held for that player id for 10 minutes, and
               while they are online. "protected_by_other": true when the name is another player's protected name
    Protect your name (accounts, above): "key" (the account's public key, hex), "signed" (the text signed: the op, a
    nonce from "challenge", then the fields, joined by "|") and "sig" (its Ed25519 signature, hex):
      player:  {"op": "challenge"} -> {"op": "challenge", "nonce"}   one use, within 90 seconds
      player:  {"op": "claim", signed "claim|nonce|name|player id"} -> {"op": "claim", "ok", "name"|"why"}  protect
               a name (or move the account to a new one): why "taken" (another account's), "in_use" (another player
               plays under it now), "too_many" (5 new names an hour from one address), "bad"
      player:  {"op": "name", signed "name|nonce|name|player id"} -> {"op": "name", "name", "protected": true,
               "progress"}  the name check of a player with an account: their name, held for them
      player:  {"op": "recover", signed "recover|nonce"} -> {"op": "recover", "ok", "name", "progress"}  a recovery
               code typed on a new PC: the account's name and progress
      player:  {"op": "stats_put", signed "stats_put|nonce|name|score|seconds|captures|Label=events,points;...|1,7"}
               -> {"op": "stats_put", "ok"}  the account's achievements; its totals count nowhere (careers.py)
    Careers, Classic and Reborn (career_desk.py says every message; only with --careers, the main backend):
      server:  career_put, career_voucher            backend to a server: career, career_ok
      player:  career_board, career_card, and signed: career_me, career_look, career_claim, career_report
      anyone:  {"op": "leaderboard"} -> the Classic board, for a game from before 0.4.8.13
      anyone:  {"op": "achievement_share"} -> {"op": "achievement_share", "players", "have": {id: count}}
    """
    ids = itertools.count(1)

    @staticmethod
    def resume(asked, address, m):
        """(uid, pid) for a host that asks to keep its ids, or None (17 Nov 2026: gmhost.py keeps its players through
        a lost link to the backend, which needs the same tunnel id, a hash of its user id, and the same player id). A
        user id no listed game has, ids in the ranges this backend gives, and its counters moved past them and the
        players' ids named, so nobody is given them again (a backend that restarted counts from the start). A game
        that still holds the user id from the same address and port is this server's own old registration, whose
        link died without this side seeing it (nothing times out here): it is let go."""
        if not isinstance(asked, dict):
            return None
        try:
            uid, pid = int(asked.get('uid')), int(asked.get('pid'))
            pids = [int(x) for x in asked.get('pids') or []][:MOST_PLAYERS]
        except (TypeError, ValueError):
            return None
        top = 10 ** 7
        if not 901 <= uid < top or not 7 <= pid < top or any(not 7 <= x < top for x in pids):
            return None
        try:
            port = int(m['address'][1]) if 'address' in m else int(m.get('port', 18300))
        except (TypeError, ValueError, IndexError, KeyError):
            return None
        for gid, g in list(GAMES.items()):
            if g.get('HU') != uid:
                continue
            if g.get('from') != address or int(g.get('P', 0)) != port:
                return None
            GAMES.pop(gid, None)  # its connection's own end still notes it gone
            try:
                g['gmhost'].writer.close()
            except Exception:  # a connection already gone
                pass
        Registry.ids = itertools.count(max(next(Registry.ids), uid - 900 + 1))
        TheaterClient.pids = itertools.count(max([next(TheaterClient.pids), pid + 1] + [x + 1 for x in pids]))
        return uid, pid

    def __init__(self, log, args=None):
        self.log = log
        self.public = getattr(args, 'theater_host', '127.0.0.1') if args else '127.0.0.1'
        self.args = args
        self.key = None
        if args and getattr(args, 'official_key_file', ''):
            self.key = gmhost.read_key(args.official_key_file)
        self.used = {}  # official codes taken (nonce -> time)
        # The build check (ServerCheck): the official backend lists only official builds' community servers.
        self.check = ServerCheck(args.check_servers, getattr(args, 'blocked_file', ''), self.note) \
            if args and getattr(args, 'check_servers', '') else None
        # Promoted community servers (Promoted) and network broadcasts (gmhost.sign_network): both need official.key.
        self.promoted = Promoted(args.promoted_file, self.note) if args and getattr(args, 'promoted_file', '') else None
        # Servers pinned to the top of the browser for an event or a community night (Pinned; manager.py pin).
        self.pinned = Pinned(args.pinned_file, self.note) if args and getattr(args, 'pinned_file', '') else None
        # A trusted host's servers listed as normal ones while customised, by (host key, address, port): a return to a
        # preset is said in the log as trusted again (refresh_promoted).
        self.trust_paused = {}
        trusted = gmhost.trusted_broadcast_keys(self.key) if self.key else []
        self.network = gmhost.NetworkCheck(trusted)
        self.admin = gmhost.NetworkCheck(trusted, per_minute=30)
        # The shared bot data (botdata.py, --bot-data): only with official.key, which signs the merged set.
        self.bot_data = None
        if args and getattr(args, 'bot_data', '') and self.key:
            self.bot_data = BotData(args.bot_data, args.official_key_file, max(30.0, args.bot_data_every), self.note)

    def refresh_promoted(self):
        """Each listed community server's promotion, from the promoted list as it is now (said in the log when it
        changes). A trusted host's server is listed as trusted while it runs Classic untouched or Reborn Operations, any
        way its owner sets it up (world_preset; TekRantGaming, 1 Dec 2026, Reborn Operations opened up 6 Dec): an older
        package that cannot say its world is a normal community server with its approval kept, and once it can (a new registration: its host restarts with the new settings) it is
        trusted again with nothing for us to do. The host is told each change ("trust"), so its manager can show it."""
        if not self.promoted:
            return
        self.promoted.reload()
        for gid, g in list(GAMES.items()):
            if g.get('TYPE') != 'G':
                continue
            approved = bool(not g.get('official') and g.get('listed', True) and not g.get('hidden')
                            and self.promoted.has(g.get('host_key', '')))
            now = approved and bool(g.get('preset'))
            paused = approved and not now
            spot = (g.get('host_key', ''), g.get('from', ''), int(g.get('P', 0)))
            if now != bool(g.get('promoted')):
                g['promoted'] = now
                if now and spot in self.trust_paused:
                    self.trust_paused.pop(spot, None)
                    self.note('game %s "%s" trusted again: runs %s, listed with the Reborn servers as a '
                              'Trusted Community Server (host %s)' % (gid, g.get('N', ''),
                                                                      PRESET_NAMES.get(g.get('preset'), '?'),
                                                                      g.get('host_key', '')[:16]))
                elif now:
                    self.note('game %s "%s" promoted: listed with the Reborn servers (host %s, runs %s)' % (
                        gid, g.get('N', ''), g.get('host_key', '')[:16], PRESET_NAMES.get(g.get('preset'), '?')))
                else:
                    self.note('game %s "%s" no longer promoted: back with the community servers' % (gid, g.get('N', '')))
            if paused != bool(g.get('trust_paused')):
                g['trust_paused'] = paused
                if paused:
                    self.trust_paused[spot] = time.time()
                    self.note("game %s \"%s\" is a trusted host's (host %s), but %s: listed as a normal community "
                              'server until it can show it runs Classic or Reborn Operations (its approval stays)' % (gid, g.get('N', ''), g.get('host_key', '')[:16],
                                          g.get('preset_why') or 'it runs neither Classic nor Reborn Operations'))
            said = (approved, now, g.get('preset_why', '') if paused else '')
            if said != g.get('trust_said', (False, False, '')):
                g['trust_said'] = said
                host = g.get('gmhost')
                if isinstance(host, RemoteHost):
                    try:
                        host.writer.write((json.dumps({'op': 'trust', 'approved': approved, 'trusted': now,
                                                       'preset': g.get('preset', ''), 'why': said[2]}) + '\n').encode())
                    except (ConnectionError, RuntimeError, OSError):
                        pass
        if len(self.trust_paused) > 512:  # servers that never came back: the oldest go
            for spot in sorted(self.trust_paused, key=self.trust_paused.get)[:len(self.trust_paused) - 512]:
                self.trust_paused.pop(spot, None)

    def relay(self, m, peer):
        """A network broadcast from the official manager (gmhost.sign_network): checked, then passed to every
        server registered here that it is for, over the server's own registry connection."""
        why, b = self.network.broadcast(m)
        if why:
            self.note('%s network broadcast refused: %s' % (peer, why))
            return {'op': 'network_broadcast', 'ok': False, 'why': why}
        line = (json.dumps({'op': 'network_broadcast', 'signed': m['signed'], 'sig': m['sig']}) + '\n').encode()
        sent = {'official': 0, 'community': 0}
        for g in list(GAMES.values()):
            host = g.get('gmhost')
            if g.get('TYPE') != 'G' or not isinstance(host, RemoteHost):
                continue
            if b['scope'] == 'official' and not g.get('official'):
                continue
            try:
                host.writer.write(line)
            except (ConnectionError, RuntimeError, OSError):
                continue
            sent['official' if g.get('official') else 'community'] += 1
        self.note('network broadcast %s (%s, to %s): %d official and %d community servers: %s' % (
            b['id'], b['kind'], b['scope'], sent['official'], sent['community'], b['text']))
        return {'op': 'network_broadcast', 'ok': True, 'id': b['id'], 'sent': sent}

    def refresh_pinned(self):
        """Each server's pin (Pinned), from the pinned list as it is now and the clock: said in the log when it
        changes, a pin's end too."""
        if not self.pinned:
            return
        self.pinned.reload()
        now = time.time()
        for gid, g in list(GAMES.items()):
            if g.get('TYPE') != 'G':
                continue
            r = self.pinned.find(g, now)
            if bool(r) != bool(g.get('pinned')):
                if r:
                    self.note('game %s "%s" pinned at the top of the browser%s%s' % (
                        gid, g.get('N', ''), ': ' + r['note'] if r['note'] else '',
                        time.strftime(' until %Y-%m-%d %H:%M UTC', time.gmtime(r['until'])) if r['until'] else ''))
                else:
                    self.note('game %s "%s" no longer pinned' % (gid, g.get('N', '')))
            g['pinned'] = bool(r)
            g['pin_note'] = r['note'] if r else ''
            g['pin_until'] = r['until'] if r else 0

    def servers(self):
        """Every server registered now, official and community, as the manager's pin picks one (manager.py pin)."""
        self.refresh_promoted()
        self.refresh_pinned()
        rows = []
        for g in GAMES.values():
            if g.get('TYPE') != 'G':
                continue
            rows.append({'gid': g['GID'], 'name': g.get('N', ''), 'host_key': g.get('host_key', ''),
                         'from': g.get('from', ''), 'address': g.get('I', ''), 'port': g.get('P', 0),
                         'official': bool(g.get('official')), 'promoted': bool(g.get('promoted')),
                         'listed': bool(g.get('listed', True)), 'hidden': g.get('hidden', ''),
                         'players': g.get('AP', 0), 'max_players': g.get('MAX-PLAYERS', 0),
                         'pinned': bool(g.get('pinned')), 'pin_note': g.get('pin_note', ''),
                         'pin_until': g.get('pin_until', 0)})
        rows.sort(key=lambda r: (not r['official'], r['name'].lower()))
        return rows

    def needs_update(self, g, m):
        """Whether the player asking (list, find, reserve: m says its game's "version" and "platform") may not join
        game g, a community server that has not updated yet (server_needs_update): only on a backend with the build
        check, never on a LAN, private or test one."""
        return bool(self.check) and server_needs_update(g, str(m.get('version', ''))[:24], str(m.get('platform', ''))[:16])

    def hosts(self):
        """The community servers registered now, with their host keys (only for the official manager)."""
        self.refresh_promoted()
        rows = []
        for g in GAMES.values():
            if g.get('TYPE') != 'G' or g.get('official') or not isinstance(g.get('gmhost'), RemoteHost):
                continue
            rows.append({'gid': g['GID'], 'name': g.get('N', ''), 'host_key': g.get('host_key', ''),
                         'from': g.get('from', ''), 'port': g.get('P', 0), 'version': g.get('server_version', ''),
                         'players': g.get('AP', 0), 'bots': g.get('bots', 0),
                         'max_players': g.get('MAX-PLAYERS', 0), 'listed': bool(g.get('listed', True)), 'hidden': g.get('hidden', ''),
                         'promoted': bool(g.get('promoted')),
                         'promoted_key': bool(self.promoted and self.promoted.has(g.get('host_key', ''))),
                         'preset': g.get('preset', ''), 'trust_paused': bool(g.get('trust_paused')),
                         'preset_why': g.get('preset_why', ''),
                         'region': g.get('region', '')})
        rows.sort(key=lambda r: (r['host_key'] or '~', r['name'].lower()))
        return rows

    def official(self, code, name):
        """An official code that checks: made with the official key, within two minutes, never seen before."""
        import hmac
        if not self.key or not isinstance(code, dict):
            return False
        try:
            stamp, nonce = int(code['stamp']), str(code['nonce'])[:32]
        except (KeyError, ValueError, TypeError):
            return False
        now = time.time()
        self.used = {n: t for n, t in self.used.items() if now - t < 300}
        if abs(now - stamp) > 120 or nonce in self.used:
            return False
        want = gmhost.official_code(self.key, name, stamp, nonce)['mac']
        if not hmac.compare_digest(want, str(code.get('mac', ''))):
            return False
        self.used[nonce] = now
        return True

    async def probe(self, writer, host, port, local=False):
        """Whether players can reach a registered server: a UDP probe its host answers (gmhost PROBE, PONG). For a
        server on this machine (local) an answer only says it runs: the probe stays inside the machine and skips its
        incoming firewall (Hetzner, 8 Nov 2026: all five official servers read reachable while the firewall blocked
        four), so the answer is then "not known" (ok null), and no answer still means it cannot be reached."""
        loop = asyncio.get_running_loop()
        got = loop.create_future()

        class Probe(asyncio.DatagramProtocol):
            def datagram_received(self, data, addr):
                if data.startswith(gmhost.PONG) and not got.done():
                    got.set_result(True)

        ok = False
        try:
            # A socket that ignores Windows' port unreachable reports (gmhost.udp_socket): a probe that came before the
            # host had bound its port left asyncio's Proactor loop reading nothing more, so the answers to the next
            # two were never read (rejoin tests of 9 Nov 2026).
            sock = gmhost.udp_socket(('::' if ':' in host else '0.0.0.0', 0))
            transport, _ = await loop.create_datagram_endpoint(Probe, sock=sock)
            try:
                for _ in range(3):
                    transport.sendto(gmhost.PROBE + os.urandom(8), (host, port))
                    try:
                        ok = await asyncio.wait_for(asyncio.shield(got), 1.0)
                        break
                    except asyncio.TimeoutError:
                        pass
            finally:
                transport.close()
        except OSError:
            ok = False
        verdict = None if (ok and local) else bool(ok)
        try:
            writer.write((json.dumps({'op': 'reachable', 'ok': verdict, 'local': bool(local),
                                      'address': '%s:%d' % (host, port)}) + '\n').encode())
            await writer.drain()
        except ConnectionError:
            pass
        self.note('%s:%d %s' % (host, port, 'NOT reachable by UDP (closed port?)' if not ok else
                                'answers on this machine; from outside not checked (a probe from here skips the '
                                'firewall): try the game\'s server browser from another network' if local else
                                'reachable'))

    def note(self, text):
        line = '%s REGISTRY %s' % (time.strftime('%H:%M:%S'), text)
        print(line, flush=True)
        self.log.write(line + '\n')
        self.log.flush()

    def note_given_up(self, given_up):
        for e, why in given_up:
            self.note('%s gave up its place in the queue of game %s after %.0f s: %s' % (
                e['address'], e['gid'], time.time() - e['since'], why))

    # ---- Protect your name (accounts, above)
    def name_reply(self, asked, pid, address, extra=None):
        """The name check: the name, or it with a number (free_name), held for this player for 10 minutes."""
        name = free_name(asked, pid, address)
        if name_holder(name) != pid or NAMES[name.lower()][1] is not None:
            NAMES[name.lower()] = (pid, time.time() + 600)
        reply = {'op': 'name', 'name': name}
        if name.lower() != asked.lower() and protected_by(asked):
            reply['protected_by_other'] = True
            if team_owner(asked):
                reply['team_name'] = True  # kept for the team (TEAM_OWNERS): the game says so
        reply.update(extra or {})
        self.note('%s asked for the name %s: %s%s' % (address, asked, name, ' (protected)' if
                                                      reply.get('protected') else ''))
        return reply

    def signed_name(self, m, address):
        got = check_signed(m, 'name')
        if not got or len(got[1]) != 2:
            return {'op': 'name', 'name': '', 'why': 'bad'}
        key, (asked, pid_text) = got
        try:
            pid = int(pid_text, 16) & 0xFFFFFFFF
        except ValueError:
            return {'op': 'name', 'name': '', 'why': 'bad'}
        acct = ACCOUNTS.get(key)
        now = time.time()
        owner = team_owner(asked)
        if acct and owner and owner['key'] == key and valid_name(asked) and acct.get('name', '').lower() != asked.lower():
            self.move_name(acct, asked, address)  # a team owner plays under another of their names: the account follows
        if acct and not acct.get('name') and valid_name(asked) and protected_by(asked) is None \
                and name_holder(asked) in (None, pid):
            acct['name'] = asked  # its name was freed after a long time unused: protected again if still free
            ACCOUNT_NAMES[asked.lower()] = key
        if acct and acct.get('name', '').lower() == asked.lower() and protected_by(acct['name']) in (None, acct):
            acct['seen'] = int(now)
            ACCOUNT_NAMES[acct['name'].lower()] = key
            accounts_changed()
            VERIFIED[key] = (pid, address, now + VERIFIED_FOR)
            note_identity(key, pid, address, acct['name'], True)
            return self.name_reply(acct['name'], pid, address,
                                   {'protected': True,
                                    'progress_text': progress_text(acct.get('progress', {}))})
        if pid:
            note_identity(key, pid, address, asked, False)  # no protected name yet: their career waits for them
            return self.name_reply(player_stats.clean_name(asked) or 'Soldier',
                                   pid, address, {'protected': False})
        return {'op': 'name', 'name': asked}

    def claim(self, m, address):
        got = check_signed(m, 'claim')
        if not got or len(got[1]) != 2 or not valid_name(got[1][0]):
            return {'op': 'claim', 'ok': False, 'why': 'bad'}
        key, (name, pid_text) = got
        try:
            pid = int(pid_text, 16) & 0xFFFFFFFF
        except ValueError:
            return {'op': 'claim', 'ok': False, 'why': 'bad'}
        now = time.time()
        acct = ACCOUNTS.get(key)
        owner = protected_by(name)
        if owner and owner is not acct:
            # (A team name says "team_name", never "reserved": a game from before the version gate reads that word.)
            return {'op': 'claim', 'ok': False, 'why': 'team_name' if team_owner(name) else 'taken'}
        if not (acct and acct.get('name', '').lower() == name.lower()):
            if name_holder(name) not in (None, pid):
                return {'op': 'claim', 'ok': False, 'why': 'in_use'}
            times = [t for t in CLAIMS.get(address, []) if now - t < 3600]
            if len(times) >= CLAIMS_AN_HOUR and key not in TEAM['by_key']:  # a team owner moves among their names
                CLAIMS[address] = times
                return {'op': 'claim', 'ok': False, 'why': 'too_many'}
            CLAIMS[address] = times + [now]
            if len(ACCOUNTS) >= 200000 and not acct:
                return {'op': 'claim', 'ok': False, 'why': 'too_many'}
            if acct:
                self.move_name(acct, name, address)
            else:
                old = ACCOUNT_NAMES.get(name.lower())
                if old and old != key and old in ACCOUNTS:
                    ACCOUNTS[old]['name'] = ''  # an account unused too long loses the name it no longer protects
                acct = ACCOUNTS[key] = {'key': key, 'name': name, 'created': int(now), 'seen': int(now), 'progress': {}}
                self.note('%s protected the name %s' % (address, name))
        acct['seen'] = int(now)
        ACCOUNT_NAMES[name.lower()] = key
        VERIFIED[key] = (pid, address, now + VERIFIED_FOR)
        note_identity(key, pid, address, acct['name'], True)
        NAMES[name.lower()] = (pid, now + 600)
        accounts_changed()
        return {'op': 'claim', 'ok': True, 'name': acct['name']}

    def move_name(self, acct, name, address):
        """The account moves to another name (a claim, or a team owner's name check under another of their names): its
        old name is free at once."""
        key = acct['key']
        old = ACCOUNT_NAMES.get(name.lower())
        if old and old != key and old in ACCOUNTS:
            ACCOUNTS[old]['name'] = ''  # an account unused too long loses the name it no longer protects
        if acct.get('name') and ACCOUNT_NAMES.get(acct['name'].lower()) == key:
            del ACCOUNT_NAMES[acct['name'].lower()]
        held = NAMES.get(acct.get('name', '').lower())
        if held and held[1] is not None:  # the old name's hold from its name checks: free at once
            del NAMES[acct['name'].lower()]
        self.note('%s moved the account of %s to %s' % (address, acct.get('name') or '(no name)', name))
        acct['name'] = name
        ACCOUNT_NAMES[name.lower()] = key
        if CAREERS:
            careers('protected', key, name)  # a career is the account's: the new name shows on the leaderboards
        accounts_changed()

    def signed_stats(self, m):
        got = check_signed(m, 'stats_put')
        progress = parse_progress(got[1]) if got else None
        acct = ACCOUNTS.get(got[0]) if got else None
        if not progress or not acct or acct.get('name', '').lower() != progress['name'].lower() \
                or protected_by(acct['name']) is not acct:
            return {'op': 'stats_put', 'ok': False, 'why': 'bad' if not progress else 'not_yours'}
        merge_progress(acct, progress)
        acct['seen'] = int(time.time())
        accounts_changed()
        return {'op': 'stats_put', 'ok': True}

    async def client(self, reader, writer):
        gid = None
        linked = None  # a LAN match's server ("career_link")
        peer = '%s:%d' % writer.get_extra_info('peername')[:2]
        address = writer.get_extra_info('peername')[0]
        try:
            while True:
                line = await reader.readline()
                if not line:
                    break
                m = json.loads(line)
                op = m.get('op')
                await asyncio.sleep(0)  # (lines already here are read without a pause: everybody else gets their turn too)
                if op == 'register' and not gid:
                    name = ''.join(c for c in str(m.get('name', 'Server')) if c.isprintable())[:48] or 'Server'
                    official = 'official' in m and self.official(m['official'], m.get('name', 'Server'))
                    if 'official' in m and not official:
                        writer.write((json.dumps({'op': 'refused', 'why': 'the official code does not check'}) +
                                      '\n').encode())
                        self.note('%s refused: an official code that does not check' % peer)
                        await writer.drain()
                        break
                    # The build check: a community server that is not an official build is not listed.
                    hidden, host_key = '', ''
                    if self.check and not official:
                        hidden, host_key = self.check.verdict(m, name, str(m.get('name', 'Server')),
                                                              writer.get_extra_info('peername')[0])
                    elif (self.promoted or self.pinned) and not official and isinstance(m.get('build'), dict):
                        host_key = signed_host_key(m, str(m.get('name', 'Server')),
                                                   str(m['build'].get('digest', '')).lower())
                    kept = Registry.resume(m.get('resume'), writer.get_extra_info('peername')[0], m)
                    n = next(Registry.ids)
                    gid, uid, pid = str(200 + n), 900 + n, next(TheaterClient.pids)
                    if kept:
                        uid, pid = kept
                    local = False
                    if 'address' in m:
                        host, port = m['address']
                    else:
                        host, port = writer.get_extra_info('peername')[0], int(m.get('port', 18300))
                        # A server on this backend's own machine: it registers from a loopback address, or
                        # from the very address of ours it reached.
                        if host.startswith('127.') or host == '::1' or host == writer.get_extra_info('sockname')[0]:
                            host, local = self.public, True
                    GAMES[gid] = {'GID': gid, 'LID': '1', 'I': host, 'P': int(port), 'HU': uid,
                                  'HN': name, 'N': name, 'TYPE': 'G',
                                  'JOIN': 'O', 'MAX-PLAYERS': max(2, min(BIGGEST_SERVER, int(m.get('max_players', 24)))), 'AP': 0,
                                  'UGID': 'NOGUID', 'B-version': 'RETAIL429432', 'B-U-type': 'RANKED',
                                  'gmhost': RemoteHost(writer), 'map': m.get('map', ''),
                                  'local': local,  # on this backend's own machine (for_player)
                                  'mode': 'modern' if m.get('mode') == 'modern' else 'classic',
                                  'night': m.get('night') is True,  # Night Ops: its maps at night
                                  # Daybreak (26 Nov 2026): from sunrise, a storm building; never both
                                  'daybreak': m.get('daybreak') is True and m.get('night') is not True,
                                  # Reborn Operations (1 Dec 2026): Night Ops and Daybreak rounds on one server;
                                  # night / daybreak then say the round now running (its status keeps them).
                                  'event': 'reborn_ops' if m.get('event') == 'reborn_ops' else '',
                                  'times': [t for t in ('night', 'dawn') if isinstance(m.get('times'), list) and
                                            t in m['times']] if m.get('event') == 'reborn_ops' else [],
                                  'next_time': '',
                                  # A customised world (world_is_custom): listed as Reborn Operations.
                                  'custom_world': world_is_custom(m),
                                  **({'original_match': m['original_match'] is True} if 'original_match' in m else {}),
                                  # The Christmas event now (christmas_said): the Christmas Event card's server.
                                  'christmas': bool(christmas_said(m, official)),
                                  # The owner's event tag (18 Dec 2026): Event or Community event in the browser.
                                  'event_tag': m.get('event_tag') if m.get('event_tag') in EVENT_TAGS else '',
                                  # The preset it runs (world_preset): a trusted host's server is listed as trusted
                                  # only while it runs one (refresh_promoted).
                                  'preset': world_preset(m)[0], 'preset_why': world_preset(m)[1],
                                  'trust_said': None,  # its host is told whether it is trusted (refresh_promoted)
                                  'region': ''.join(c for c in str(m.get('region', '')).lower()
                                                    if c.isalnum() or c == '-')[:16],
                                  'tick': tick_of(m.get('tick')),
                                  # The game's own host says "version", a server package its build report's
                                  # (reported_version); '' for a package from before both.
                                  'server_version': ''.join(c for c in str(reported_version(m) or '')
                                                            if c.isalnum() or c in '.-')[:24],
                                  'description': ''.join(c for c in str(m.get('description', ''))
                                                         if c.isprintable())[:200],
                                  'maps': [str(x)[:32] for x in m.get('maps', []) if isinstance(x, str)][:8],
                                  'next_map': '', 'official': official,
                                  'listed': bool(m.get('listed', True)) and not hidden,
                                  'hidden': hidden if m.get('listed', True) else '', 'hidden_why': hidden,
                                  'match_mode': str(m.get('match_mode') or 'conquest')[:16],
                                  # The oldest version of the game that knows the maps and modes it plays (0.4.9), '' any.
                                  'needs_version': ''.join(c for c in str(m.get('needs_version') or '')
                                                           if c.isdigit() or c == '.')[:16],
                                  'from': writer.get_extra_info('peername')[0], 'host_key': host_key,
                                  'build_digest': str((m.get('build') or {}).get('digest', ''))[:64].lower()
                                  if isinstance(m.get('build'), dict) else '',
                                  'XNADDR': base64.b64encode(gmhost.xnaddr(host)).decode(),
                                  'XNKID': base64.b64encode(os.urandom(8)).decode(),
                                  'XNKEY': base64.b64encode(os.urandom(16)).decode()}
                    reply = {'op': 'registered', 'gid': gid, 'uid': uid, 'pid': pid, 'official': official,
                             'listed': GAMES[gid]['listed'], 'address': '%s:%d' % (host, int(port))}
                    if GAMES[gid]['hidden']:
                        reply['hidden'] = GAMES[gid]['hidden']
                    writer.write((json.dumps(reply) + '\n').encode())
                    self.note('%s registered "%s" at %s:%s as game %s%s%s%s%s' % (
                        peer, name, host, port, gid, ' (official)' if official else '',
                        ' (customised world: listed as Reborn Operations)' if GAMES[gid]['custom_world'] else '',
                        '' if GAMES[gid]['listed'] else ' (not listed)',
                        ': hidden, %s' % GAMES[gid]['hidden'] if GAMES[gid]['hidden'] else
                        ' (host %s)' % host_key[:16] if host_key else ''))
                    if kept:
                        self.note('%s game %s kept the ids of its host (user %d, player %d): its players stay' % (
                            peer, gid, uid, pid))
                    # A server registering again (its link to here dropped): its queue waits on for it.
                    moved = [e for e in QUEUE if e['gid'] not in GAMES and e['server'] == (host, int(port))]
                    for e in moved:
                        e['gid'] = gid
                    if moved:
                        self.note('%s game %s: its server\'s %d waiting players wait on for it' % (peer, gid, len(moved)))
                    asyncio.get_running_loop().create_task(self.probe(writer, host, int(port), local))
                    self.refresh_promoted()
                elif op == 'bot_data_put' and gid in GAMES:
                    # The shared bot data (botdata.py): an official server's hand-off, in parts. Never a community
                    # server's: theirs is not asked for and is refused.
                    if self.bot_data and GAMES[gid].get('official'):
                        reply = self.bot_data.put(gid, GAMES[gid].get('N', ''), m)
                    else:
                        reply = {'op': 'bot_data_ack', 'id': str(m.get('id', ''))[:32], 'ok': False,
                                 'why': 'only the official servers hand bot data in'}
                    if reply:
                        writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'bot_data_have' and gid in GAMES and GAMES[gid].get('official'):
                    # The set an official server has: a newer one goes to it at once.
                    try:
                        GAMES[gid]['bot_data_have'] = max(0, int(m.get('version') or 0))
                    except (TypeError, ValueError):
                        GAMES[gid]['bot_data_have'] = 0
                    if self.bot_data:
                        self.bot_data.offer(GAMES[gid])
                elif op == 'server_bans' and gid in GAMES:
                    # Moderation: this server's own ban list (gmhost.py bans_summary), for this server only.
                    GAMES[gid]['bans'] = clean_server_bans(m)
                    self.note('game %s: its ban list has %d entr%s' % (
                        gid, len((GAMES[gid]['bans'] or {}).get('rows', [])),
                        'y' if len((GAMES[gid]['bans'] or {}).get('rows', [])) == 1 else 'ies'))
                elif op == 'status' and gid in GAMES:
                    GAMES[gid]['AP'] = int(m.get('players', 0))
                    # Its bots (a host from 21 Nov 2026; none from an older one): the browser shows "(4) 0 / 24".
                    # They are not players: AP, the full check and the website's hours count the people only.
                    try:
                        GAMES[gid]['bots'] = max(0, min(BIGGEST_SERVER, int(m.get('bots') or 0)))
                    except (TypeError, ValueError):
                        GAMES[gid]['bots'] = 0
                    if GAMES[gid]['bots']:
                        GAMES[gid]['has_bots'] = True  # kept: a server with bots stays one through a map load (fill_first)
                    GAMES[gid]['status_at'] = time.time()  # the players whose game got its address since are in it
                    STATS.status(gid, GAMES[gid]['AP'])  # the website's hours played (server/stats.py)
                    GAMES[gid]['map'] = m.get('map', GAMES[gid]['map'])
                    GAMES[gid]['next_map'] = str(m.get('next_map', ''))[:32]
                    if m.get('original_match') is False:  # (a match hosted from the game: its host changed something)
                        GAMES[gid]['original_match'] = False
                    if GAMES[gid].get('event') == 'reborn_ops':
                        # Reborn Operations: the round now running (the row's icon, the look a joining game sets)
                        # and the next round's time, as the server's rotation dealt them.
                        if isinstance(m.get('night'), bool) and isinstance(m.get('daybreak'), bool):
                            GAMES[gid]['night'] = m['night']
                            GAMES[gid]['daybreak'] = m['daybreak'] and not m['night']
                        GAMES[gid]['next_time'] = m.get('next_time') if m.get('next_time') in ('night', 'dawn') else ''
                    # A world customised since (a Custom Match's host changed it): Reborn Operations from now on, never
                    # back to Classic while it stays registered.
                    elif not GAMES[gid].get('custom_world') and not GAMES[gid].get('night') and \
                            not GAMES[gid].get('daybreak') and world_is_custom(m):
                        GAMES[gid]['custom_world'] = True
                        # (Reborn Operations keeps a trusted host's mark however it is set up: 6 Dec 2026.)
                        GAMES[gid]['preset'], GAMES[gid]['preset_why'] = 'reborn_ops', ''
                        self.note('game %s: its world is customised now: listed as Reborn Operations' % gid)
                        self.refresh_promoted()
                    # The Christmas event switched on or off on the server (its events.json): the card follows it.
                    xmas = christmas_said(m, GAMES[gid].get('official'))
                    if xmas is not None and xmas != bool(GAMES[gid].get('christmas')):
                        GAMES[gid]['christmas'] = xmas
                        self.note('game %s: the Christmas event is %s: listed %s' % (
                            gid, 'on' if xmas else 'off', 'as the Christmas Event' if xmas else 'by its kind again'))
                    if m.get('match_mode'):
                        GAMES[gid]['match_mode'] = str(m['match_mode'])[:16]
                    career_kind(GAMES[gid])  # a server that stops being Classic counts for Reborn from now on
                    if not CAREERS:
                        tell_kind(GAMES[gid])
                    names = m.get('names', [])
                    GAMES[gid]['names'] = [str(n)[:15] for n in names][:MOST_PLAYERS] if isinstance(names, list) else []
                elif op == 'players':
                    # Join Match With Friends (our main menu): the players signed in now and the listed server each
                    # plays on (no address), the servers' own names left out. A player in a private match (a server
                    # not listed) shows as there, with no way in from this list: its host gives friends the address
                    # for Direct connect.
                    hosts = {g.get('HN') for g in GAMES.values()}
                    where = {}
                    for g in GAMES.values():
                        if g.get('TYPE') == 'G':
                            for n in g.get('names', []):
                                where[n.lower()] = g
                    rows = []
                    for persona in sorted(Client.online):
                        if persona in hosts:
                            continue
                        g = where.get(persona.lower())
                        if g and not g.get('listed', True):
                            rows.append({'name': persona, 'gid': '', 'server': 'Private match', 'map': ''})
                            continue
                        rows.append({'name': persona, 'gid': g['GID'] if g else '', 'server': g.get('N', '') if g else '',
                                     'map': g.get('map', '') if g else ''})
                    writer.write((json.dumps({'op': 'players', 'rows': with_tags(rows[:200])}) + '\n').encode())
                elif op == 'match_score' and str(m.get('gid', '')) in GAMES:
                    # The pause's Scoreboard: each player's game sends its score in this match.
                    name = player_stats.clean_name(m.get('name', ''))
                    try:
                        score = int(float(m.get('score', 0)))
                    except (TypeError, ValueError):
                        score = None
                    if name and score is not None:
                        table = MATCH_SCORES.setdefault(str(m['gid']), {})
                        if len(table) < MOST_PLAYERS or name.lower() in table:
                            table[name.lower()] = {'name': name, 'score': score, 'at': int(time.time())}
                    writer.write((json.dumps({'op': 'match_score', 'ok': bool(name)}) + '\n').encode())
                elif op == 'scoreboard':
                    g = GAMES.get(str(m.get('gid', '')))
                    joined = {n.lower() for n in g.get('names', [])} if g else set()
                    table = MATCH_SCORES.get(str(m.get('gid', '')), {})
                    rows = [e for k, e in table.items() if not joined or k in joined]
                    for n in (g.get('names', []) if g else []):  # players with no score sent yet
                        if n.lower() not in table:
                            rows.append({'name': n, 'score': 0, 'at': 0})
                    rows.sort(key=lambda e: (-e['score'], e['name'].lower()))
                    writer.write((json.dumps({'op': 'scoreboard', 'rows': with_tags(rows[:MOST_PLAYERS])}) + '\n').encode())
                elif op == 'tag':  # clan tags (tag_for, above)
                    reply = put_tag(m, address)
                    self.note('%s %s the clan tag "%s" for %s%s' % (
                        address, 'set' if reply.get('ok') else 'was refused', str(m.get('tag', ''))[:16],
                        str(m.get('name', ''))[:15], (': wears "%s"' % reply.get('tag')) if reply.get('ok') and
                        reply.get('tag') != str(m.get('tag', '')) else '' if reply.get('ok') else
                        ' (%s)' % reply.get('why')))
                    writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'tags':
                    writer.write((json.dumps(tags_reply(m, address)) + '\n').encode())
                elif op == 'stats_put' and 'signed' in m:
                    reply = self.signed_stats(m)
                    writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'stats_put':
                    # A game's own word for its totals counts nowhere since 0.4.8.13: only what servers counted does.
                    writer.write((json.dumps({'op': 'stats_put', 'ok': False, 'why': 'not_signed'}) + '\n').encode())
                elif op == 'challenge':
                    nonce = challenge(address)
                    writer.write((json.dumps({'op': 'challenge', 'nonce': nonce} if nonce else
                                             {'op': 'challenge', 'why': 'too_many'}) + '\n').encode())
                elif op == 'claim':
                    reply = self.claim(m, address)
                    writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'recover':
                    got = check_signed(m, 'recover')
                    acct = ACCOUNTS.get(got[0]) if got else None
                    if acct:
                        acct['seen'] = int(time.time())
                        if acct.get('name') and protected_by(acct['name']) is not acct:
                            acct['name'] = ''  # unused too long, and another player has it now
                        accounts_changed()
                        writer.write((json.dumps({'op': 'recover', 'ok': True, 'name': acct.get('name', ''),
                                                  'progress_text': progress_text(acct.get('progress', {}))}) +
                                      '\n').encode())
                        self.note('%s recovered the account of %s' % (peer, acct.get('name') or '(no name)'))
                    else:
                        writer.write((json.dumps({'op': 'recover', 'ok': False}) + '\n').encode())
                elif op == 'name' and 'signed' in m:
                    reply = self.signed_name(m, address)
                    note_name_check(reply, str(m.get('signed', '')).rsplit('|', 1)[-1], address)  # clan tags
                    writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'network_broadcast' and not gid:
                    # The official manager's network broadcast (gmhost.sign_network), passed on to the servers.
                    writer.write((json.dumps(self.relay(m, peer)) + '\n').encode())
                elif op == 'admin' and not gid:
                    # The official manager's questions (gmhost.sign_admin): the community servers' host keys, so
                    # TekRantGaming can pick one to promote. Signed: the rows hold the hosts' addresses.
                    why, what = self.admin.admin(m)
                    if not why and (what == 'players' or str(what).startswith('lookup:')):
                        # Moderation: the official manager's player lookup (who is online, names seen this week).
                        rows = admin_players(what)
                        self.note('%s admin question: %s (%d rows)' % (peer, what[:40], len(rows)))
                        writer.write((json.dumps({'op': 'admin', 'ok': True, 'players': rows}) + '\n').encode())
                    elif not why and what == 'servers':
                        # Every server, official ones too, for manager.py pin.
                        writer.write((json.dumps({'op': 'admin', 'ok': True, 'servers': self.servers()}) +
                                      '\n').encode())
                    elif why or what != 'hosts':
                        self.note('%s admin question refused: %s' % (peer, why or 'unknown'))
                        writer.write((json.dumps({'op': 'admin', 'ok': False, 'why': why or 'unknown'}) +
                                      '\n').encode())
                    else:
                        writer.write((json.dumps({'op': 'admin', 'ok': True, 'hosts': self.hosts()}) + '\n').encode())
                elif op == 'stats':
                    # The website's totals (server/stats.py, read by its feed): counts only, nothing about anyone.
                    writer.write((json.dumps(dict(STATS.totals(), op='stats')) + '\n').encode())
                elif op == 'career_voucher' and not CAREERS:
                    # A LAN backend: a player's note goes to its servers' games, which ask the main backend (careers.cpp).
                    for g in list(GAMES.values()):
                        if isinstance(g.get('gmhost'), RemoteHost) and len(line) < 2000:
                            tell_kind(g)
                            g['gmhost'].career({k: str(m.get(k, '')) for k in ('op', 'key', 'signed', 'sig')})
                    said = {'op': 'career_voucher', 'ok': True, 'counts': LAN_COUNTS}
                    if LAN_NOW is not None:  # a player's PC with a wrong clock signs its note again by this
                        said['now'] = int(time.time() + LAN_NOW)
                    writer.write((json.dumps(said) + '\n').encode())
                elif str(op).startswith('career_') and not CAREERS:
                    writer.write((json.dumps({'op': op, 'ok': False, 'found': False, 'why': 'off'}) + '\n').encode())
                elif op == 'career_link':
                    # A LAN match's server (careers.cpp), or a player's game with results of one: not listed, only counts.
                    linked = {'N': str(m.get('name', ''))[:48], 'from': address, 'P': 'lan', 'preset': 'classic', 'listed': False}
                    linked['original_match'] = m.get('kind') == 'classic'
                    linked['hidden_why'] = self.check.block_reason('', address, '', '') if self.check else ''
                    writer.write((json.dumps({'op': 'career_link', 'ok': True, 'now': int(time.time())}) + '\n').encode())
                elif op in ('career_put', 'career_voucher') and linked:
                    if op == 'career_put':
                        reply = {'op': 'career_ok', 'stream': str(m.get('stream', ''))[:40], 'n': m.get('n', 0), 'why': 'blocked'} \
                            if career_refused(linked) else careers('put', m, linked, career_kind(linked))
                    else:
                        reply = careers('voucher', m, career_kind(linked), ed25519.verify, address) or \
                            {'op': 'career_voucher', 'ok': False, 'why': 'busy'}
                    if reply and (op != 'career_put' or await careers_on_disk()):  # (else the server sends it again)
                        writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'career_put' and gid in GAMES:
                    # What the players of a server earned since its last message (server_stats.cpp, careers.cpp).
                    why = career_refused(GAMES[gid])
                    if why:
                        reply = {'op': 'career_ok', 'stream': str(m.get('stream', ''))[:40], 'n': m.get('n', 0), 'why': 'blocked'}
                    else:
                        reply = careers('put', m, GAMES[gid], career_kind(GAMES[gid]))
                    if reply and await careers_on_disk():
                        writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'career_voucher' and gid in GAMES:
                    # A LAN match's player (career_desk.py): their career, for the match's server.
                    reply = careers('voucher', m, career_kind(GAMES[gid]), ed25519.verify, address)
                    if reply:
                        writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'career_board':
                    board = careers('board', m, key_of_name) or {'op': 'career_board', 'rows': [], 'total': 0, 'why': 'busy'}
                    board['rows'] = with_tags(board['rows'])
                    if 'me' in board:
                        board['me'] = with_tags([board['me']])[0]
                    writer.write((json.dumps(board) + '\n').encode())
                elif op == 'career_card':
                    card = careers('card', m.get('name', ''), m.get('set'), key_of_name) or {'op': op, 'found': False, 'why': 'busy'}
                    writer.write((json.dumps(card) + '\n').encode())
                elif op in ('career_me', 'career_look', 'career_claim', 'career_report'):
                    # Signed by the player's account key: their own record, and the original records they claim.
                    got = check_signed(m, op)
                    want = {'career_me': 1, 'career_look': 2, 'career_claim': 2, 'career_report': 3}[op]
                    if not got or len(got[1]) != want:
                        reply = {'op': op, 'ok': False, 'found': False, 'why': 'bad'}
                    elif op == 'career_me':
                        reply = careers('me', got[0], got[1][0])
                    elif op == 'career_look':
                        reply = careers('look', got[1][0], got[1][1], address)
                    elif op == 'career_claim':
                        reply = careers('claim', got[0], *got[1])
                    else:
                        reply = careers('report', got[0], *got[1])
                    reply = reply or {'op': op, 'ok': False, 'found': False, 'why': 'busy'}
                    writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'leaderboard':
                    # A game from before 0.4.8.13 (and the website): the Classic board, in the shape it reads.
                    board = CAREERS and careers('board', dict(m, set='classic', original=False), key_of_name) or {'rows': [], 'total': 0}
                    board['rows'] = with_tags(board['rows'])
                    writer.write((json.dumps(dict(board, op='leaderboard')) + '\n').encode())
                elif op == 'achievement_share':
                    # Achievements (game_menu_progress.inc): how many players with an account have each one. Counts
                    # only: the accounts' progress (Protect your name), nothing about anyone.
                    have, players = {}, 0
                    for acct in ACCOUNTS.values():
                        ids = (acct.get('progress') or {}).get('achievements') or []
                        if not acct.get('name'):
                            continue
                        players += 1
                        for i in set(ids):
                            if type(i) is int and 0 < i < 1000:
                                have[str(i)] = have.get(str(i), 0) + 1
                    writer.write((json.dumps({'op': 'achievement_share', 'players': players, 'have': have}) +
                                  '\n').encode())
                elif op == 'reserve' and maintenance_now(address):
                    # Maintenance mode (maintenance_now): every join refused with its text, whatever server was picked.
                    notice = maintenance_now(address)
                    RESERVATIONS.pop(who_asks(m, address), None)
                    writer.write((json.dumps({'op': 'closed', 'kind': notice['kind'], 'title': notice['title'],
                                              'message': notice['text']}) + '\n').encode())
                    self.note('%s refused game %s: maintenance (%s)' % (peer, str(m.get('gid', ''))[:16], notice['kind']))
                elif op == 'reserve' and m.get('gid') in GAMES and \
                        join_refusal(GAMES[m['gid']], asker(m, address), address):
                    # Moderation (join_refusal): the pop-up, with the reason and when it ends. (Never the word
                    # "reserved" in it: bans.reason_problem.)
                    title, message, who, network, entry = join_refusal(GAMES[m['gid']], asker(m, address), address)
                    give_up_own(who_asks(m, address))
                    writer.write((json.dumps({'op': 'banned', 'gid': m['gid'], 'network': network, 'title': title,
                                              'message': message}) + '\n').encode())
                    self.note('%s refused game %s: %s%s' % (peer, m['gid'], who[0] or 'a player', ' is banned on the '
                                                            'Reborn network (%s)' % entry.get('id') if network else
                                                            ' is in the server\'s ban list (%s %s)' % (
                                                                entry.get('kind'), entry.get('id'))))
                    tell_refused(GAMES[m['gid']], who, network, entry)
                elif op == 'reserve' and m.get('gid') in GAMES:
                    yours, platform = str(m.get('version', ''))[:24], str(m.get('platform', ''))[:16]
                    # Also on a backend without the gate (LAN only): a server with maps or modes that this game does not
                    # know (0.4.9) would leave the player in a broken match.
                    knows = GAMES[m['gid']].get('needs_version', '')
                    if outdated(yours, platform) or knows and (not yours or is_newer(knows, yours)):
                        # (No word of the reply may hold "reserved": a game from before the gate looks for it.)
                        need = required_version(platform)
                        need = knows if not need or knows and is_newer(knows, need) else need
                        RESERVATIONS.pop(who_asks(m, address), None)
                        writer.write((json.dumps({'op': 'outdated', 'required': need, 'yours': yours}) + '\n').encode())
                        self.note('%s refused game %s: its version %s, players need v%s' %
                                  (peer, m['gid'], 'v' + yours if yours else 'not said (before the gate)', need))
                    elif self.needs_update(GAMES[m['gid']], m):
                        # A community server that has not updated to this game's version yet (server_needs_update).
                        # (No word of the reply may hold "reserved", as above.)
                        RESERVATIONS.pop(who_asks(m, address), None)
                        g = GAMES[m['gid']]
                        writer.write((json.dumps({'op': 'server_outdated', 'title': SERVER_OUTDATED_TITLE,
                                                  'message': SERVER_OUTDATED_TEXT,
                                                  'server_version': g.get('server_version', ''), 'yours': yours}) +
                                      '\n').encode())
                        self.note('%s refused game %s: the server is v%s, this game v%s (not updated yet)' %
                                  (peer, m['gid'], g.get('server_version', '') or '? (not said)', yours))
                    else:
                        who = who_asks(m, address)
                        self.note_given_up(queue_sweep())
                        renewal = RESERVATIONS.get(who, (None, 0))[0] == m['gid']
                        # A player waiting for another server who picks this one leaves that queue; one waiting for
                        # this one keeps its place.
                        mine = queue_entry(who)
                        if mine and mine['gid'] != m['gid']:
                            QUEUE.remove(mine)
                            self.note('%s left the queue of game %s: picked game %s' % (peer, mine['gid'], m['gid']))
                            mine = None
                        line = queue_line(m['gid'])
                        full, players, arriving, most = server_full(m['gid'], who, line.index(mine) if mine else None)
                        waiting = len(line) - (1 if mine else 0)
                        may_wait = mine or (len(line) < QUEUE_MOST and
                                            sum(e['address'] == address for e in QUEUE) < ADDRESS_QUEUED)
                        if full and not renewal and m.get('queue') == 1 and may_wait:
                            # A game with the queue: a place in it (the same one when it asks again).
                            if not mine:
                                mine = {'token': os.urandom(8).hex(), 'gid': m['gid'], 'address': address,
                                        'id': who[1],
                                        'server': (GAMES[m['gid']]['I'], int(GAMES[m['gid']]['P'])),
                                        'since': time.time()}
                                QUEUE.append(mine)
                            mine['seen'] = time.time()
                            RESERVATIONS.pop(who, None)
                            reply = queue_reply(mine)
                            writer.write((json.dumps(reply) + '\n').encode())
                            self.note('%s queued for game %s: %d of %d (%d players, %d on their way, %d at most)' %
                                      (peer, m['gid'], reply['position'], reply['total'], players, arriving, most))
                        elif full and not renewal:
                            # (A game that does not know "full" says the list did not answer, and joins nothing.)
                            RESERVATIONS.pop(who, None)
                            # (Never the server's name in "message": a name holding "reserved" would read as a yes.)
                            text = 'This server has %d of %d players. Pick another server, or try again in a moment.' % (
                                min(players + arriving, most), most)
                            if waiting:
                                text = 'This server has %d of %d players, and %d %s waiting for a place. Pick another ' \
                                       'server, or try again in a moment.' % (min(players + arriving, most), most,
                                                                               waiting, 'player is' if waiting == 1
                                                                               else 'players are')
                            writer.write((json.dumps({'op': 'full', 'gid': m['gid'], 'players': players,
                                                      'max_players': most, 'title': 'SERVER FULL',
                                                      'message': text}) + '\n').encode())
                            self.note('%s refused game %s: full (%d players, %d on their way, %d waiting, %d at most)' %
                                      (peer, m['gid'], players, arriving, waiting, most))
                        else:
                            if mine:
                                QUEUE.remove(mine)
                            let_in(m['gid'], who, players, renewal=renewal)
                            writer.write((json.dumps({'op': 'reserved', 'gid': m['gid']}) + '\n').encode())
                            self.note('%s picked game %s%s' % (peer, m['gid'], ' (v%s)' % yours if yours else ''))
                elif op == 'queue':
                    # A queued game asking for its place (every few seconds): its place, or its turn ("reserved").
                    address = peer.split(':')[0]
                    self.note_given_up(queue_sweep())
                    token = str(m.get('token', ''))[:32]
                    mine = next((e for e in QUEUE if e['token'] == token and e['address'] == address), None)
                    notice = maintenance_now(address)
                    if notice:
                        if mine:
                            QUEUE.remove(mine)
                        writer.write((json.dumps({'op': 'closed', 'kind': notice['kind'], 'title': notice['title'],
                                                  'message': notice['text']}) + '\n').encode())
                    elif not mine and str(m.get('gid', '')) not in GAMES:
                        writer.write((json.dumps({'op': 'gone', 'gid': str(m.get('gid', ''))[:16], 'title': 'SERVER GONE',
                                                  'message': 'The server stopped while you waited for a place. Pick '
                                                             'another server.'}) + '\n').encode())
                        self.note('%s asked for its place in the queue of game %s, which is gone' % (
                            peer, str(m.get('gid', ''))[:16]))
                    elif not mine:
                        # Not waiting (given up after QUEUE_TIMEOUT, or this backend started again): the game asks
                        # with "reserve" again, and waits at the end.
                        writer.write((json.dumps({'op': 'queue_lost', 'gid': str(m.get('gid', ''))[:16]}) +
                                      '\n').encode())
                        self.note('%s asked for a place it does not have (game %s)' % (peer, str(m.get('gid', ''))[:16]))
                    else:
                        mine['seen'] = time.time()
                        line = queue_line(mine['gid'])
                        waiter = (address, mine['id'])
                        full, players, arriving, most = server_full(mine['gid'], waiter, line.index(mine)) \
                            if mine['gid'] in GAMES else (True, 0, 0, 0)
                        refused = join_refusal(GAMES.get(mine['gid']), asker(m, address), address) \
                            if mine['gid'] in GAMES else None
                        if refused:
                            if mine['id'] in ('', bans.clean_id(m.get('id'))):  # (as give_up_own: their own place)
                                QUEUE.remove(mine)
                            writer.write((json.dumps({'op': 'banned', 'gid': mine['gid'], 'network': refused[3],
                                                      'title': refused[0], 'message': refused[1]}) + '\n').encode())
                            self.note('%s left the queue of game %s: banned' % (peer, mine['gid']))
                        elif not full:
                            QUEUE.remove(mine)
                            let_in(mine['gid'], waiter, players, ADMIT_WINDOW)
                            writer.write((json.dumps({'op': 'reserved', 'gid': mine['gid']}) + '\n').encode())
                            self.note('%s let in to game %s from its queue after %.0f s (%d players, %d on their way, '
                                      '%d at most; %d still waiting)' % (
                                          peer, mine['gid'], time.time() - mine['since'], players, arriving, most,
                                          len(line) - 1))
                        else:
                            writer.write((json.dumps(queue_reply(mine)) + '\n').encode())
                elif op == 'queue_leave':
                    # The pop-up's Close: the place is given up at once.
                    address = peer.split(':')[0]
                    token = str(m.get('token', ''))[:32]
                    mine = next((e for e in QUEUE if e['token'] == token and e['address'] == address), None)
                    if mine:
                        QUEUE.remove(mine)
                        self.note('%s left the queue of game %s after %.0f s (%d still waiting)' % (
                            peer, mine['gid'], time.time() - mine['since'], len(queue_line(mine['gid']))))
                    writer.write((json.dumps({'op': 'queue_left'}) + '\n').encode())
                elif op == 'name':
                    asked = player_stats.clean_name(m.get('name', ''))
                    try:
                        pid = int(str(m.get('id', '0')), 16) & 0xFFFFFFFF
                    except ValueError:
                        pid = 0
                    if not asked or not pid:
                        writer.write((json.dumps({'op': 'name', 'name': asked}) + '\n').encode())
                    else:
                        reply = note_name_check(self.name_reply(asked, pid, address), pid, address)  # clan tags
                        writer.write((json.dumps(reply) + '\n').encode())
                elif op == 'find':
                    self.refresh_promoted()
                    self.refresh_pinned()
                    want = (str(m.get('address', '')), int(m.get('port', 18300) or 18300))
                    games = [for_player(g, writer, self.args) for g in GAMES.values() if g.get('TYPE') == 'G']
                    hit = [g for g in games if (g['I'], g['P']) == want]
                    writer.write((json.dumps({'op': 'found', 'server': listing(hit[0], self.needs_update(hit[0], m))
                                              if hit else None}) + '\n').encode())
                elif op == 'list':
                    self.refresh_promoted()
                    self.refresh_pinned()
                    self.note_given_up(queue_sweep())  # each server's waiting players, as the list says them
                    # The address goes to the game (its ping and its join need it); the browser never shows it.
                    servers = fill_first([listing(for_player(g, writer, self.args), self.needs_update(g, m))
                                          for g in GAMES.values() if g.get('TYPE') == 'G' and g.get('listed', True)])
                    # The players signed in now, for the launcher's Home (PLAYERS ONLINE): every open FESL persona but
                    # the servers' own.
                    hosts = {g.get('HN') for g in GAMES.values()}
                    online = len([p for p in Client.online if p not in hosts])
                    reply = {'op': 'servers'}
                    notice = maintenance_now(address)
                    if notice:  # before "servers": the games read the first field of each name
                        reply.update(notice_kind=notice['kind'], notice_title=notice['title'],
                                     notice_text=notice['text'], notice_seconds=notice['seconds'])
                        if 'notice' not in m:  # a game from before maintenance mode: one row says it
                            servers = [notice_row(notice)]
                    reply.update(servers=servers, players_online=online)
                    need = required_version(str(m.get('platform', '')))
                    if need:
                        reply['required_version'] = need
                        if 'version' not in m and not notice:  # a game from before the gate: it has no pop-up, so
                            reply['servers'] = [update_notice('classic'), update_notice('modern')]  # its list says it
                    writer.write((json.dumps(reply) + '\n').encode())
                await writer.drain()
        except (ConnectionError, ValueError, KeyError) as e:
            self.note('%s %s' % (peer, type(e).__name__))
        finally:
            if gid:
                GAMES.pop(gid, None)
                GONE[gid] = time.time()  # its queue waits SERVER_GONE_GRACE for it to register again
                STATS.gone(gid)
                MATCH_SCORES.pop(gid, None)
                self.note('game %s gone (server disconnected)' % gid)
            writer.close()


# ---- Moderation (TekRantGaming, 20 Nov 2026; server/bans.py, docs/MODERATION.md). Two kinds of list, enforced here
# before a join and again by each host (gmhost.py), so a modified game cannot walk past either:
#   - the Reborn network's list (--network-bans: the official manager's network_bans.json on this machine only): a player
#     in it joins no server registered here, official or community, Direct connect to their addresses included. A server
#     on its own backend (LAN only) never asks here, so it stays open to them.
#   - each server's own list (its manager's bans.json): its host tells this backend a salted, hashed copy over its own
#     registry link ("server_bans"), so the player gets the pop-up before joining, and it holds on that server only.
# A refusal is checked at "reserve" (every join from our menus: the pop-up, {"op": "banned", "title", "message"}), at a
# queued player's turn, and at Theater's EGAM (the step that gives the server's address: a game that skipped "reserve"
# gets no address). A player is matched by its player id (the XUID's low word), its account (Protect your name) and its
# address. A player on a server when a network ban is made is removed: its host gets {"op": "remove", "player_id"}.
NETWORK_BANS = [None]   # the BanList, with --network-bans
JOINS = {}   # GID -> {player id: (name, address, account, when)}: who joined each server (EGAM), for "remove"
SEEN = {}    # a name, lower case -> {'name', 'id', 'ip', 'account', 'at', 'server'}: the official manager's lookup;
             # in memory only, a week at most
SEEN_DAYS = 7


def player_id_of(xuid):
    return bans.id_of_xuid(xuid)


def account_of(pid_hex, address):
    """The account key a player signed in for (Protect your name), by its player id and address, or ''."""
    now = time.time()
    for key, (pid, at, until) in list(VERIFIED.items()):
        if until > now and '%08X' % (int(pid) & 0xFFFFFFFF) == pid_hex and at == address:
            return key
    return ''


def asker(m, address):
    """Who asks with a "reserve" or "queue": [(name, player id, account)], or [] when only the address is known. One
    address can be a household's or a LAN party's, so a join is never checked as the others signed in from it. The
    game says its id, matched with that id's own sign in from the same address. Without one (an older game, or before
    the sign in) the address is what is known here; EGAM and the host check the player as signed in."""
    said = bans.clean_id(m.get('id'))
    if not said:
        return []
    for lkey, name in reversed(list(Client.sessions.items())):  # the newest sign in, for its name
        if Client.addresses.get(lkey) == address and player_id_of(Client.xuids.get(lkey, '0')) == said:
            return [(name, said, account_of(said, address))]
    return []


def seen(name, pid, address, account, server=''):
    if not name:
        return
    now = int(time.time())
    SEEN[name.lower()] = {'name': name, 'id': pid, 'ip': address, 'account': account, 'at': now,
                          'server': server or SEEN.get(name.lower(), {}).get('server', '')}
    if len(SEEN) > 20000:
        for k in sorted(SEEN, key=lambda k: SEEN[k]['at'])[:2000]:
            del SEEN[k]


def network_bans():
    nb = NETWORK_BANS[0]
    if nb:
        nb.reload()
    return nb


def server_ban(g, pid, account, address, now=None):
    """The entry of the server's own list (its host's server_bans) that holds against this player, or None."""
    now = time.time() if now is None else now
    table = g.get('bans') if g else None
    if not table:
        return None
    salt = table['salt']
    hp, ha, hi = bans.hashed(salt, pid), bans.hashed(salt, account), bans.hashed(salt, bans.clean_ip(address))
    for row in table['rows']:
        if row['until'] and row['until'] <= now:
            continue
        if (hp and hp in row['ids']) or (ha and ha in row['accounts']) or \
                (hi and hi in row['ips'] and (not row['ip_until'] or row['ip_until'] > now)):
            return row
    return None


def join_refusal(g, players, address):
    """Why this join is refused, or None: (title, message, the player (name, id), network: bool, the entry). players:
    [(name, player id, account)], the one player joining (asker, or EGAM's own sign in), or [] for the address alone."""
    nb = network_bans()
    for name, pid, account in (players or [('', '', '')]):
        e = nb.match(pid, account, address) if nb else None
        if e:
            title, message = bans.refusal(e, True)
            return title, message, (name, pid), True, e
        row = server_ban(g, pid, account, address)
        if row:
            if row.get('kind') == 'kick':  # its minutes counted from now (the host made the text when it sent it)
                minutes = max(1, int(round((row['until'] - time.time()) / 60.0)))
                message = row['message'].split(' You can join again in ')[0] + ' You can join again in %d minute%s.' % (
                    minutes, '' if minutes == 1 else 's')
                return row['title'], message, (name, pid), False, row
            return row['title'], row['message'], (name, pid), False, row
    return None


def tell_refused(g, who, network, entry):
    """The server's host is told a join was refused (its moderation log: only "the network's" for a network ban)."""
    host = g.get('gmhost') if g else None
    if not isinstance(host, RemoteHost):
        return
    m = {'op': 'refused_join', 'name': who[0], 'player_id': who[1], 'network': bool(network)}
    if not network:
        m.update(kind=entry.get('kind', ''), ban=entry.get('id', ''))
    try:
        host.writer.write((json.dumps(m) + '\n').encode())
    except (ConnectionError, RuntimeError, OSError):
        pass


def clean_server_bans(m):
    """A host's server_bans, as kept: hex digests only, a reason's text as the host made it (checked as a notice)."""
    salt = str(m.get('salt', ''))[:32]
    rows = []
    for r in (m.get('bans') or [])[:2000]:
        if not isinstance(r, dict) or r.get('kind') not in ('ban', 'kick'):
            continue
        hexes = lambda k: [str(x)[:32] for x in (r.get(k) or [])[:16] if all(c in '0123456789abcdef' for c in str(x))]
        try:
            until, ip_until = int(r.get('until') or 0), int(r.get('ip_until') or 0)
        except (TypeError, ValueError):
            continue
        title = ' '.join(str(r.get('title', '')).split())[:60]
        message = ' '.join(str(r.get('message', '')).split())[:400]
        if not title or not message or 'reserved' in (title + message).lower() or any(c in title + message for c in '"\\{}'):
            continue
        rows.append({'id': str(r.get('id', ''))[:16], 'kind': r['kind'], 'ids': hexes('ids'),
                     'accounts': hexes('accounts'), 'ips': hexes('ips'), 'until': until, 'ip_until': ip_until,
                     'title': title, 'message': message})
    return {'salt': salt, 'rows': rows} if salt else None


async def watch_network_bans(note):
    """A new network ban takes its player off the server they are on: every host whose joins (JOINS) match is told
    to remove them, by player id only."""
    told = {}  # (gid, player id) -> the ban's id it was told for
    while True:
        await asyncio.sleep(2)
        try:
            nb = network_bans()
            if not nb:
                continue
            now = time.time()
            for gid, joined in list(JOINS.items()):
                g = GAMES.get(gid)
                if not g:
                    JOINS.pop(gid, None)
                    continue
                names = {n.lower() for n in g.get('names', [])}
                for pid, (name, address, account, at) in list(joined.items()):
                    if now - at > 6 * 3600 and name.lower() not in names:
                        del joined[pid]
                        continue
                    e = nb.match(pid, account, address)
                    if not e or told.get((gid, pid)) == e['id'] or name.lower() not in names:
                        continue
                    told[(gid, pid)] = e['id']
                    title, message = bans.refusal(e, True)
                    host = g.get('gmhost')
                    if isinstance(host, RemoteHost):
                        host.writer.write((json.dumps({'op': 'remove', 'player_id': pid, 'title': title,
                                                       'message': message}) + '\n').encode())
                    elif host is not None and hasattr(host, 'network_out'):  # a --dedicated host in this process
                        host.network_out[pid] = {'kind': 'network', 'title': title, 'message': message,
                                                 'until': now + 600}
                        host.enforce()
                    note('network ban %s: %s (%s) taken off game %s "%s"' % (e['id'], name, pid, gid, g.get('N', '')))
            for k in [k for k in told if k[0] not in GAMES]:
                del told[k]
            for k in [k for k, v in SEEN.items() if now - v['at'] > SEEN_DAYS * 86400]:
                del SEEN[k]
        except Exception as e:  # never stop watching for one bad turn
            note('network bans: %s: %s' % (type(e).__name__, e))


def admin_players(what):
    """The official manager's moderation questions (signed, Registry admin): "players" (everyone logged in now and
    where they play) or "lookup:<text>" (names seen in the last week holding the text, or that player id)."""
    where = {}
    for g in GAMES.values():
        for n in g.get('names', []):
            where[n.lower()] = g
    if what == 'players':
        rows = []
        for lkey, name in list(Client.sessions.items()):
            if lkey in Client.closed:
                continue
            address = Client.addresses.get(lkey, '')
            pid = player_id_of(Client.xuids.get(lkey, '0'))
            g = where.get(name.lower())
            rows.append({'name': name, 'id': pid, 'ip': address, 'account': account_of(pid, address),
                         'server': g.get('N', '') if g else '', 'gid': g['GID'] if g else '',
                         'official': bool(g.get('official')) if g else False})
        return sorted(rows, key=lambda r: r['name'].lower())[:500]
    text = what.split(':', 1)[1].strip().lower()[:32] if ':' in what else ''
    if not text:
        return []
    rows = [dict(v, online=k in where) for k, v in SEEN.items() if text in k or text.upper() == v.get('id')]
    return sorted(rows, key=lambda r: -r['at'])[:100]


def own_address(writer, public):
    """LAN only mode (--lan; TekRantGaming, 13 Nov 2026: "lan only so that they don't need to connect to the backend
    and they can just use local connections or allow it online themselves and get external users to connect via
    direct ip"): the address ONE player should use for this machine's own services (Theater, and the servers that
    registered from this machine).

    A player on this machine or this network (a loopback, private, link local or carrier address) gets the address
    it reached this backend on: that one works for it by definition, whichever of this machine's addresses it is.
    A player from the internet gets the public address the host set (--theater-host), since a router's port
    forwarding hides it from this machine; without one, again the address it reached (a hosted machine's own).
    So players at home and players outside join the same server at the same time."""
    import ipaddress
    try:
        peer = ipaddress.ip_address(writer.get_extra_info('peername')[0])
        local = writer.get_extra_info('sockname')[0]
    except (ValueError, TypeError, IndexError):
        return public
    if not peer.is_global or not public or public.startswith('127.'):
        return local
    return public


def for_player(g, writer, args):
    """A game as one player gets it: in LAN only mode a server on this machine has the address that player can
    reach (own_address), with its XNADDR to match; else the game as it is."""
    if not (args and getattr(args, 'lan', False) and g.get('local')):
        return g
    host = own_address(writer, args.theater_host)
    if host == g['I']:
        return g
    return dict(g, I=host, XNADDR=base64.b64encode(gmhost.xnaddr(host)).decode())


# ---- Clan tags (TekRantGaming, 16 Nov 2026: "can be left blank or can have custom text, shows up next to a username in
# launcher, in game and in scoreboard like this [clan]Username. Ban the use of Devs and Dev clan tags and profanity
# ... Developers TekRantGaming and ZALIAS are devs of this project and should have the clan tag of Dev."). The backend
# decides who wears what: each game sends its player's tag here ({"op": "tag"}) and draws everyone's from what this
# says ({"op": "tags"}, and "tag" in the scoreboard, players and leaderboard rows), never from what another game
# claims. A tag is 2 to 4 letters or digits, checked by server/text_filter.py (the game's text_filter.h rules: Dev and
# its lookalikes, staff tags, profanity and slurs, and the tag and name read together). It is worn while its player
# holds the name (name_holder: the name check's hold, then the FESL login), and every game sends it again at its start
# and with its match's tag requests, so nothing needs keeping on disk. The team names (TEAM_OWNERS, the developers'
# accounts, which only their owners' signed games can hold) always wear Dev, whatever their game sends.
TAGS = {}  # a name, lower case -> (tag, player id)
NAME_FROM = {}  # a name, lower case -> (player id, address): the last name check that gave it (put_tag)
DEV_TAG = 'Dev'


def note_name_check(reply, pid, address):
    """A name check's answer: which player and address it gave the name to, so only they set its tag."""
    if isinstance(pid, str):
        try:
            pid = int(pid, 16) & 0xFFFFFFFF
        except ValueError:
            pid = 0
    if isinstance(reply, dict) and reply.get('name') and pid:
        if len(NAME_FROM) > 100000:
            NAME_FROM.clear()
        NAME_FROM[reply['name'].lower()] = (pid, address)
    return reply


def dev_name(name):
    """Whether this is one of the developers' names (a team name of TEAM_OWNERS)."""
    return bool(name) and team_owner(name) is not None


def tag_for(name):
    """The clan tag worn by the player under this name now ('' for none)."""
    if not isinstance(name, str) or not name:
        return ''
    if dev_name(name):
        return DEV_TAG
    held = TAGS.get(name.lower())
    if not held:
        return ''
    if name_holder(name) != held[1]:  # the name's hold ended, or another player has it now
        TAGS.pop(name.lower(), None)
        return ''
    if text_filter.tag_problem(held[0], name) == 'reserved':  # taken before it was reserved (BOT, 20 Nov 2026)
        TAGS.pop(name.lower(), None)
        return ''
    return held[0]


def with_tags(rows):
    """Rows of names ({'name': ...}) with each one's tag added where there is one (copies: the tables stay as kept)."""
    out = []
    for r in rows:
        tag = tag_for(r.get('name', ''))
        out.append(dict(r, tag=tag) if tag else r)
    return out


def put_tag(m, address):
    """A game's {"op": "tag", "name", "id", "tag"}: its player's tag, worn from now on. Only the player holding the name
    may set its tag (the same player id; for a protected name, the one signed in for it from this address)."""
    name = str(m.get('name', ''))[:15]
    tag = str(m.get('tag', '')).strip()[:16]
    try:
        pid = int(str(m.get('id', '')), 16) & 0xFFFFFFFF
    except ValueError:
        pid = 0
    acct = protected_by(name) if name else None
    if not name or not pid or name_holder(name) != pid or NAME_FROM.get(name.lower()) != (pid, address) or \
            (acct and not signed_in_for(acct, pid, address)):
        return {'op': 'tag', 'ok': False, 'why': 'not_yours', 'tag': tag_for(name),
                'text': 'Your name is not signed in yet: your clan tag is used from your next start.'}
    if dev_name(name):
        return {'op': 'tag', 'ok': True, 'tag': DEV_TAG, 'dev': True}
    why = text_filter.tag_problem(tag, name)
    if why:
        return {'op': 'tag', 'ok': False, 'why': why, 'text': text_filter.TAG_PROBLEM_TEXT[why], 'tag': tag_for(name)}
    if len(TAGS) > 50000:
        for k in [k for k, (_, p) in TAGS.items() if name_holder(k) != p]:
            del TAGS[k]
    if tag:
        TAGS[name.lower()] = (tag, pid)
    else:
        TAGS.pop(name.lower(), None)
    return {'op': 'tag', 'ok': True, 'tag': tag}


def tags_reply(m, address):
    """A game's {"op": "tags", "gid"?, "names"?, "me"?}: the tags of a server's players and of the names asked about
    (64 at most), {name: tag} for those wearing one. "me" ({"name", "id", "tag"}) sets the asker's own first (put_tag),
    so a tag is back at once after this backend restarts."""
    if isinstance(m.get('me'), dict):
        put_tag(m['me'], address)
    names = []
    g = GAMES.get(str(m.get('gid', '')))
    if g:
        names += g.get('names', [])
    if isinstance(m.get('names'), list):
        names += [str(n)[:15] for n in m['names'][:64]]
    tags = {}
    for n in names[:128]:
        tag = tag_for(n)
        if tag:
            tags[n] = tag
    return {'op': 'tags', 'tags': tags}


def tick_of(value):
    """A server's tick rate in Hz as it registered it: a whole number from 10 to 240, else 0 (not said)."""
    try:
        tick = int(value)
    except (TypeError, ValueError):
        return 0
    return tick if 10 <= tick <= 240 else 0


# The Christmas Event card (TekRantGaming, 15 Dec 2026): a server running the Christmas event is listed under its own
# card, from what its host says (gmhost.py christmas_listed), never from its name. Community servers run it too since
# 0.4.8.11 (TekRantGaming, 15 Dec 2026: "the ability for the Christmas event to be an option for community servers to
# run ... make sure ... community server's running the Christmas event, show in the server browser under the Christmas
# event"): theirs list under the card as well, once their build passes the check (never a hidden one: the listing's
# "christmas" is what lets a game take the event's look and music from a community server, comms.cpp).
# BF_COMMUNITY_EVENTS=0 takes community servers' word away again (official servers' only, as 0.4.8.10).
COMMUNITY_EVENTS = os.environ.get('BF_COMMUNITY_EVENTS', '1') == '1'


# The event tags a server's owner may give it (server.json "event_tag", manager.py tag; 18 Dec 2026): a chip on its row
# and card in the game's browser, "Event" or "Community event". Apart from "christmas", which is the event the server
# runs (its look and music in the players' games); the browser shows the owner's tag first when both are said.
EVENT_TAGS = ('event', 'community')


def christmas_said(m, official):
    """A registration's or status's "christmas": True, False, or None (not said: a host from before 15 Dec 2026)."""
    if not isinstance(m.get('christmas'), bool):
        return None
    return m['christmas'] and bool(official or COMMUNITY_EVENTS)


FILL_FIRST_SHARE = 0.75  # an official server this full lets the next empty one of its kind and region be listed


def world_is_custom(m):
    """Classic or customised (TekRantGaming, 1 Dec 2026: "if the settings have been modified, they just get listed as a
    reborn operations server"): a server's registration (or status) says its world is customised, or has day and night
    or the weather system on (gmhost.py CLASSIC_WORLD, gm_host.cpp's Custom Match). Any of the three makes it one, so a
    host that says "not customised" with either switch on is listed as Reborn Operations all the same. An event server
    (Reborn Operations, an old Night Ops or Daybreak) is listed by its event instead."""
    if m.get('event') == 'reborn_ops' or m.get('night') is True or m.get('daybreak') is True:
        return False
    return m.get('custom_world') is True or m.get('day_night') is True or m.get('weather_system') is True


PRESET_NAMES = {'classic': 'Classic', 'reborn_ops': 'Reborn Operations'}


def world_preset(m):
    """Which of the two kinds a server's registration says it runs, for a trusted host's listing: ('classic' or
    'reborn_ops', '') or ('', why not). TekRantGaming, 6 Dec 2026: "the presets are there to ensure that classic
    remains classic. But if a server operator is running reborn operations, they can also use the presets that we've
    made there, but they can also fully customize the entire thing to their liking, whilst also maintaining the trusted
    community server status" (in place of 1 Dec's "presets only", which held Reborn Operations to its shipped world too).
    Classic: not customised (world_is_custom; its host puts the original game's world back whatever it was given).
    Reborn Operations: anything else a host of 0.4.8.6 or newer can run: its rounds (Night Ops, Daybreak, daytime) with
    any cloud height, wind and cloud change rate, or a world of the host's own (Customise the world, day and night, the
    Weather switch: listed as Reborn Operations by world_is_custom), and an old Night Ops or Daybreak server. A host from
    before 0.4.8.6 says nothing of its world (no "custom_world"), so it cannot show Classic is untouched: none, until it
    updates. Server size, tickets and bots are never part of it."""
    if 'custom_world' not in m:
        return '', 'an older server package, which does not say whether its world is customised'
    if (world_is_custom(m) or m.get('event') == 'reborn_ops' or m.get('night') is True
            or m.get('daybreak') is True):
        return 'reborn_ops', ''
    return 'classic', ''


def fill_first(rows):
    """Fill one server first (1 Dec 2026, with Reborn Operations: players are few and should meet on one server): of
    the official servers (ours, not trusted community ones) of one kind (Classic or Reborn Operations) and region, an
    empty one is listed only while none of them with players has room under FILL_FIRST_SHARE; of several empty ones,
    one. Servers with players in them are always listed; bots are not players. BF_FILL_FIRST=1 turns it on.
    Off since the release of 0.4.9 (30 Dec 2026): it knows two kinds, so of five official servers with a mode each it
    hid Classic, Capture the Flag and Large Conquest behind an empty Air Superiority.
    Servers with bots and servers without are apart (TekRantGaming, 4 Dec 2026: "one with bots and one without bots for
    each of the two modes"): a server is one with bots once it has said it has any (has_bots, kept), so a no-bots
    server is never hidden behind an empty one with bots, nor the other way round."""
    if os.environ.get('BF_FILL_FIRST', '0') == '0':
        return rows
    groups = {}
    for r in rows:
        if r.get('official') and not r.get('promoted') and 'gid' in r:
            kind = 'christmas' if r.get('christmas') else \
                'reborn' if r.get('event') or r.get('night') or r.get('daybreak') else 'classic'
            bots = bool(r.get('bots') or (GAMES.get(r['gid']) or {}).get('has_bots'))
            groups.setdefault((kind, bots, r.get('region', '')), []).append(r)
    hide = set()
    for group in groups.values():
        busy = [r for r in group if r.get('players', 0) > 0]
        room = any(r['players'] < FILL_FIRST_SHARE * max(1, r.get('max_players', 1)) for r in busy)
        empty = sorted((r for r in group if r.get('players', 0) <= 0), key=lambda r: (r.get('name', ''), r['gid']))
        keep = [] if room else empty[:1]
        hide.update(r['gid'] for r in empty if r not in keep)
    return [r for r in rows if r.get('gid') not in hide] if hide else rows


def listing(g, needs_update=False):
    """A game as the server browser gets it. needs_update: a community server that has not updated to the asking
    player's version yet (Registry.needs_update); the row says so, and "version" is the server's own ('' not said)."""
    row = _listing(g)
    row['version'] = g.get('server_version', '')
    if needs_update:
        row['needs_update'] = True
    return row


def _listing(g):
    row = _listing_row(g)
    if g.get('custom_world'):
        # A customised world (world_is_custom): Reborn Operations in every game's browser and Quick Play (a game of
        # 0.4.8.6 takes "event" alone), "custom_world" saying it is the host's own world, not Night Ops or Daybreak.
        row.update({'event': 'reborn_ops', 'custom_world': True, 'times': '', 'next_time': ''})
    return row


def _listing_row(g):
    return {'gid': g['GID'], 'name': g['N'], 'address': [g['I'], g['P']], 'map': g.get('map', ''),
            'players': g['AP'], 'bots': g.get('bots', 0), 'max_players': g['MAX-PLAYERS'],
            'mode': g.get('mode', 'classic'),
            # The round's mode (0.4.9): 'conquest' the map's own, 'ctf' Capture the Flag, 'air' Air Superiority on an
            # island, 'large' Large Conquest. The game's browser writes it behind the server's kind.
            'match_mode': g.get('match_mode', 'conquest'),
            'description': g.get('description', ''), 'official': bool(g.get('official') or g.get('promoted')),
            'promoted': bool(g.get('promoted') and not g.get('official')),  # Promoted: on the Reborn tab, marked
            'next_map': g.get('next_map', ''), 'maps': g.get('maps', []), 'night': bool(g.get('night')),
            'daybreak': bool(g.get('daybreak')),
            # Reborn Operations (1 Dec 2026): the kind, its times and the next round's time ('' on other servers)
            'event': g.get('event', ''), 'times': ','.join(g.get('times', [])), 'next_time': g.get('next_time', ''),
            'region': g.get('region', ''), 'tick': g.get('tick', 0),
            # The Christmas event now (15 Dec 2026): a game from then lists it under the Christmas Event card only; an
            # older game takes it by "event" as before (the event server is a Reborn Operations one).
            'christmas': bool(g.get('christmas')) and not g.get('hidden'),
            # The stats a match there counts for: 'classic' or 'reborn' (careers.py); 'none' where nothing is recorded (its
            # counts are refused, or this backend keeps no careers): the game says so in the match.
            'counts': 'none' if career_refused(g) or not CAREERS and LAN_COUNTS == 'no' else career_kind(g),
            # The owner's event tag (18 Dec 2026, manager.py tag): "event" or "community", '' none. A game before
            # 0.4.8.12 does not read it and lists the server as before. Never a hidden server's, as for christmas.
            'event_tag': '' if g.get('hidden') else g.get('event_tag', ''),
            'queue': len(queue_line(g['GID'])),  # players waiting for a place (0.4.7.4)
            # Pinned at the top of the browser (manager.py pin, 18 Dec 2026): its line for the players, and when the pin
            # ends (UTC epoch seconds, 0 not said). A game before 0.4.8.12 does not read them.
            'pinned': bool(g.get('pinned')) and not g.get('hidden'), 'pin_note': g.get('pin_note', '') if g.get('pinned') else '',
            'pin_until': int(g.get('pin_until', 0) or 0) if g.get('pinned') else 0}


def public(g):
    """A game's fields without our own bookkeeping."""
    return {k: v for k, v in g.items()
            if k not in ('host', 'gmhost', 'XNKID', 'XNKEY', 'XNADDR', 'map', 'mode', 'night', 'daybreak', 'region', 'tick',
                         'event', 'times', 'next_time',
                         'server_version', 'local', 'hidden', 'hidden_why', 'match_mode', 'counts_as', 'from', 'host_key', 'build_digest', 'promoted',
                         'status_at', 'bots', 'has_bots', 'preset', 'preset_why', 'trust_paused', 'trust_said',
                         'pinned', 'pin_note', 'pin_until', 'event_tag')}


async def http_client(reader, writer, log):
    """The game's HTTP requests (EA's editorial news, easo.ea.com, reached at the second LIVE service's address)."""
    peer = '%s:%d' % writer.get_extra_info('peername')[:2]
    try:
        head = await asyncio.wait_for(reader.readuntil(b'\r\n\r\n'), 10)
        text = head.decode('latin-1').strip()
        line = '%s %s HTTP %s' % (time.strftime('%H:%M:%S'), peer, text.replace('\r\n', ' | '))
        log.write(line + '\n')
        log.flush()
        path = text.split(' ')[1] if ' ' in text else ''
        if path.endswith('/ticker-xenon.xml'):
            # The client checks for a UTF-8 byte order mark and "<?xml" in the first 8 bytes (else it retries in
            # 60 s), then reads <ticker><lang id="..."><item>text</item>...</lang></ticker> for its language.
            status, kind = b'200 OK', b'text/xml'
            body = (b'\xef\xbb\xbf<?xml version="1.0" encoding="UTF-8"?>\n<ticker>\n  <lang id="en-US">\n'
                    b'    <item>Local test server</item>\n  </lang>\n</ticker>\n')
        else:
            status, kind, body = b'404 Not Found', b'text/plain', b'Not found'
        style = os.environ.get('BF_HTTP_STYLE', '11')  # experiments with the reply format
        if style == '10':  # HTTP/1.0, no Connection header
            head_out = b'HTTP/1.0 %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n\r\n' % (status, kind, len(body))
        elif style == 'nolen':  # HTTP/1.0, the close ends the body
            head_out = b'HTTP/1.0 %s\r\nContent-Type: %s\r\n\r\n' % (status, kind)
        else:
            head_out = (b'HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %d\r\nConnection: close\r\n\r\n'
                        % (status, kind, len(body)))
        writer.write(head_out + body)
        await writer.drain()
    except (asyncio.IncompleteReadError, asyncio.TimeoutError, ConnectionError, asyncio.LimitOverrunError):
        pass
    finally:
        writer.close()


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--host', default='127.0.0.1')
    ap.add_argument('--port', type=int, default=18241, help='FESL port')
    ap.add_argument('--theater-host', default='127.0.0.1')
    ap.add_argument('--lan', action='store_true',
                    help="LAN only mode (a server package's own backend): each player gets the address of this "
                         "machine it can reach: the one it connected to when it is on this machine or network, "
                         "else --theater-host (the public address)")
    ap.add_argument('--theater-port', type=int, default=18246)
    ap.add_argument('--check-servers', default='',
                    help="the official builds' manifests (a folder of *.json): list only community servers that run "
                         'one (ServerCheck); the others are Direct connect only')
    ap.add_argument('--blocked-file', default='', help='with --check-servers: hosts never listed (ServerCheck)')
    ap.add_argument('--promoted-file', default='',
                    help='community servers listed with the official ones, by host key (Promoted; manager.py promote)')
    ap.add_argument('--pinned-file', default='',
                    help='servers pinned to the top of the browser, for an event or a community night (Pinned; '
                         'manager.py pin)')
    ap.add_argument('--login-delay', type=float, default=2.0, help='seconds before the login reply')
    # Off by default: with our HTTP reply the client never finishes the ticker request (docs/01-online-flow.md).
    ap.add_argument('--http-port', type=int, default=0, help='HTTP port for the news ticker (0: off)')
    ap.add_argument('--game', action='append', default=[], metavar='HOST:PORT',
                    help='list a dedicated server (bf1943.exe --server --cl=-dedicated) for Quick Match')
    # The client's own local EGEG (sub_824B03F8) sends these two: no tunnel key, no game UID.
    ap.add_argument('--ekey', default='NOENCYRPTIONKEY', help="EGEG's tunnel key (the client's spelling)")
    ap.add_argument('--list-private', action='store_true',
                    help='Quick Match also offers private games a client hosts (join tests)')
    ap.add_argument('--no-create', action='store_true',
                    help='Quick Match never asks a client to host (only --game servers and hosted games)')
    ap.add_argument('--dedicated', action='append', default=[], metavar='GWHOST:GWPORT=SERVERHOST:SERVERPORT',
                    help='list a dedicated server behind our GameManager host (server/gmhost.py): joiners link to '
                         'GWHOST:GWPORT, game packets go on to the server at SERVERHOST:SERVERPORT (UDP 1003)')
    ap.add_argument('--registry-host', default='', help='where dedicated servers register (default: --host)')
    ap.add_argument('--registry-port', type=int, default=18250, help='server registry port (0: off)')
    ap.add_argument('--official-key-file', default='',
                    help='official.key: servers registering with a code from it are official (TekRantGaming only)')
    ap.add_argument('--version-feed', default='',
                    help="the version gate: players need the newest release of this feed (a GitHub releases/latest "
                         "API address, the one the game's updater reads)")
    ap.add_argument('--version-feed-every', type=float, default=300.0, help='seconds between two looks at the feed')
    ap.add_argument('--required-version', default='',
                    help='the version gate: players need this version (in place of --version-feed)')
    ap.add_argument('--maintenance-file', default='',
                    help='maintenance mode: a file the server manager writes (manager.py maintenance); while it is on, '
                         'new joins are refused with its text (maintenance_now)')
    ap.add_argument('--network-bans', default='',
                    help="the Reborn network's ban list (the official manager's network_bans.json; server/bans.py): "
                         'read again when it changes')
    ap.add_argument('--bot-data', default='',
                    help="the shared bot data's folder (botdata.py): the official servers' hand-offs and the merged "
                         "set; needs --official-key-file (empty: off)")
    ap.add_argument('--bot-data-every', type=float, default=600.0,
                    help='seconds between two merges of the bot data (only when something came in)')
    ap.add_argument('--log', default='runs/plasma.log')
    ap.add_argument('--leaderboard', default='', help='unused since 0.4.8.13 (--careers)')
    ap.add_argument('--careers', default='',
                    help="the players' careers, Classic and Reborn (careers.py, one SQLite file; empty: not kept here)")
    ap.add_argument('--careers-main', default='', help="a LAN backend: the main backend's registry (host:port) its servers "
                    'send the careers to, so the players are told when it cannot be reached')
    ap.add_argument('--careers-second', default='',
                    help='a folder for a second copy of every backup of the careers (career_backup.py): another disk')
    ap.add_argument('--careers-backup-every', type=float, default=3600.0, help='seconds between two backups of the careers')
    ap.add_argument('--career-archive', default='',
                    help='our copy of the original records players can claim (tools/stats_archive_import.py; empty: no claims)')
    ap.add_argument('--player-stats', default='', help='unused since 0.4.8.13 (--careers)')
    ap.add_argument('--player-stats-from', default='', help='unused since 0.4.8.13')
    ap.add_argument('--accounts', default='',
                    help="a file keeping the players' accounts (Protect your name: protected names and progress)")
    ap.add_argument('--team-names', default='',
                    help='a JSON file of team names ({"owners": [...], "left_free": [...]}, as TEAM_OWNERS) in place of '
                         'the built in ones (tests)')
    ap.add_argument('--accounts-save-every', type=float, default=30.0,
                    help='seconds between two writes of the accounts file (only when something changed)')
    ap.add_argument('--stats', default='',
                    help="a file keeping the website's totals (server/stats.py: players who joined a match, by month, "
                         "and hours played; totals only, ids kept hashed)")
    ap.add_argument('--stats-save-every', type=float, default=30.0,
                    help='seconds between two writes of the stats file (only when something changed)')
    ap.add_argument('--seconds', type=int, default=0, help='stop after this many seconds (0: run until stopped)')
    ap.add_argument('--stop-on-stdin-eof', action='store_true', help='stop when the launcher closes its input pipe')
    args = ap.parse_args()
    global ACCOUNTS_FILE
    ACCOUNTS_FILE = args.accounts or None
    vault, healed = None, []
    if args.careers:
        import career_backup  # (sqlite3: only the main backend needs it)
        vault = career_backup.Vault(args.careers, args.accounts, args.careers_second, healed.append)
        try:
            vault.heal()  # a damaged database or accounts file comes from the newest good backup, before it is opened
        except (OSError, career_backup.Bad) as e:
            healed.append('careers: THE FILES COULD NOT BE LOOKED AT: %r' % e)
    if ACCOUNTS_FILE and os.path.exists(ACCOUNTS_FILE):
        load_accounts(ACCOUNTS_FILE)
    if args.team_names:
        with open(args.team_names, encoding='utf-8') as f:
            team = json.load(f)
        set_team_names(team.get('owners', []), team.get('left_free', TEAM_NAMES_LEFT_FREE))
    keep_team_names()
    STATS.path = args.stats or None
    STATS.load()
    global CAREERS
    for n, address in enumerate(args.game, 1):
        host, port = address.rsplit(':', 1)
        GAMES[str(n)] = {'GID': str(n), 'LID': '1', 'I': host, 'P': int(port), 'HU': n, 'HN': 'bf1943-server-%d' % n,
                         'N': 'Local server %d' % n, 'TYPE': 'G', 'JOIN': 'O', 'MAX-PLAYERS': 24, 'AP': 0,
                         'UGID': 'NOGUID', 'B-version': 'RETAIL429432', 'B-U-type': 'RANKED'}
    with open(args.log, 'a') as log:
        for n, spec in enumerate(args.dedicated, len(args.game) + 1):
            gw, srv = spec.split('=')
            gw_host, gw_port = gw.rsplit(':', 1)
            srv_host, srv_port = srv.rsplit(':', 1)
            uid, name = 900 + n, 'Dedicated server %d' % n
            host = await gmhost.start((gw_host, int(gw_port)), (srv_host, int(srv_port)), uid,
                                      next(TheaterClient.pids), name, log)
            GAMES[str(n)] = {'GID': str(n), 'LID': '1', 'I': gw_host, 'P': int(gw_port), 'HU': uid, 'HN': name,
                             'N': name, 'TYPE': 'G', 'JOIN': 'O', 'MAX-PLAYERS': 24, 'AP': 0, 'UGID': 'NOGUID',
                             'B-version': 'RETAIL429432', 'B-U-type': 'RANKED', 'gmhost': host,
                             'XNADDR': base64.b64encode(gmhost.xnaddr(gw_host)).decode(),
                             'XNKID': base64.b64encode(os.urandom(8)).decode(),
                             'XNKEY': base64.b64encode(os.urandom(16)).decode()}
        fesl = await asyncio.start_server(lambda r, w: Client(r, w, args, log).run(), args.host, args.port)
        theater = await asyncio.start_server(lambda r, w: TheaterClient(r, w, args, log).run(), args.host,
                                             args.theater_port)
        log.write('%s FESL on %s:%d, Theater on %s:%d\n' % (time.strftime('%H:%M:%S'), args.host, args.port,
                                                          args.host, args.theater_port))
        log.flush()
        servers = [fesl, theater]
        if args.registry_port:
            registry = Registry(log, args)
            servers.append(await asyncio.start_server(registry.client, args.registry_host or args.host,
                                                      args.registry_port))
            log.write('%s server registry on %s:%d\n' % (time.strftime('%H:%M:%S'), args.registry_host or args.host,
                                                          args.registry_port))
            if registry.check:
                registry.check.reload()
                asyncio.get_running_loop().create_task(registry.check.watch())
            if registry.bot_data:
                asyncio.get_running_loop().create_task(registry.bot_data.run())
        if args.http_port:
            servers.append(await asyncio.start_server(lambda r, w: http_client(r, w, log), args.host, args.http_port))
            log.write('%s HTTP on %s:%d\n' % (time.strftime('%H:%M:%S'), args.host, args.http_port))
        def gate_note(text):
            log.write('%s %s\n' % (time.strftime('%H:%M:%S'), text))
            log.flush()
        feed_task = None
        if args.maintenance_file:
            MAINTENANCE.update(file=args.maintenance_file, note={'said': None, 'say': gate_note})
            maintenance_now()
        bans_task = None
        if args.network_bans:
            NETWORK_BANS[0] = bans.BanList(args.network_bans, gate_note, network=True)
            gate_note('network bans: %d entries (%s)' % (len(NETWORK_BANS[0].entries), args.network_bans))
            bans_task = asyncio.ensure_future(watch_network_bans(gate_note))
        accounts_task = asyncio.ensure_future(keep_accounts_saved(max(0.5, args.accounts_save_every)))
        stats_task = asyncio.ensure_future(keep_stats_saved(max(0.5, args.stats_save_every)))
        async def main_reached():
            global LAN_COUNTS, LAN_NOW
            host, _, port = args.careers_main.rpartition(':')
            while True:
                try:
                    r, w = await asyncio.wait_for(asyncio.open_connection(host, int(port)), 5)
                    try:
                        w.write(b'{"op": "career_link", "name": "LAN backend"}\n')
                        said = json.loads(await asyncio.wait_for(r.readline(), 5) or b'{}')
                    finally:
                        w.close()
                    LAN_COUNTS = 'yes' if said.get('ok') else 'later'
                    LAN_NOW = int(said['now']) - time.time() if 'now' in said else None
                except (OSError, ValueError, TypeError, AttributeError, asyncio.TimeoutError):
                    LAN_COUNTS = 'later'
                await asyncio.sleep(30)
        reach_task = asyncio.ensure_future(main_reached()) if args.careers_main and not args.careers else None
        careers_task = None
        if args.careers:
            global ed25519
            import career_desk  # (sqlite3: only the main backend needs it)
            import ed25519

        def careers_open():
            """The careers' database opened. One that does not open is no reason for nobody to play: tried again every minute, and
            the servers keep what is earned meanwhile."""
            global CAREERS
            try:
                desk = CAREERS or career_desk.Desk(args.careers, args.career_archive, gate_note)
                if CAREERS:
                    desk.open()
                with desk.c.step():  # (one write to the disk for all of them)
                    for acct in ACCOUNTS.values():
                        if acct.get('name'):
                            desk.protected(acct['key'], acct['name'])
                CAREERS = desk
            except Exception as e:
                gate_note('careers: THE DATABASE DOES NOT OPEN: %r' % e)
        if args.careers:
            careers_open()

        def careers_restore(name=''):
            """The database as in a backup, while the backend runs: nothing else happens meanwhile."""
            try:
                return vault.restore(name, close=CAREERS.c.close if CAREERS else lambda: None)
            finally:
                try:
                    CAREERS.c.db.execute('select 1')
                except Exception:  # closed for it: whatever is there now is opened
                    careers_open()

        async def careers_kept():
            """A checked backup now and every hour, a restore when a person asks for one (career_backup.py), and once a day
            what waited too long goes."""
            backup_at = daily_at = 0
            opened_at = tidy_at = time.monotonic()
            looked_at = -600.0
            while True:
                try:
                    request = vault.asked()
                    if request:
                        try:
                            ok, text = True, careers_restore(str(request.get('name') or ''))
                        except career_backup.Bad as e:
                            ok, text = False, str(e)
                        gate_note('careers: %s: %s' % ('RESTORED on request' if ok else 'a restore was asked for and not done', text))
                        vault.told(request, ok, text)
                    now = time.monotonic()
                    if not CAREERS:
                        if now - opened_at >= 60:
                            opened_at = now
                            careers_open()
                        await asyncio.sleep(1)
                        continue
                    if backup_at and CAREERS_WRONG[0] and now - backup_at >= 30 and now - looked_at >= 600:
                        CAREERS_WRONG[0], backup_at, looked_at = 0.0, 0, now  # it failed a question: looked at now, not in an hour
                    if not backup_at or now - backup_at >= args.careers_backup_every:
                        backup_at = now
                        try:
                            name = await asyncio.to_thread(vault.make)
                            gate_note('careers: backup %s made' % name)
                        except career_backup.Bad as e:
                            gate_note('careers: THE BACKUP FAILED: %s' % e)
                            wrong = await asyncio.to_thread(career_backup.damage, vault.careers)
                            if wrong:
                                gate_note('careers: THE DATABASE IS DAMAGED: %s' % wrong)
                                gate_note('careers: RESTORED: ' + careers_restore())
                    if now - tidy_at >= 60:  # (claims and sign ins, on a day without a match)
                        tidy_at = now
                        await careers_on_disk()
                    if not daily_at or now - daily_at >= 86400:
                        daily_at = now
                        CAREERS.daily()
                except Exception as e:  # never the end of the backups
                    gate_note('careers: the upkeep stumbled: %r' % e)
                await asyncio.sleep(1)
        for text in healed:
            gate_note(text)
        if vault:
            vault.note = gate_note
            careers_task = asyncio.ensure_future(careers_kept())
        gate_note('careers: %s%s' % (args.careers or 'not kept here',
                                     ', original records can be claimed' if CAREERS and CAREERS.c.archive else ''))
        log.write('%s accounts: %d%s\n' % (time.strftime('%H:%M:%S'), len(ACCOUNTS),
                                             ' (%s)' % ACCOUNTS_FILE if ACCOUNTS_FILE else ' (kept in memory only)'))
        log.write('%s team names: %s\n' % (time.strftime('%H:%M:%S'),
                                           ', '.join(o['owner'] for o in TEAM['owners']) or 'none'))
        t = STATS.totals()
        log.write('%s stats: %d players, %d this month, %d hours%s\n' % (
            time.strftime('%H:%M:%S'), t['players'], t['players_month'], t['hours'],
            ' (%s)' % STATS.path if STATS.path else ' (kept in memory only)'))
        if args.required_version:
            VERSION_GATE.update(required=args.required_version.lstrip('vV'), platforms=None, source='--required-version')
            gate_note('version gate: players need v%s (--required-version)' % VERSION_GATE['required'])
        elif args.version_feed:
            feed_task = asyncio.ensure_future(watch_feed(args.version_feed, max(5.0, args.version_feed_every), gate_note))
        else:
            gate_note('version gate: off (no --version-feed, no --required-version)')
        if args.seconds:
            await asyncio.sleep(args.seconds)
        elif args.stop_on_stdin_eof:
            await asyncio.to_thread(sys.stdin.buffer.read)
        else:
            await asyncio.gather(*(srv.serve_forever() for srv in servers))
        if feed_task:
            feed_task.cancel()
        if bans_task:
            bans_task.cancel()
        accounts_task.cancel()
        stats_task.cancel()
        for t in (careers_task, reach_task):
            if t:
                t.cancel()
        save_accounts()
        STATS.save()
        if CAREERS:
            CAREERS.c.close()


def run():
    """main, and a last word about how it ended in the output (the manager's logs/backend.out). On 31 December 2026 the
    official backend ended after seven hours and nothing said why. faulthandler writes where every thread was when the
    program itself faults, which no try sees. An end without a word here came from outside, and the manager has its code."""
    def say(words):
        if sys.stderr:  # none under pythonw without an output
            sys.stderr.write('%s backend: %s\n' % (time.strftime('%Y-%m-%d %H:%M:%S'), words))
            sys.stderr.flush()
    if sys.stderr:
        faulthandler.enable()
    begun = time.monotonic()
    say('starts, program %d' % os.getpid())
    how = 'its work is done'
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        how = 'asked to stop'
        raise
    except SystemExit as e:
        how = 'it left by itself: %s' % e
        raise
    except BaseException as e:
        how = '%s: %s' % (type(e).__name__, e)
        if sys.stderr:
            traceback.print_exc()
        raise SystemExit(70)
    finally:
        say('ends after %d min: %s' % ((time.monotonic() - begun) / 60, how))


if __name__ == '__main__':
    run()
