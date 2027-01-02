"""GameManager host for a dedicated server: the part of EA's online layer a console host runs, written for our
own server package. Clients join a game the backend lists; their GameManager links to this host over EA's tunnel,
gets the roster and join messages, and then sends the game's own packets over that link. We pass those packets to
a dedicated server (bf1943.exe --server --cl=-dedicated, UDP 1003) and send its replies back the same way.

Layers, outermost first (see docs/02-dedicated-server-join.md):
  tunnel      u16 length, then u16 per sub packet (length << 4 | port index), then the sub packets. Port index 7
              is control (u8 0, u32 sender id, u8 bound), 1 is the GameManager link, 0 is voice (ignored here).
  link        u32 seq, u32 ack, then data. seq 1 INIT (ack field: the connection id), 2 CONN, 0x80 to 0xFF
              unreliable, 0x100 and up reliable. The seq's top nibble counts older payloads appended for
              redundancy, each followed by its size byte (payload for seq - k at index k).
  game link   data, then 10 sync bytes when the kind byte has 0x40, then the kind byte: 6 a stream message, 7 a
              datagram. SendData (sub_824A78A0) puts a flag byte first: 1 for GameManager's own messages.
  GameManager message type byte (0x80 + type), then fields. Integers are big endian with the sign bit flipped
              (value + 0x80, + 0x8000, + 0x80000000); strings are an i32 length and the bytes.
"""
import asyncio
import contextlib
import hashlib
import hmac
import json
import math
import os
import random
import re
import socket
import struct
import sys
import time

if os.path.dirname(os.path.abspath(__file__)) not in sys.path:  # -I leaves the script's folder out (bans.py)
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

CONTROL, LINK, VOICE = 7, 1, 0
INIT, CONN, UNREL, DATA = 1, 2, 0x80, 0x100
KIND_STREAM, KIND_DATAGRAM, KIND_SYNC = 6, 7, 0x40
RESEND_SECONDS = 0.3
# At most this many clients that have not joined at a time (GameHost.packet: who gives way to a new one), at most this
# many of them from one address, and at most this many log lines in 10 s.
MAX_LINKING = 64
MAX_LINKING_PER_IP = 8
NOTE_BUDGET = 200
# A game's tunnel datagram carries a few sub packets (one to three in every capture we have); one that would need more
# heads than this is not a game's and is passed over.
MAX_HEADS = 64
# Lists of players sent on are cut at this (server sizes: the game's own 24, then 32 and 64; docs/SERVER-SIZES.md).
MOST_PLAYERS = 128


PING, PROBE, PONG = b'BF43PING', b'BF43PRBE', b'BF43PONG'
COMMS = b'BF43COMM'  # our voice and text chat (Comms below), from the game's own comms socket, never a game packet


def dev_net_delay():
    """Tests only: BF_DEV_NET_DELAY=<ms>[,<jitter ms>] holds every game datagram between a client and the dedicated
    server that long each way, plus up to the jitter, in order: a remote server's latency on one PC (TekRantGaming's 0.1.26
    play test on the official server showed vehicle judder the local tests did not). Unset (the official servers),
    nothing waits."""
    try:
        parts = [float(x) / 1000.0 for x in os.environ.get('BF_DEV_NET_DELAY', '').split(',') if x.strip()]
    except ValueError:
        parts = []
    return (parts + [0.0, 0.0])[:2]


DEV_DELAY, DEV_JITTER = dev_net_delay()


def dev_net_delay_for():
    """Tests only: BF_DEV_NET_DELAY_FOR=<ip>=<ms>[;<ip>=<ms>...] holds one client's game datagrams (by its address)
    that long each way instead of BF_DEV_NET_DELAY's: players at different distances in one test (the scoreboards'
    ping, 20 Nov 2026)."""
    out = {}
    for part in os.environ.get('BF_DEV_NET_DELAY_FOR', '').split(';'):
        ip, _, ms = part.partition('=')
        try:
            out[ip.strip()] = (float(ms) / 1000.0, 0.0)
        except ValueError:
            pass
    return out


DEV_DELAY_FOR = dev_net_delay_for()


def dev_delay(ip):
    """The test delay each way (and jitter) for a client at that address: (0, 0) unless a test sets one."""
    return DEV_DELAY_FOR.get(ip, (DEV_DELAY, DEV_JITTER))


class Held:
    """One direction's datagrams held a test's delay plus up to its jitter (dev_delay), sent in the order they came."""

    def __init__(self, delay=None):
        self.last = 0.0
        self.delay, self.jitter = delay if delay is not None else (DEV_DELAY, DEV_JITTER)

    def send(self, fn, *args):
        if not self.delay and not self.jitter:
            fn(*args)
            return
        loop = asyncio.get_running_loop()
        self.last = max(loop.time() + self.delay + random.random() * self.jitter, self.last)
        loop.call_at(self.last, fn, *args)


def udp_socket(address):
    """A UDP socket bound to address that ignores Windows' unreachable reports. Windows answers an ICMP port
    unreachable for an earlier send (a player whose game closed) by failing the socket's next receive with
    WSAECONNRESET; asyncio's Proactor loop then calls error_received and never reads that socket again, so one player
    who quit uncleanly left the host deaf to everyone, rejoining included (TekRantGaming's list of 9 Nov 2026, item 6)."""
    sock = socket.socket(socket.AF_INET6 if ':' in address[0] else socket.AF_INET, socket.SOCK_DGRAM)
    if sys.platform == 'win32':
        import ctypes
        from ctypes import wintypes
        ioctl = ctypes.WinDLL('ws2_32').WSAIoctl
        ioctl.argtypes = [ctypes.c_size_t, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p,
                          wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p, ctypes.c_void_p]
        off, got = wintypes.BOOL(False), wintypes.DWORD()
        for code in (0x9800000C, 0x9800000F):  # SIO_UDP_CONNRESET, SIO_UDP_NETRESET (TTL expired)
            ioctl(sock.fileno(), code, ctypes.byref(off), ctypes.sizeof(off), None, 0, ctypes.byref(got), None, None)
    sock.bind(address)
    return sock


def read_again(transport):
    """After a receive error asyncio's Proactor loop (Windows) stops reading that datagram socket for good; start it
    again. The socket above should never get one; this keeps a host joinable if some other error does."""
    if transport and not transport.is_closing() and getattr(transport, '_read_fut', 0) is None \
            and hasattr(transport, '_loop_reading'):
        transport._loop_reading()


def official_code(key, name, stamp=None, nonce=None):
    """The proof an official server sends when it registers: HMAC SHA256 of the time, a random value and its name
    under the official key (official.key, TekRantGaming's own; never in git or a download). The backend takes a code once and
    only within two minutes of its time."""
    import hashlib
    import hmac
    stamp = int(time.time()) if stamp is None else int(stamp)
    nonce = os.urandom(8).hex() if nonce is None else nonce
    mac = hmac.new(key, ('%d:%s:%s' % (stamp, nonce, name)).encode('utf-8'), hashlib.sha256).hexdigest()
    return {'stamp': stamp, 'nonce': nonce, 'mac': mac}


# ---- The build check (16 Nov 2026: a community server listed through our backend ran a modified build with bots; the
# backend now lists a community server only when the package it runs is an official build, else it is hidden from the
# list and Quick Match and joined by Direct connect only). The server package's program files are hashed here and the
# backend compares their digest with the official one for that version (tools/build_manifest.py writes it at a
# release). Only our own files: never the player's game files. Official servers prove themselves with official.key.

BUILD_FOLDERS = ('bin', 'server', 'python')
# Files an older official package had and a later one dropped: an update in place leaves them, so they are not counted.
# Hotfix 0.4.8.3: also SDK v0.10's runtime, which an older manager's update leaves beside SDK v0.11's (manager.py
# RETIRED_PROGRAM_FILES removes them; the main backend hid every community server updated from 0.4.8 to 0.4.8.2).
RETIRED_FILES = ('bin/amd_fidelityfx_vk.dll', 'bin/rexruntime.dll', 'bin/rexgpu-bfnative.dll', 'bin/librexruntime.so',
                 'bin/librexgpu-bfnative.so')
# Crash dumps a Linux kernel wrote as plain files into the server's working folder (bin/) when its core_pattern is a
# file name ("core", "core.%p"; Debian's default): never package files, so never counted (27 Nov 2026, a community
# host: a 7.2 GB bin/core made every start hash it for 30 s and then fail the official check). Found ones are listed.
CORE_FILE = re.compile(r'^(core|vgcore)(\.[0-9]+)?$')
STRAY_CORES = []


def build_files(root):
    """{path relative to the package: SHA-256} of every program file in the package (bin, server, python), without
    Python's own caches (made while it runs)."""
    import hashlib
    files = {}
    for sub in BUILD_FOLDERS:
        for base, dirs, names in os.walk(os.path.join(root, sub)):
            dirs[:] = sorted(d for d in dirs if d != '__pycache__')
            for n in sorted(names):
                # Python's caches; an update's files moved aside while in use (manager.py, removed at a later start)
                if n.endswith(('.pyc', '.pyo', '.old')):
                    continue
                path = os.path.join(base, n)
                if os.path.relpath(path, root).replace(os.sep, '/') in RETIRED_FILES:
                    continue
                if CORE_FILE.match(n):
                    with contextlib.suppress(OSError):
                        STRAY_CORES.append((os.path.relpath(path, root).replace(os.sep, '/'), os.path.getsize(path)))
                    continue
                h = hashlib.sha256()
                with open(path, 'rb') as f:
                    for block in iter(lambda: f.read(1 << 20), b''):
                        h.update(block)
                files[os.path.relpath(path, root).replace(os.sep, '/')] = h.hexdigest()
    return files


def music_check(official, root=None):
    """What music this host may stream to its players (the Christmas event's, Community Night's; 0.4.8.11): an official
    server any; a community server only the package's own event music (server/event: the boss fight's and the Wake
    Island light show's), which the backend's build check counts (BUILD_FOLDERS), so a community host can never push
    other audio to players. The game takes a community server's event at all only when the main backend lists it as
    running the event, which a server that fails the check never is (plasma.py, comms.cpp JoinedEvent)."""
    if official:
        return lambda path: True
    folder = os.path.normcase(os.path.realpath(os.path.join(root or package_root(), 'server', 'event')))

    def allowed(path):
        try:
            real = os.path.normcase(os.path.realpath(path))
        except (OSError, ValueError):
            return False
        return os.path.dirname(real) == folder
    return allowed


def build_digest(files):
    """One SHA-256 over every file's path and hash, in path order: the same from the package and from its manifest."""
    import hashlib
    h = hashlib.sha256()
    for path in sorted(files):
        h.update(('%s\0%s\n' % (path, files[path])).encode('utf-8'))
    return h.hexdigest()


def package_root():
    return os.path.abspath(os.environ.get('BF_SERVER_ROOT') or os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def build_report(root=None):
    """What a registration says of its build: the package's version and platform and the digest of its files."""
    root = root or package_root()
    try:
        with open(os.path.join(root, 'version.txt'), encoding='utf-8') as f:
            version = (f.read().strip().splitlines() or [''])[0].strip()
    except OSError:
        version = ''
    files = build_files(root)
    return {'version': version, 'platform': 'windows' if os.name == 'nt' else 'linux', 'digest': build_digest(files),
            'files': len(files)}


def host_key_seed(path):
    """This host's own key (32 random bytes, made once in the data folder by the manager): the backend knows a host
    by it whatever its address. Never sent; the backend gets the public key and a signature."""
    with open(path, 'rb') as f:
        seed = bytes.fromhex(f.read().decode('ascii').strip())
    if len(seed) != 32:
        raise ValueError('the host key is not 32 bytes: %s' % path)
    return seed


def host_proof(seed, name, digest):
    """The host key's signature over this registration's name and build digest, with a random value."""
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:  # python -I leaves the script's own folder out
        sys.path.insert(0, here)
    import ed25519
    nonce = os.urandom(8).hex()
    text = 'bf1943-register|%s|%s|%s' % (nonce, digest, name)
    return {'key': ed25519.public_key(seed).hex(), 'text': text, 'sig': ed25519.sign(seed, text.encode('utf-8')).hex()}


def read_key(path):
    with open(path, 'rb') as f:
        key = f.read().strip()
    if len(key) < 32:
        raise ValueError('the official key is too short: %s' % path)
    return key


# ---- Network broadcasts (TekRantGaming, 16 Nov 2026: "send the broadcast messages that are sent to the official servers
# to all community servers ... More than likely, it will only be sending messages through the official servers, but
# there can be times where I might need to broadcast to the whole player base"). The official manager signs a message
# with a key made from official.key (broadcast_seed); the main backend checks it and passes it to every server
# registered with it, official ones only (the default) or everyone, over each server's registry connection; each host
# checks it again before its players see it. A host that cannot check it (no key known, a wrong signature, too old,
# seen before, too many) drops it. Hosts from before network broadcasts ignore the message (an op they do not know).
#
#   signed: "bf1943-broadcast|1|<id>|<issued>|<expires>|<scope>|<kind>|<seconds>|<text>"   (Ed25519, hex "sig")
#   scope "official" (official servers only) or "everyone"; kind as BROADCAST_KINDS; seconds on screen 3 to 30;
#   issued and expires in UTC seconds, expires at most 5 minutes after issued; the id 16 hex digits, used once.
#
# The public key community hosts check against: printed by "manager.py broadcast-key" on the official machine (it
# reads official.key there). Until it is written here, community servers show no network broadcast at all; official
# servers make it themselves from their own official.key. Tests only: BF_DEV_BROADCAST_KEY=<public key hex>.
OFFICIAL_BROADCAST_KEYS = ('6884b20490087ce70141d7c944d7ded67ef10718bd5aaff3ad96b8bbf0811822',)
NETWORK_SCOPES = ('official', 'everyone')
NETWORK_TEXT_MAX = 200        # characters, as every broadcast
NETWORK_LIFE = 60             # seconds a signed message is good for after it is made (the manager's)
NETWORK_LIFE_MAX = 300        # the longest a host takes
NETWORK_CLOCK_SLACK = 60      # seconds a host's clock may differ from the official machine's
NETWORK_PER_MINUTE = 6        # at most this many in any minute (the backend and each host)


def broadcast_seed(official_key):
    """The network broadcast signing key (an Ed25519 seed), made from official.key: only the official machine has it."""
    import hashlib
    import hmac
    return hmac.new(official_key, b'bf1943 network broadcast signing key 1', hashlib.sha256).digest()


def _ed25519():
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:  # python -I leaves the script's own folder out
        sys.path.insert(0, here)
    import ed25519
    return ed25519


def broadcast_public(official_key):
    return _ed25519().public_key(broadcast_seed(official_key)).hex()


def clean_broadcast_text(value):
    """A broadcast's text as every host sends it: printable, single spaces, at most NETWORK_TEXT_MAX characters."""
    return ' '.join(''.join(c if c.isprintable() else ' ' for c in str(value)).split())[:NETWORK_TEXT_MAX]


def sign_network(official_key, scope, kind, text_, seconds=10, now=None, life=NETWORK_LIFE, op='network_broadcast'):
    """The signed network broadcast the official manager hands to the main backend."""
    now = int(time.time() if now is None else now)
    signed = 'bf1943-broadcast|1|%s|%d|%d|%s|%s|%d|%s' % (os.urandom(8).hex(), now, now + int(life), scope, kind,
                                                         int(seconds), clean_broadcast_text(text_))
    return {'op': op, 'signed': signed, 'sig': _ed25519().sign(broadcast_seed(official_key), signed.encode('utf-8')).hex()}


def sign_admin(official_key, what, now=None):
    """A question only the official manager may ask the main backend (the community servers' host keys)."""
    now = int(time.time() if now is None else now)
    signed = 'bf1943-admin|1|%s|%d|%s' % (os.urandom(8).hex(), now, what)
    return {'op': 'admin', 'signed': signed, 'sig': _ed25519().sign(broadcast_seed(official_key), signed.encode('utf-8')).hex()}


def trusted_broadcast_keys(official_key=None):
    """The public keys a network broadcast may be signed with, on this host."""
    keys = [k.lower() for k in OFFICIAL_BROADCAST_KEYS]
    keys += [k.strip().lower() for k in os.environ.get('BF_DEV_BROADCAST_KEY', '').split(',') if k.strip()]
    if official_key:
        keys.append(broadcast_public(official_key))
    return [k for k in keys if len(k) == 64]


class NetworkCheck:
    """Checks signed network broadcasts and admin questions: the signature against the trusted keys, the time, an id
    used once, and how many came in the last minute."""

    def __init__(self, keys, per_minute=NETWORK_PER_MINUTE):
        self.keys = []
        for k in keys:
            try:
                self.keys.append(bytes.fromhex(k))
            except ValueError:
                pass
        self.per_minute = per_minute
        self.seen = {}     # id -> time it can be forgotten
        self.times = []    # when the last ones were taken

    def _signature(self, m, prefix):
        signed, sig = m.get('signed'), m.get('sig')
        if not isinstance(signed, str) or not isinstance(sig, str) or len(signed) > 1024 or not signed.startswith(prefix):
            return 'not a signed message'
        if not self.keys:
            return 'no official broadcast key is known to this host'
        try:
            raw = bytes.fromhex(sig)
        except ValueError:
            return 'a signature that is not hex'
        ed = _ed25519()
        if len(raw) != 64 or not any(ed.verify(k, signed.encode('utf-8'), raw) for k in self.keys):
            return 'the signature does not check (not from the official machine)'
        return ''

    def _fresh(self, ident, issued, expires, now):
        if len(ident) != 16 or any(c not in '0123456789abcdef' for c in ident):
            return 'a bad id'
        if expires < issued or expires - issued > NETWORK_LIFE_MAX:
            return 'a bad lifetime'
        if now < issued - NETWORK_CLOCK_SLACK:
            return 'made %d s in the future (is this machine\'s clock right?)' % (issued - now)
        if now > expires + NETWORK_CLOCK_SLACK:
            return 'too old (made %d s ago; a replay, or this machine\'s clock is wrong)' % (now - issued)
        self.seen = {k: t for k, t in self.seen.items() if t > now}
        if ident in self.seen:
            return 'seen before (a replay)'
        self.times = [t for t in self.times if now - t < 60]
        if len(self.times) >= self.per_minute:
            return 'too many in a minute (at most %d)' % self.per_minute
        return ''

    def _take(self, ident, expires, now):
        self.seen[ident] = max(expires, now) + NETWORK_CLOCK_SLACK + NETWORK_LIFE_MAX
        self.times.append(now)

    def broadcast(self, m, now=None):
        """(why it is refused, or ''; the fields {"id", "scope", "kind", "seconds", "text"})."""
        now = time.time() if now is None else now
        why = self._signature(m, 'bf1943-broadcast|1|')
        if why:
            return why, None
        parts = m['signed'].split('|', 8)
        if len(parts) != 9:
            return 'a message with missing parts', None
        _, _, ident, issued, expires, scope, kind, seconds, text_ = parts
        try:
            issued, expires, seconds = int(issued), int(expires), int(seconds)
        except ValueError:
            return 'a bad number', None
        if scope not in NETWORK_SCOPES:
            return 'an unknown scope', None
        if kind not in BROADCAST_KINDS:
            return 'an unknown kind', None
        if not text_ or len(text_) > NETWORK_TEXT_MAX or text_ != clean_broadcast_text(text_):
            return 'a text that is empty, too long or not plain', None
        if not 3 <= seconds <= 30:
            return 'a bad time on screen', None
        why = self._fresh(ident, issued, expires, now)
        if why:
            return why, None
        self._take(ident, expires, now)
        return '', {'id': ident, 'scope': scope, 'kind': kind, 'seconds': seconds, 'text': text_}

    def admin(self, m, now=None):
        """(why it is refused, or ''; what is asked)."""
        now = time.time() if now is None else now
        why = self._signature(m, 'bf1943-admin|1|')
        if why:
            return why, None
        parts = m['signed'].split('|', 4)
        if len(parts) != 5:
            return 'a message with missing parts', None
        try:
            issued = int(parts[3])
        except ValueError:
            return 'a bad number', None
        why = self._fresh(parts[2], issued, issued + NETWORK_LIFE, now)
        if why:
            return why, None
        self._take(parts[2], issued + NETWORK_LIFE, now)
        return '', parts[4]


def i8(v):
    return bytes([(v + 0x80) & 0xFF])


def i16(v):
    return struct.pack('>H', (v + 0x8000) & 0xFFFF)


def i32(v):
    return struct.pack('>I', (v + 0x80000000) & 0xFFFFFFFF)


def text(s):
    # A soldier name's trademark sign (since v0.4.7.4) as UTF-8, the bytes the player's own game holds; every other
    # character Latin-1 has, as before.
    try:
        b = s.encode('latin-1')
    except UnicodeEncodeError:
        b = b''.join(c.encode('latin-1') if ord(c) < 256 else c.encode('utf-8') for c in s)
    return i32(len(b)) + b


def tunnel_ident(user_id):
    """The id a tunnel goes by: a hash of the user id's decimal text (the module's own id, +0x10)."""
    h = 0
    for c in str(user_id).encode():
        h = ((h >> 27) ^ (h << 5) ^ c) & 0xFFFFFFFF
    return h


def xnaddr(ip, enet=b'\xcc' * 6):
    """An XNADDR: ina, inaOnline, wPortOnline, abEnet, abOnline (20 bytes)."""
    return bytes(int(x) for x in ip.split('.')) + b'\0' * 6 + enet + b'\0' * 20


def player_blob(pid, slot, name, xuid, address, port, stamp):
    """A roster player as a console host writes it (cap1: the host's own entry and the joiner's)."""
    return (i32(pid) + i32(slot) + i32(slot) + text(name) + i8(0) + struct.pack('>Q', stamp) +
            struct.pack('>Q', xuid) + i8(0) + i8(2) + address + struct.pack('>H', port) +
            b'\x00\x80' + b'\0' * 7)


class Player:
    def __init__(self, pid, name, xuid, address, ticket, account=''):
        self.pid, self.name, self.xuid, self.address, self.ticket = pid, name, xuid, address, ticket
        self.account = account  # its Protect your name account's key, when the backend knows one (moderation)

    def player_id(self):
        return '%08X' % (self.xuid & 0xFFFFFFFF) if self.xuid & 0xFFFFFFFF else ''


# ---- voice and text chat (bf/src/comms.cpp is the other end; docs/COMMS-PLAN.md)
# Every packet: COMMS, a type byte, then big endian fields. A client's comms socket is its own (not the game's
# tunnel), so its address differs from the game's; it is let in only as a player joined to this server, from the
# same IP. Client to host: HELLO, STATE (every half second: team, squad, in the world, where), CHAT, VOICE, BYE.
# Host to client: WELCOME (its id), REFUSED, CHAT_RELAY, ROSTER (every 5 s), VOICE_RELAY (a VOICE's body as sent).
C_HELLO, C_WELCOME, C_STATE, C_CHAT_RELAY, C_CHAT, C_ROSTER, C_VOICE, C_VOICE_RELAY, C_BYE, C_REFUSED = range(1, 11)
# A server broadcast (TekRantGaming, 13 Nov 2026: "any server broadcast should be shown in a box at the top center of
# the screen ... remain on screen for 10s and play a sound ... to announce things like game updates and server restarts
# also the server admins will have an option to send custom text messages"): the host to every player on the server,
# id (2 bytes), kind (BROADCAST_KINDS), seconds on screen, the text. A game older than v0.4.0 ignores the kind; one
# older than v0.4.7 shows maintenance (3) as a message.
C_BROADCAST = 11
# Moderation (server/bans.py, 20 Nov 2026): the host to a player it removes (a kick, a ban, a network ban): the title and
# the message (each a length byte and text). A game from v0.4.8 leaves the match and shows them in its notice pop-up;
# an older one ignores it and gets the same text in the broadcast box (Comms.tell) just before its link is dropped.
C_KICKED = 12
# Squad management (bf/src/squads.cpp, docs/SQUADS.md): a game's request (op, squad, a name), the squads' state to
# everyone (version 1, the US's and Japan's private squads as 3 bytes each, then each squad's leader: team, squad, name)
# and a note to one player (id, kind, squad, name; three times). The dedicated server decides: the requests go to its
# --bf_squad_inbox folder, its answers come back in its --bf_squad_events file.
C_SQUAD, C_SQUADS, C_SQUAD_NOTE = 14, 15, 16
SQUAD_ASK, SQUAD_INVITE = 7, 8
SQUAD_REQUESTS_PER, SQUAD_REQUESTS_OVER = 5, 5.0  # as chat's 5 in 5 s (squads.cpp holds the same limit)
SQUAD_INBOX_MAX = 512  # requests waiting for the server: past this (no server reading them) new ones are dropped
# The server's events (0.4.8.10): every 2 s to every player, version 1 and the flags (bit 0 the Christmas event), from
# --events-file (events.json next to broadcast.json: {"christmas": true}), read again when it changes. The event server
# alone switches an event on (TekRantGaming, 9 Dec 2026); a game takes it from an official server, as the Community
# Night show, and since 0.4.8.11 from a community server the main backend lists as running it (world::EventsTaken). A game older than 0.4.8.10 ignores it.
C_EVENTS = 17
EVENTS_VERSION = 1
EVENT_CHRISTMAS = 1


def christmas_listed(host):
    """Whether this server runs the Christmas event now (events.json's switches, Comms.read_events_file), said to the
    backend in the registration and every status: the server list shows such a server only under its own card, the
    Christmas Event (TekRantGaming, 15 Dec 2026: "I want our Christmas event to live solely in there. And any community
    servers that are running the event to also show there"), never under Reborn Operations. From what the server runs,
    never from its name. A backend from before ignores it."""
    comms = getattr(host, 'comms', None) if host is not None else None
    return bool(getattr(comms, 'events_flags', 0) & EVENT_CHRISTMAS)
BROADCAST_KINDS = {'custom': 0, 'update': 1, 'restart': 2, 'maintenance': 3}
COMMS_PROTOCOL = 1
CHAT_ALL, CHAT_TEAM, CHAT_SQUAD = 0, 1, 2
# metres: a listener further from the speaker gets nothing (the client fades out sooner). BF_DEV_VOICE_RANGE (tests
# only): another range, so two test players far apart on the map still hear each other.
VOICE_RANGE = float(os.environ.get('BF_DEV_VOICE_RANGE') or 80.0)
CHAT_MAX = 200          # bytes of text
VOICE_MAX = 400         # bytes of voice in one packet


class CommsClient:
    def __init__(self, cid, addr, name):
        self.id, self.addr, self.name = cid, addr, name
        self.team = self.squad = self.flags = 0
        self.pos = None
        self.last_heard = time.monotonic()
        self.chat_times = []
        self.chat_seen = []  # the last message numbers: each message comes twice (UDP may lose one)
        self.voice_second, self.voice_count = 0, 0
        self.squad_times = []  # its last squad requests: at most SQUAD_REQUESTS_PER in SQUAD_REQUESTS_OVER seconds
        self.mute = (None, None)  # (the ban list's stamp, the mute entry then): GameHost.muted
        self.mute_told = 0.0


class Comms:
    """The relay for one server's voice and text chat."""

    def __init__(self, host):
        self.host = host
        self.clients = {}    # addr -> CommsClient
        self.ids = {}        # name -> id, kept for the server's life so a rejoin keeps its id
        self.next_id = 1
        self.roster_at = 0.0
        # Broadcasts: asked for through --broadcast-file, a JSON file the server manager writes ({"seq", "kind",
        # "text", "seconds"}); each new seq is sent to everyone, three times a third of a second apart (it is UDP;
        # the games show an id once).
        self.broadcast_file = ''
        self.broadcast_seq = None   # the file's seq last seen (None: not looked at yet, so an old file is not sent)
        self.broadcast_id = 0
        self.broadcast_due = []     # (monotonic time, body)
        self.broadcast_looked = 0.0
        # The game's own restart notice (0.4.8.9): restart_notice.txt in its user folder (next to --map-file), written
        # once when its crash guards passed over damage; the server then restarts at the round's end
        # (bf_server_restart_when_damaged). Players are told in the chat and the broadcast box.
        self.notice_file = ''
        self.notice_seen = None     # the file's modification time last seen (None: not looked at yet)
        self.notice_looked = 0.0
        self.broadcast_last = (0.0, b'')  # (monotonic time it leaves the screens, body): a player who links before
                                          # then gets it too (handle, C_HELLO)
        # Team balance (bf/src/team_balance.cpp): the dedicated server writes its moves, refusals and warnings to
        # --balance-file, one JSON object a line; each new line becomes a server chat line, and a message box for the
        # player it is about.
        self.balance_file = ''
        self.balance_pos = None     # bytes of the file read (None: not looked at yet, so an old file is not told)
        self.balance_seq = 0
        self.balance_looked = 0.0
        self.server_msg = 0         # the number of the host's own chat lines (each client keeps the first of each)
        # Squad management: --squad-inbox (the server reads and deletes each file) and --squad-events (as the balance's).
        self.squad_inbox = ''
        self.squad_events = ''
        self.squad_pos = None
        self.squad_seq = 0
        self.squad_looked = 0.0
        self.squad_state = None     # the body of the last SQUADS (None: the server has said nothing yet)
        self.squad_sent = 0.0
        self.squad_note_id = 0
        self.squad_file_n = 0
        # The server's events: --events-file (C_EVENTS).
        self.events_file = ''
        self.events_flags = 0
        self.events_stamp = None   # the file's (mtime, size) last read
        self.events_looked = 0.0
        self.events_sent = 0.0

    def send(self, kind, body, addr):
        self.host.transport.sendto(COMMS + bytes([kind]) + body, addr)

    def broadcast(self, text_, kind='custom', seconds=10):
        text_ = ' '.join(''.join(c if c.isprintable() else ' ' for c in str(text_)).split())[:200]
        if not text_:
            return
        self.broadcast_id = (self.broadcast_id % 0xFFFF) + 1
        body = struct.pack('>HBB', self.broadcast_id, BROADCAST_KINDS.get(kind, 0),
                           max(3, min(30, int(seconds)))) + short_text(text_)
        now = time.monotonic()
        self.broadcast_due += [(now, body), (now + 0.35, body), (now + 0.7, body)]
        self.broadcast_last = (now + body[3], body)
        self.host.note('comms: broadcast %d (%s) to %d players: %s' % (self.broadcast_id, kind, len(self.clients), text_))

    def server_chat(self, text_, team=0):
        """A chat line from the server itself to every player (team 0) or one team's (1, 2): every game since the
        chat's first version shows it, as from "Server"."""
        self.server_msg = self.server_msg % 0xFFFF + 1
        name = b'Server'
        raw = text_.encode('utf-8')[:CHAT_MAX]
        relay = struct.pack('>HHBBB', 0, self.server_msg, CHAT_TEAM if team else CHAT_ALL, team, len(name)) + name + \
            bytes([len(raw)]) + raw
        sent = 0
        for c in self.clients.values():
            if team and c.team != team:
                continue
            sent += 1
            for _ in range(2):
                self.send(C_CHAT_RELAY, relay, c.addr)
        self.host.note('comms: server chat to %s (%d players): %s' % ('team %d' % team if team else 'all', sent, text_))

    def tell(self, name, text_, seconds=8):
        """A message box for one player (the server broadcast's box and chime, shown by every game since v0.4.0)."""
        self.broadcast_id = (self.broadcast_id % 0xFFFF) + 1
        body = struct.pack('>HBB', self.broadcast_id, 0, max(3, min(30, int(seconds)))) + short_text(text_)
        told = 0
        for c in self.clients.values():
            if c.name == name:
                told += 1
                for _ in range(3):
                    self.send(C_BROADCAST, body, c.addr)
        self.host.note('comms: told %s%s: %s' % (name, '' if told else ' (not linked: chat line only)', text_))

    def read_balance_file(self, now):
        if not self.balance_file or now - self.balance_looked < 0.5:
            return
        self.balance_looked = now
        try:
            size = os.path.getsize(self.balance_file)
        except OSError:
            if self.balance_pos is None:
                self.balance_pos = 0  # no file yet: everything written from now on is new
            return
        if self.balance_pos is None:
            self.balance_pos = size  # as the host starts: what is there was for an earlier run
            return
        if size < self.balance_pos:
            self.balance_pos, self.balance_seq = 0, 0  # the server started again and began a new file
        if size == self.balance_pos:
            return
        with open(self.balance_file, 'rb') as f:
            f.seek(self.balance_pos)
            data = f.read(size - self.balance_pos)
        end = data.rfind(b'\n') + 1  # whole lines only; the rest next time
        self.balance_pos += end
        for line in data[:end].splitlines():
            try:
                m = json.loads(line)
                seq = int(m.get('seq', 0))
            except (ValueError, TypeError, AttributeError):
                continue
            if seq and seq <= self.balance_seq:
                continue
            self.balance_seq = seq or self.balance_seq
            self.balance_event(m)

    def balance_event(self, m):
        teams = {1: 'US', 2: 'Japan'}
        kind, name = str(m.get('kind', '')), str(m.get('name', ''))[:64]
        team, to = int(m.get('team') or 0), int(m.get('to') or 0)
        if kind == 'moved' and to in teams:
            self.server_chat('%s was moved to %s to even the teams' % (name, teams[to]))
            self.tell(name, 'You were moved to %s to even the teams. No points lost.' % teams[to])
        elif kind == 'refused' and to in teams:
            self.tell(name, '%s has more players. Change Team was refused to keep the teams even.' % teams[to])
        elif kind == 'warn' and team in teams and to in teams:
            self.server_chat('Teams are uneven: the next %s player to go down may be moved to %s' % (teams[team], teams[to]),
                             team)

    def read_broadcast_file(self, now):
        if not self.broadcast_file or now - self.broadcast_looked < 0.5:
            return
        self.broadcast_looked = now
        try:
            with open(self.broadcast_file, encoding='utf-8') as f:
                m = json.load(f)
            seq = int(m.get('seq', 0))
        except (OSError, ValueError, TypeError, AttributeError):
            if self.broadcast_seq is None:
                self.broadcast_seq = 0  # no file yet: the first one written is new
            return
        if self.broadcast_seq is None:
            self.broadcast_seq = seq  # as the host starts: whatever is there was for an earlier run
            return
        if seq == self.broadcast_seq:
            return
        self.broadcast_seq = seq
        try:
            seconds = int(m.get('seconds', 10))
        except (TypeError, ValueError):
            seconds = 10
        self.broadcast(m.get('text', ''), str(m.get('kind', 'custom')), seconds)

    def read_events_file(self, now):
        """The event server's switches (events.json): {"christmas": true}. No file, or a bad one, is no event."""
        if not self.events_file or now - self.events_looked < 2:
            return
        self.events_looked = now
        try:
            st = os.stat(self.events_file)
            stamp = (st.st_mtime, st.st_size)
        except OSError:
            stamp = None
        if stamp == self.events_stamp:
            return
        self.events_stamp = stamp
        flags = 0
        if stamp is None:
            # The file gone: every mode off too (from its next round), not only the look (before the polish pass the
            # modes' switch files kept "1").
            for mode in self.modes():
                if mode:
                    mode.set_config(None, self.events_file)
        else:
            try:
                # utf-8-sig: Notepad and Windows PowerShell's Set-Content write a byte order mark first.
                with open(self.events_file, encoding='utf-8-sig') as f:
                    m = json.load(f)
                if m.get('christmas') is True:
                    flags |= EVENT_CHRISTMAS
                # The Christmas boss mode (server/xmas_boss.py): its own switch, and the Christmas look with it.
                if self.host.xmas:
                    self.host.xmas.set_config(m.get('boss'), self.events_file)
                    if self.host.xmas.on():
                        flags |= EVENT_CHRISTMAS
                # Santa's Air Raid (server/xmas_coral.py): its own switch, and the Christmas look with it.
                if self.host.coral:
                    self.host.coral.set_config(m.get('coral'), self.events_file)
                    if self.host.coral.on():
                        flags |= EVENT_CHRISTMAS
                # Present Run (server/xmas_presents.py): its own switch, and the Christmas look with it.
                if self.host.presents:
                    self.host.presents.set_config(m.get('presents'), self.events_file)
                    if self.host.presents.on():
                        flags |= EVENT_CHRISTMAS
                # Capture the Flag on Guadalcanal (server/xmas_ctf.py; 14 Dec 2026): its own switch.
                if getattr(self.host, 'ctf', None):
                    self.host.ctf.set_config(m.get('ctf'), self.events_file)
                # Wake Island Frozen (server/xmas_frozen.py): its own switch, and the Christmas look with it.
                if self.host.frozen:
                    self.host.frozen.set_config(m.get('frozen'), self.events_file)
                    if self.host.frozen.on():
                        flags |= EVENT_CHRISTMAS
            except (OSError, ValueError, TypeError, AttributeError) as e:
                self.host.note('comms: the events file could not be read (%s: %s): no event' % (type(e).__name__, e))
        if flags != self.events_flags:
            self.host.note('comms: the Christmas event is %s (%s)' % ('on' if flags & EVENT_CHRISTMAS else 'off',
                                                                     self.events_file))
            self.events_sent = 0.0  # told at once
        self.events_flags = flags

    def modes(self):
        """The Christmas modes' host sides (None where not made: no server folder, or a test's host)."""
        return tuple(getattr(self.host, name, None) for name in ('xmas', 'coral', 'presents', 'ctf'))

    def send_events(self, now):
        if not self.events_file or not self.clients or now - self.events_sent < 2:
            return
        self.events_sent = now
        flags = self.events_flags
        # A Christmas mode's round still running (switched off mid-round, it plays to its end): its look stays with it.
        # Capture the Flag is not one of them (18 Dec 2026, TekRantGaming: a community CTF server "shouldn't be on the
        # Christmas event ... no Christmas stuff"): its round brought the Christmas look to every player of a
        # Reborn Operations CTF server; the official event's CTF has its look from the events file's "christmas".
        ctf = getattr(self.host, 'ctf', None)
        if any(mode and mode is not ctf and mode.phase != 0 for mode in self.modes()):
            flags |= EVENT_CHRISTMAS
        body = struct.pack('>BB', EVENTS_VERSION, flags)
        for c in self.clients.values():
            self.send(C_EVENTS, body, c.addr)

    def read_restart_notice(self, now):
        if not self.notice_file or now - self.notice_looked < 2.0:
            return
        self.notice_looked = now
        try:
            seen = os.path.getmtime(self.notice_file)
        except OSError:
            seen = 0.0
        if self.notice_seen is None:
            self.notice_seen = seen  # as the host starts: a notice already there was for the game's earlier run
            return
        if seen == self.notice_seen:
            return
        self.notice_seen = seen
        if not seen:
            return
        text_ = 'This server restarts at the end of the round to clear a fault. Join again in a few seconds.'
        self.server_chat(text_)
        self.broadcast(text_, 'custom', 15)

    def kicked(self, name, title, message):
        """A player being removed (GameHost.remove): C_KICKED for a v0.4.8 game (it leaves and shows the pop-up), and the
        message in the broadcast box for an older one."""
        body = short_text(title) + short_text(message)
        for c in self.clients.values():
            if c.name == name:
                for _ in range(3):
                    self.send(C_KICKED, body, c.addr)
        self.tell(name, message, seconds=15)

    def joined_player(self, name, addr):
        return any(p.state == 'joined' and p.player and p.player.name == name and p.addr[0] == addr[0]
                   for p in self.host.peers.values())

    def receive(self, data, addr):
        try:
            self.handle(data, addr)
        except (struct.error, IndexError, UnicodeDecodeError, ValueError):
            pass  # a malformed packet: dropped

    def handle(self, data, addr):
        kind, body = data[0], data[1:]
        now = time.monotonic()
        client = self.clients.get(addr)
        if kind == C_HELLO:
            proto, team, squad, n = struct.unpack_from('>BBBB', body)
            name = body[4:4 + n].decode('utf-8')
            if proto != COMMS_PROTOCOL:
                self.send(C_REFUSED, bytes([2]) + short_text('this server speaks comms version %d' % COMMS_PROTOCOL),
                          addr)
                return
            if not self.joined_player(name, addr):
                self.send(C_REFUSED, bytes([1]) + short_text('not in the game on this server yet'), addr)
                return
            fresh = not client
            if not client:
                for other_addr, other in list(self.clients.items()):
                    if other.name == name:
                        del self.clients[other_addr]  # the same player from a new socket
                cid = self.ids.get(name)
                if cid is None:
                    cid = self.ids[name] = self.next_id
                    self.next_id = self.next_id % 65535 + 1
                client = self.clients[addr] = CommsClient(cid, addr, name)
                self.host.note('comms: %s in (id %d)' % (name, cid))
                self.roster_at = 0  # everyone gets the new roster at the next tick
            client.team, client.squad, client.last_heard = team, squad, now
            self.send(C_WELCOME, struct.pack('>HB', client.id, COMMS_PROTOCOL), addr)
            if fresh and now < self.broadcast_last[0]:
                self.send(C_BROADCAST, self.broadcast_last[1], addr)  # the message still on the others' screens
            return
        if not client:
            self.send(C_REFUSED, bytes([3]) + short_text('say hello first'), addr)
            return
        client.last_heard = now
        if kind == C_STATE:
            cid, client.team, client.squad, client.flags, x, y, z = struct.unpack_from('>HBBBfff', body)
            client.pos = (x, y, z) if client.flags & 1 and all(abs(v) < 1e6 for v in (x, y, z)) else None
        elif kind == C_CHAT:
            cid, msg, channel, n = struct.unpack_from('>HHBB', body)
            text_ = body[6:6 + min(n, CHAT_MAX)].decode('utf-8', 'replace').strip()
            if msg in client.chat_seen:
                return  # the second copy: sent on already
            client.chat_seen = client.chat_seen[-31:] + [msg]
            client.chat_times = [t for t in client.chat_times if now - t < 5] + [now]
            if not text_ or len(client.chat_times) > 5 or channel not in (CHAT_ALL, CHAT_TEAM, CHAT_SQUAD):
                return  # empty, more than 5 in 5 s, or no such channel
            if (channel == CHAT_TEAM and not client.team) or (channel == CHAT_SQUAD and not client.squad):
                return  # its team or squad not known (the client says so itself): never to the other team
            if self.host.muted(client):
                self.host.note('comms chat %s (muted, not passed on): %s' % (client.name, text_[:80]))
                return
            name = client.name.encode('utf-8')[:64]
            raw = text_.encode('utf-8')[:CHAT_MAX]
            relay = struct.pack('>HHBBB', client.id, msg, channel, client.team, len(name)) + name + bytes([len(raw)]) + raw
            for other in self.clients.values():
                if channel == CHAT_TEAM and other.team != client.team:
                    continue
                if channel == CHAT_SQUAD and (other.team != client.team or other.squad != client.squad or
                                              not client.squad):
                    continue
                for _ in range(2):  # twice: a lost datagram still leaves one (the client keeps the first)
                    self.send(C_CHAT_RELAY, relay, other.addr)
            self.host.note('comms chat %s %s: %s' % (('all', 'team', 'squad')[channel], client.name, text_[:80]))
        elif kind == C_VOICE:
            cid, seq, x, y, z, codec, n = struct.unpack_from('>HHfffBH', body)
            if n > VOICE_MAX or len(body) < 19 + n:
                return
            second = int(now)
            if second != client.voice_second:
                client.voice_second, client.voice_count = second, 0
            client.voice_count += 1
            if client.voice_count > 60:  # 50 a second is a full 20 ms stream
                return
            if self.host.muted(client):
                return
            relay = struct.pack('>H', client.id) + body[2:19 + n]
            for other in self.clients.values():
                if other is client:
                    continue
                if other.pos is not None:
                    d2 = (other.pos[0] - x) ** 2 + (other.pos[1] - y) ** 2 + (other.pos[2] - z) ** 2
                    if d2 > VOICE_RANGE * VOICE_RANGE:
                        continue
                self.send(C_VOICE_RELAY, relay, other.addr)
        elif kind == C_SQUAD:
            op, squad, n = struct.unpack_from('>BBB', body)
            target = body[3:3 + n].decode('utf-8', 'replace')
            client.squad_times = [t for t in client.squad_times if now - t < SQUAD_REQUESTS_OVER]
            if len(client.squad_times) >= SQUAD_REQUESTS_PER:
                return  # more than 5 in 5 s from this player
            client.squad_times.append(now)
            if op in (SQUAD_ASK, SQUAD_INVITE) and self.host.muted(client):
                return  # a muted player puts no box on another player's screen
            if self.squad_inbox and 1 <= op <= 10:
                try:
                    waiting = sum(1 for e in os.scandir(self.squad_inbox) if e.name.endswith('.txt'))
                except OSError:
                    waiting = 0
                if waiting >= SQUAD_INBOX_MAX:
                    return  # the server is not reading them: no pile of files on its disk
                line = '\t'.join(clean_field(v) for v in (client.name, str(op), str(squad), target)) + '\n'
                os.makedirs(self.squad_inbox, exist_ok=True)
                self.squad_file_n += 1
                name = '%d-%06d' % (int(time.time() * 1000), self.squad_file_n)
                path = os.path.join(self.squad_inbox, name + '.tmp')
                with open(path, 'w', encoding='utf-8') as f:
                    f.write(line)
                os.replace(path, os.path.join(self.squad_inbox, name + '.txt'))  # whole, or not there
        elif kind in (21 + 1, 21 + 2):  # Capture the Flag's drop and take keys (server/xmas_ctf.py C_CTF_DROP, C_CTF_TAKE)
            if getattr(self.host, 'ctf', None):
                self.host.ctf.ask(kind, client.name, now)
        elif kind == C_BYE:
            self.host.note('comms: %s out' % client.name)
            del self.clients[addr]
            self.roster_at = 0

    def read_squad_events(self, now):
        if not self.squad_events or now - self.squad_looked < 0.25:
            return
        self.squad_looked = now
        try:
            size = os.path.getsize(self.squad_events)
        except OSError:
            return
        if self.squad_pos is None or size < self.squad_pos:
            self.squad_pos, self.squad_seq = 0, 0  # the server writes a new file each run: all of it is this run's
        if size == self.squad_pos:
            return
        with open(self.squad_events, 'rb') as f:
            f.seek(self.squad_pos)
            data = f.read(size - self.squad_pos)
        end = data.rfind(b'\n') + 1
        self.squad_pos += end
        for line in data[:end].splitlines():
            try:
                m = json.loads(line)
                seq = int(m.get('seq', 0))
            except (ValueError, TypeError, AttributeError):
                continue
            if seq and seq <= self.squad_seq:
                continue
            self.squad_seq = seq or self.squad_seq
            try:
                self.squad_event(m)
            except (ValueError, TypeError, AttributeError) as e:  # one bad line: the others still apply
                self.host.note('comms: a squad event skipped (%s: %s)' % (type(e).__name__, e))

    def squad_event(self, m):
        if m.get('kind') == 'state':
            body = bytes([1])
            for mask in (int(m.get('us') or 0), int(m.get('japan') or 0)):
                body += struct.pack('>I', mask & 0xFFFFFF)[1:]
            leaders = [l for l in m.get('leaders') or [] if isinstance(l, list) and len(l) == 3][:48]
            body += bytes([len(leaders)])
            for team, squad, name in leaders:
                body += bytes([int(team) & 0xFF, int(squad) & 0xFF]) + short_text(str(name)[:64])
            # Sent at the next tick, but at most every half second (a squad made private and public again and again).
            self.squad_state, self.squad_sent = body, min(self.squad_sent, time.monotonic() - 1.5)
        elif m.get('kind') == 'note':
            to = str(m.get('to', ''))
            self.squad_note_id = self.squad_note_id % 0xFFFF + 1
            body = struct.pack('>HBB', self.squad_note_id, int(m.get('note') or 0) & 0xFF, int(m.get('squad') or 0) & 0xFF) + \
                short_text(str(m.get('name', ''))[:64])
            for c in self.clients.values():
                if plain_name(c.name) == to:
                    for _ in range(3):
                        self.send(C_SQUAD_NOTE, body, c.addr)

    def tick(self, now):
        try:
            self.read_squad_events(now)
        except Exception as e:  # never the host's own loop for a message
            if not getattr(self, 'squad_error', None):
                self.squad_error = True
                self.host.note('comms: the squad events could not be read (%s: %s)' % (type(e).__name__, e))
        if self.squad_state is not None and self.clients and now - self.squad_sent > 2:
            self.squad_sent = now
            for c in self.clients.values():
                self.send(C_SQUADS, self.squad_state, c.addr)
        try:
            self.read_balance_file(now)
        except Exception as e:  # never the host's own loop for a message
            if not getattr(self, 'balance_error', None):
                self.balance_error = True
                self.host.note('comms: the balance file could not be read (%s: %s)' % (type(e).__name__, e))
        try:
            self.read_events_file(now)
            self.send_events(now)
        except Exception as e:  # never the host's own loop for a message
            if not getattr(self, 'events_error', None):
                self.events_error = True
                self.host.note('comms: the events could not be sent (%s: %s)' % (type(e).__name__, e))
        try:
            self.read_broadcast_file(now)
        except Exception as e:  # never the host's own loop for a message (run bcast1: an error here stopped it)
            if not getattr(self, 'broadcast_error', None):
                self.broadcast_error = True
                self.host.note('comms: the broadcast file could not be read (%s: %s)' % (type(e).__name__, e))
        try:
            self.read_restart_notice(now)
        except Exception as e:  # never the host's own loop for a message
            if not getattr(self, 'notice_error', None):
                self.notice_error = True
                self.host.note('comms: the restart notice could not be read (%s: %s)' % (type(e).__name__, e))
        if self.broadcast_due:
            for at, body in [d for d in self.broadcast_due if d[0] <= now]:
                for c in self.clients.values():
                    self.send(C_BROADCAST, body, c.addr)
            self.broadcast_due = [d for d in self.broadcast_due if d[0] > now]
        for addr, client in list(self.clients.items()):
            if now - client.last_heard > 10 or not self.joined_player(client.name, addr):
                self.host.note('comms: %s out (%s)' % (client.name, 'silent' if now - client.last_heard > 10
                                                        else 'not in the game'))
                del self.clients[addr]
                self.roster_at = 0
        if self.clients and now - self.roster_at > 5:
            self.roster_at = now
            entries = b''
            for c in list(self.clients.values())[:64]:
                name = c.name.encode('utf-8')[:64]
                entries += struct.pack('>HBBB', c.id, c.team, c.squad, len(name)) + name
            body = bytes([min(len(self.clients), 64)]) + entries
            for c in self.clients.values():
                self.send(C_ROSTER, body, c.addr)


def clean_field(s):
    """A field of a squad request line: no tabs or line ends."""
    return ''.join(' ' if c in '\t\r\n' else c for c in str(s))[:64]


def plain_name(name):
    """A player's name without its clan tag ("[TAG]Name" is "Name"), as bf/src/squads.cpp compares names."""
    if len(name) > 2 and name[0] == '[':
        close = name.find(']')
        if close != -1 and close + 1 < len(name):
            return name[close + 1:]
    return name


def short_text(s):
    b = s.encode('utf-8')[:255]
    return bytes([len(b)]) + b


class Rejoin(Exception):
    """A connected client's GameManager linking again with a new connection id (it left the game and joins again from
    the same address and port): its old session is dropped and a fresh one takes the datagram."""


class Peer:
    """One client's link to us."""

    def __init__(self, host, addr):
        self.host, self.addr = host, addr
        self.connident = 0
        self.connected = False
        self.peer_bound = False       # we have the client's control id
        self.client_bound = False     # the client says it has ours (its control's bound byte)
        self.next_seq = DATA          # our next reliable seq
        self.peer_ack = DATA - 1      # the last reliable seq we have from the client, in order
        self.unrel = 0
        self.unacked = []             # (seq, payload, last send time)
        self.player = None
        self.state = 'link'
        self.server = None            # our socket to the dedicated server for this client
        self.clock0 = time.monotonic()
        self.last_heard = time.monotonic()
        self.first = None  # the first bytes of its first packet (said when it is dropped without ever linking)

    def note(self, text_):
        self.host.note('%s:%d %s' % (self.addr[0], self.addr[1], text_))

    # ---- sending

    def datagram(self, subs):
        heads = b''.join(struct.pack('>H', (len(d) << 4) | port) for port, d in subs)
        body = heads + b''.join(d for _, d in subs)
        return struct.pack('>H', len(body)) + body

    def control(self):
        return CONTROL, b'\0' + struct.pack('>I', self.host.ident) + bytes([1 if self.peer_bound else 0])

    def send_subs(self, subs):
        transport = self.host.transport
        if transport is None or transport.is_closing():
            return  # a host being replaced (GameHost.close): its server sockets may still deliver a packet
        if not self.client_bound:
            subs = [self.control()] + subs
        data = self.datagram(subs)
        self.host.bytes_out += len(data) + 28  # (with the IP and UDP headers)
        transport.sendto(data, self.addr)

    def link_packet(self, seq, body):
        return LINK, struct.pack('>II', seq, self.peer_ack if seq >= UNREL else self.connident) + body

    def sync(self):
        now = int((time.monotonic() - self.clock0) * 1000) & 0xFFFFFFFF
        return struct.pack('>IIH', now, now, 0)

    def send_reliable(self, data, kind=KIND_STREAM, with_sync=False):
        payload = data + (self.sync() if with_sync else b'') + bytes([kind | (KIND_SYNC if with_sync else 0)])
        seq = self.next_seq
        self.next_seq += 1
        self.unacked.append([seq, payload, time.monotonic()])
        self.send_subs([self.link_packet(seq, payload)])

    def send_unreliable(self, data, kind=KIND_DATAGRAM):
        seq = UNREL + (self.unrel & 0x7F)
        self.unrel += 1
        self.send_subs([self.link_packet(seq, data + bytes([kind]))])

    def send_ack(self):
        self.send_subs([self.link_packet(self.next_seq, b'')])

    def gm(self, body):
        """A GameManager message (SendData flag 1)."""
        self.send_reliable(b'\x01' + body)

    def resend(self):
        now = time.monotonic()
        for item in self.unacked:
            if now - item[2] >= RESEND_SECONDS:
                item[2] = now
                self.send_subs([self.link_packet(item[0], item[1])])

    # ---- receiving

    def receive(self, data):
        self.last_heard = time.monotonic()
        if self.first is None:
            self.first = data[:16]
        if len(data) < 4:
            return
        heads, at, head_bytes = [], 2, 0  # head_bytes: the sub packets' lengths so far
        while at + 2 <= len(data):
            if len(heads) >= MAX_HEADS:
                return
            h = struct.unpack_from('>H', data, at)[0]
            heads.append((h >> 4, h & 15))
            at += 2
            head_bytes += h >> 4
            if at + head_bytes >= len(data):
                break
        for n, port in heads:
            sub = data[at:at + n]
            at += n
            if port == CONTROL and len(sub) >= 6:
                if not self.peer_bound:
                    self.peer_bound = True
                    self.note('tunnel: client id %08X' % struct.unpack_from('>I', sub, 1)[0])
                if sub[5] and not self.client_bound:
                    self.client_bound = True
                    self.note('tunnel bound both ways')
            elif port == LINK and len(sub) >= 8:
                self.link(sub)
            # port 0: voice chat (COd connect, PNG ping, DSC): no voice server here

    def link(self, sub):
        seq_word, ack = struct.unpack_from('>II', sub, 0)
        seq = seq_word & 0x0FFFFFFF
        body = sub[8:]
        parts = []
        for _ in range(seq_word >> 28):
            if not body:
                break
            n = body[-1]
            parts.insert(0, body[-1 - n:-1])
            body = body[:-1 - n]
        parts.insert(0, body)
        if seq == INIT:
            if self.connected and ack != self.connident:
                # A new link from a client we had: the old session's sequence numbers and its socket to the server
                # are stale (TekRantGaming could not rejoin after leaving a game: every INIT was answered, every packet after
                # it dropped as out of order).
                raise Rejoin()
            self.connident = ack
            self.note('link INIT %08X' % ack)
            self.send_subs([(LINK, struct.pack('>II', CONN, self.connident))])
            if not self.connected:
                self.connected = True
                self.send_reliable(b'', kind=0, with_sync=True)  # the host's first data packet: a sync (cap1)
            return
        if seq == CONN:
            self.connected = True
            return
        if seq >= DATA:
            self.unacked = [u for u in self.unacked if u[0] > ack]
            got = False
            for k in range(len(parts) - 1, -1, -1):
                if seq - k == self.peer_ack + 1 and parts[k]:
                    self.peer_ack += 1
                    got = True
                    self.payload(parts[k])
            if got:
                self.send_ack()
        elif seq >= UNREL:
            self.unacked = [u for u in self.unacked if u[0] > ack]
            if parts[0]:
                self.payload(parts[0])

    def payload(self, p):
        kind = p[-1]
        data = p[:-1]
        if kind & KIND_SYNC:
            data = data[:-10]
        kind &= 0x3F
        if not data:
            return
        flag, body = data[0], data[1:]
        if kind == KIND_STREAM and flag == 1:
            self.message(body)
        elif kind == KIND_DATAGRAM:
            self.to_server(body)
        else:
            self.note('game link kind %d flag %d: %s' % (kind, flag, body.hex().upper()[:80]))

    # ---- GameManager

    def message(self, m):
        t = m[0] - 0x80
        if t == 0:  # hello: u16 version, the ticket as text
            n = struct.unpack_from('>I', m, 3)[0] - 0x80000000
            ticket = m[7:7 + n].decode('latin-1')
            self.player = self.host.players.pop(ticket, None)
            if not self.player:
                self.note('hello with unknown ticket %s' % ticket)
                return
            # Moderation (server/bans.py): a banned or kicked player is not let in, whatever its game did before.
            entry, network = self.host.refused(self.player, self.addr)
            if entry:
                self.note('%s refused: %s' % (self.player.name, self.host.why_text(entry, network)))
                self.host.moderation_event('refused', self.player, entry, network)
                self.host.block(self.addr, 120)
                self.host.drop(self.addr)
                return
            self.note('hello from %s (PID %d)' % (self.player.name, self.player.pid))
            self.send_roster()
        elif t == 4:  # roster ack
            self.note('roster ack')
            self.send_join()
        elif t == 1:  # the player leaves the game
            self.note('left the game')
            self.host.drop(self.addr)
        else:
            self.note('GameManager message %d: %s' % (t, m.hex().upper()[:80]))

    def send_roster(self):
        h, p = self.host, self.player
        host_blob = player_blob(h.pid, 0, h.name, h.xuid, xnaddr(h.public[0]), 6001, 0xB86)
        game = (i8(2) + i16(0x14) + text(h.name) + i16(0) + i8(1) + i8(1) + i8(1) + b'\0\0' + b'\0\0\x01\0' +
                i8(0) + b'\x01' + b'\x00\x10\x01\x00\x00\x00' + b'\0' * 8 + struct.pack('>H', 2) + b'\x01' +
                host_blob)
        self.gm(game)
        self.gm(i8(3) + self.joiner_blob(0xD83))
        self.state = 'roster'

    def joiner_blob(self, stamp):
        p = self.player
        return player_blob(p.pid, 1, p.name, p.xuid, p.address, 1000, stamp)

    def send_join(self):
        pid = self.player.pid
        self.gm(i8(5) + i32(pid) + self.joiner_blob(0xD85))
        self.gm(i8(8) + i32(pid))
        self.gm(i8(9) + i32(pid) + bytes.fromhex('80000000800000000000000000000400800000000000000000'))
        self.gm(i8(0x15) + b'\x01' + i32(self.host.pid) + b'\x00')
        self.state = 'joined'
        self.joined_at = time.time()
        self.note('joined: game packets now go to the server')

    # ---- game packets

    def to_server(self, body):
        if not self.player:
            # Only a player the backend announced (its ticket) and this host let in has its game packets passed on: a
            # client that never showed one (or one refused) gets nothing to the server (moderation, 20 Nov 2026).
            self.host.unlet += 1
            return
        if not self.server:
            loop = asyncio.get_running_loop()
            self.server = ServerSide(self)
            loop.create_task(loop.create_datagram_endpoint(lambda: self.server,
                                                           sock=udp_socket((self.host.server[0], 0))))
            self.server.pending.append(body)
            return
        self.server.send(body)

    def from_server(self, body):
        self.send_unreliable(b'\x00' + body)


class ServerSide(asyncio.DatagramProtocol):
    """One client's socket to the dedicated server: its game socket takes VDP datagrams (u16 length first)."""

    def __init__(self, peer):
        self.peer, self.transport, self.pending = peer, None, []
        self.up, self.down = Held(dev_delay(peer.addr[0])), Held(dev_delay(peer.addr[0]))  # BF_DEV_NET_DELAY (tests)

    def connection_made(self, transport):
        self.transport = transport
        for b in self.pending:
            self.send(b)
        self.pending = []

    def send(self, body):
        self.up.send(self.send_now, body)

    def send_now(self, body):
        if self.transport:
            self.transport.sendto(struct.pack('>H', len(body)) + body, self.peer.host.server)
        else:
            self.pending.append(body)

    def datagram_received(self, data, addr):
        if len(data) >= 2:
            self.down.send(self.peer.from_server, data[2:2 + struct.unpack_from('>H', data)[0]])

    def error_received(self, exc):
        asyncio.get_running_loop().call_soon(read_again, self.transport)


def event_times(text_):
    """Reborn Operations' times from a list ("night,dawn"; daybreak, night_ops and day said too), each once, in order;
    both when none is known. "plain" (daytime, clear, classic said too; Community Night 1, TekRantGaming 3 Dec 2026:
    the tanks map's round "Daytime, plain"): a round with no event, the original game's daytime world."""
    out = []
    for t in str(text_).replace(';', ',').split(','):
        t = t.strip().lower()
        t = ('night' if t in ('night', 'night_ops', 'nightops') else 'dawn' if t in ('dawn', 'daybreak', 'day') else
             'plain' if t in ('plain', 'daytime', 'clear', 'classic') else '')
        if t and t not in out:
            out.append(t)
    return out or ['night', 'dawn']


# Classic (TekRantGaming, 1 Dec 2026: "if they select classic, it should have pretty much locked into that preset. They
# can customize it. The second they customize it, it shouldn't be classed as classic anymore ... if the settings have
# been modified, they just get listed as a reborn operations server"). A Classic server's world is the original game's:
# these values (what every player's game draws as the 2009 look: no day and night, no weather system), and an admin's
# F9 cannot change it. A server with day and night, the weather system or --custom-world (the manager's "Customise the
# world") is a customised one: its world is the host's, and the backend lists it as Reborn Operations (custom_world).
# With neither day and night nor the weather system on, the other values show nothing in players' games (no sky, no
# rain or fog), so such a server is Classic and its world is put back to these.
CLASSIC_WORLD = {'day_night': False, 'hour': 16.0, 'day_minutes': 0.0, 'cover': 0.35, 'rate': 0.33, 'weather': 0.0,
                 'fog': 0.0, 'ground_fog': 0.0, 'wind': 0.3, 'cloud_height': 450.0}


# The weather by category (the user, 13 Dec 2026: "separate our weather into categories ... Rain, Snow, Dust; and then
# their own storm selection, such as Thunderstorm or Hurricane for Rain, Blizzard for Snow, and Sandstorm for Dust";
# then Storm type and Intensity rows of their own: "just Storm - Light, Storm - Medium, Storm - Heavy, Storm - Full,
# since Fair is the default weather without a storm type"). WeatherSphere's lines and their measured values
# (bf/third_party/weathersphere/cpp/port/weather_presets.cpp, the same rows in the same order: their numbers are on the
# wire; tools/test_weather_presets.py compares the two). A line: id, category, storm type (0 a thunderstorm, 1 a
# hurricane). Its values, Fair then Storm - Light, Medium, Heavy, Full (a line with no storm has its Fair only): cloud
# cover, weather, wind, distance fog, temperature (degrees C) and dust (0 to 1, not drawn yet).
WEATHER_CATEGORIES = ('clear', 'rain', 'snow', 'dust')
WEATHER_LEVELS = ('fair', 'light', 'medium', 'heavy', 'full')
WEATHER_LINES = (
    ('clear', 'clear', 0), ('rain', 'rain', 0), ('thunderstorm', 'rain', 0), ('hurricane', 'rain', 1),
    ('snow', 'snow', 0), ('blizzard', 'snow', 0), ('dust', 'dust', 0), ('sandstorm', 'dust', 0),
)
_THUNDER = ((0.750, 0.500, 0.164, 0.300, 15.0, 0.000), (0.850, 0.827, 0.327, 0.775, 15.0, 0.000),
            (0.900, 0.852, 0.524, 0.850, 15.0, 0.000), (0.950, 0.883, 0.749, 0.925, 15.0, 0.000),
            (1.000, 0.950, 1.000, 1.000, 15.0, 0.000))
WEATHER_VALUES = (
    ((0.000, 0.000, 0.089, 0.000, 15.0, 0.000),),  # clear (the original's Clear Skies)
    # D523: a category's Soft (its weather with no storm: wet and dripping, a rare few flakes, settled dust).
    ((0.750, 0.500, 0.164, 0.300, 15.0, 0.000),),  # rain (Soft: no rain falling)
    _THUNDER,                                       # thunderstorm (Full: Thunderstorm)
    _THUNDER,                                       # hurricane: the thunderstorm's, storm type 1
    ((0.700, 0.583, 0.089, 0.500, -1.1, 0.000),),  # snow (Soft: Light Snow's sky, a rare few flakes)
    # D547: Light to Heavy from the blizzard's Soft, not the Snow preset (weather_presets.cpp).
    ((0.700, 0.583, 0.089, 0.500, -1.1, 0.000), (0.775, 0.685, 0.253, 0.625, -1.1, 0.000),
     (0.850, 0.753, 0.464, 0.750, -1.1, 0.000), (0.925, 0.821, 0.715, 0.875, -1.1, 0.000),
     (1.000, 0.950, 1.000, 1.000, -1.1, 0.000)),   # blizzard (Full: Blizzard)
    ((0.700, 0.000, 0.032, 0.100, 39.0, 0.300),),  # dust (Soft: settled dust, none in the air)
    ((0.700, 0.000, 0.032, 0.100, 39.0, 0.300), (0.737, 0.000, 0.164, 0.325, 41.5, 0.962),
     (0.775, 0.000, 0.354, 0.550, 44.0, 0.975), (0.812, 0.000, 0.586, 0.775, 46.5, 0.988),
     (0.850, 0.000, 0.854, 1.000, 49.0, 1.000)),   # sandstorm (Full: Sand/Dust Storm)
)
LINE_CUSTOM = LEVEL_CUSTOM = 255  # none named / moved by hand
# 13 Dec's first table's names, read as the nearest of this one.
_OLD_PRESETS = {'rain_light': (1, 0), 'rain_moderate': (1, 0), 'rain_heavy': (1, 0), 'thunderstorm': (2, 4),
                'hurricane': (3, 4), 'snow_light': (4, 0), 'snow_moderate': (4, 0), 'blizzard': (5, 4),
                'dust_light': (6, 0), 'sandstorm': (7, 4)}


def is_storm(line):
    return 0 <= line < len(WEATHER_LINES) and len(WEATHER_VALUES[line]) > 1


def default_level(line):
    return 4 if is_storm(line) else 0


def preset_values(line, level):
    """A line's values at a level (its default for Custom; Fair for a line with no storm)."""
    rows = WEATHER_VALUES[line if 0 <= line < len(WEATHER_LINES) else 0]
    if not 0 <= level < len(WEATHER_LEVELS):
        level = default_level(line)
    return rows[level if len(rows) > 1 else 0]


def preset_id(line, level):
    """'clear', 'rain' (a line's Fair), 'thunderstorm_heavy', 'rain_custom'; 'custom' with no line."""
    if not 0 <= line < len(WEATHER_LINES):
        return 'custom'
    if level != LEVEL_CUSTOM and not is_storm(line):  # (a storm's bare id is its Full)
        return WEATHER_LINES[line][0]
    return '%s_%s' % (WEATHER_LINES[line][0], WEATHER_LEVELS[level] if 0 <= level < len(WEATHER_LEVELS) else 'custom')


def preset_from_id(name):
    """(line, level) for a preset's id (a storm's bare id: its Full), or None."""
    if name in _OLD_PRESETS:
        return _OLD_PRESETS[name]
    for i, row in enumerate(WEATHER_LINES):
        if name == row[0]:
            return i, default_level(i)
        if name.startswith(row[0] + '_'):
            lv = name[len(row[0]) + 1:]
            if lv == 'custom':
                return i, LEVEL_CUSTOM
            if lv == 'soft':  # D523: Soft is the plain weather's level
                lv = 'fair'
            if lv in WEATHER_LEVELS and (is_storm(i) or lv == 'fair'):
                return i, WEATHER_LEVELS.index(lv)
    return None


class StormWander:
    """D522's wander (WeatherSphere cpp/port/storm_wander.cpp, gm_host.cpp's), ported for this host for D545: the
    Christmas event's blizzard. A timer of interval_min to interval_max seconds; at each, a level picked by weight
    (repeats allowed), reached over transition x the interval from the weather as it is, the clouds, wind and fog by
    quad_in_out(alpha), the snow by quad_in_out(alpha)^3.1 in precipitation. The level said is the one the snow has
    gone past halfway to."""

    def __init__(self, line, level, now, seed, interval_min=200.0, interval_max=300.0, transition=0.35,
                 weights=(1, 1, 1, 1, 1)):
        self.line, self.from_level = line, level
        self.to_level = level
        self.a = self.b = self.now = tuple(now)
        self.rng = random.Random(seed)
        lo, hi = sorted((interval_min, interval_max))
        self.lo, self.hi = max(1.0, lo), max(1.0, hi)
        self.transition = min(1.0, max(0.0, transition))
        self.weights = weights
        self.timer = self.duration = self.since = 0.0
        self.interval = self.lo + (self.hi - self.lo) * self.rng.random()

    @staticmethod
    def quad_in_out(a):
        a = min(1.0, max(0.0, a))
        return 2 * a * a if a < 0.5 else 1 - (2 - 2 * a) ** 2 / 2

    @staticmethod
    def precipitation(weather):
        x = min(1.0, max(0.0, (weather - 0.55) / 0.4))
        return x * x * (3 - 2 * x)

    @staticmethod
    def weather_of(p):
        p = min(1.0, max(0.0, p))
        x = 0.5 - math.sin(math.asin(1 - 2 * p) / 3)
        return 0.55 + 0.4 * min(1.0, max(0.0, x))

    def alpha(self):
        return min(1.0, max(0.0, self.since / self.duration)) if self.duration > 0 else 1.0

    def level(self):
        if self.from_level == self.to_level:
            return self.to_level
        return self.to_level if self.quad_in_out(self.alpha()) >= 0.5 ** (1 / 3.1) else self.from_level

    def pick(self):
        total = sum(max(0.0, w) for w in self.weights)
        if total <= 0:
            return 4
        r = self.rng.random() * total
        for level, w in enumerate(self.weights):
            r -= max(0.0, w)
            if r < 0:
                return level
        return 4

    def blend(self):
        a = self.quad_in_out(self.alpha())
        rain = a ** 3.1
        mix = lambda x, y, t: x + (y - x) * t
        cover, weather, wind, fog, temperature, dust = (mix(x, y, a) for x, y in zip(self.a, self.b))
        if self.a[1] < 0.55 and self.b[1] < 0.55:
            weather = mix(self.a[1], self.b[1], a)
        else:
            weather = self.weather_of(mix(self.precipitation(self.a[1]), self.precipitation(self.b[1]), rain))
        self.now = (cover, weather, wind, fog, temperature, dust)

    def step(self, dt):
        """Runs dt seconds; True when a new change began (its pick in to_level)."""
        if dt <= 0:
            return False
        self.timer += dt
        self.since += dt
        began = False
        if self.timer >= self.interval:
            self.timer = 0.0
            self.a = self.now
            self.from_level = self.level()
            self.to_level = self.pick()
            self.b = preset_values(self.line, self.to_level)
            self.interval = self.lo + (self.hi - self.lo) * self.rng.random()
            self.duration = self.interval * self.transition
            self.since = 0.0
            began = True
        if self.duration > 0:
            self.blend()
        return began


BLIZZARD = 5  # WEATHER_LINES' blizzard (the snow's storm)
# D617: the Christmas event's Capture the Flag round: (cover, weather, wind, fog, temperature, dust), calmer than the
# blizzard's Soft (0.700, 0.583, 0.089, 0.500): less cloud, a gentle snowfall, a quarter of the storm's least fog.
CTF_CALM = (0.600, 0.350, 0.089, 0.120, -1.1, 0.000)


def preset_index(name):
    """Kept for the manager: True-ish check of a preset id (its (line, level) or None)."""
    return preset_from_id(name)


def preset_from_old(weather, storm_type=0):
    """An old setting's preset id (before categories: the weather 0 to 1 and the storm's type), as WeatherSphere's
    PresetFromOld: clear under the rain's start, then the nearest by weather of the rain's Fair and the thunderstorm's
    steps (the hurricane's with its type)."""
    if not weather >= 0.55:
        return 'clear'
    storm = 3 if storm_type == 1 else 2
    # D523: the rain's Soft rains no more, so an old rain nearest the reference data's Rain (0.805) is its storm's Light.
    line, level = storm, 1
    best = abs(weather - 0.805)
    for v in range(1, 5):
        d = abs(weather - WEATHER_VALUES[storm][v][1])
        if d < best:
            best, line, level = d, storm, v
    if weather > WEATHER_VALUES[storm][4][1]:
        line, level = storm, 4
    return preset_id(line, level)


def custom_world(args):
    """A host's command line: True when its world is customised (listed as Reborn Operations), False when Classic. An
    event server (Reborn Operations, an old Night Ops or Daybreak) is neither: it says its event itself."""
    if getattr(args, 'event', '') == 'reborn_ops' or getattr(args, 'night', False) or getattr(args, 'daybreak', False):
        return False
    return bool(getattr(args, 'custom_world', False) or getattr(args, 'day_night', False) or
                getattr(args, 'weather_system', False))


class World:
    """The match's world: its clock and weather, asked for by every player's game (bf/src/world_sync.cpp), which then
    draws the same hour and the same sky; an admin's game may change them while the server runs. 14 Nov 2026: "cloud
    coverage, rate, weather percentage, day/night adjustment and time scale settings ... for servers ... giving
    player IDs admin panel access in-game". The same as gm_host.cpp's World (a match a player's game hosts).

    Asked with BF43WRLD: version 1, flags (1: a change follows), the player's name and a key (a length byte and text
    each); for a change: day and night (a byte) and eight floats: hour, a day's minutes, cloud cover, cloud rate,
    weather, distance fog, ground fog, wind. Answered with BF43WRLR: version, flags (1 day and night, 2 the asker is
    an admin), the same eight floats
    as they are now, and the clouds' two clocks as doubles (drift seconds, forming). Big endian. Last in both
    (15 Nov 2026; a game from before it sends and reads none): the cloud base's height, metres, a float."""

    def __init__(self, host):
        self.host = host
        self.key_tries = {}  # address: [tries, since] (admin key tries paced)
        self.day_night, self.hour, self.day_minutes = False, 16.0, 0.0
        self.cover, self.rate, self.weather = 0.35, 0.33, 0.0
        self.fog = self.ground_fog = 0.0
        self.wind = 0.3
        self.cloud_height = 450.0
        self.storm_type = 0  # D224: 0 a thunderstorm, 1 a hurricane (sent since 13 Dec 2026; 0 before)
        # The weather's preset, temperature and dust (13 Dec 2026, WEATHER_LINES): sent after the rest.
        self.line, self.level, self.temperature, self.dust = LINE_CUSTOM, LEVEL_CUSTOM, 15.0, 0.0
        self.aurora = 0  # D661: the aurora in the night sky, 0 off to 4 extreme
        self.date = 0  # D662: a day of 1943 (1 to 365) for the sun's path, the moon and the stars; 0 none: sent last of all
        self.weather_system = False  # D254: configure() sets it
        # D545: the Christmas event's dynamic storm (the blizzard wandering Storm - Light to Full while events.json has
        # the event on); what the world was before it, put back when the event ends. configure() sets the switch.
        self.xmas_storm, self.xmas_wander, self.xmas_saved, self.xmas_at = True, None, None, None
        # D609: an admin set the world while the Christmas event is on: the event's storm stops for good and every
        # player's game takes the host's hour and weather (sent as flag 8, "held", on a server that is not Night Ops
        # or Daybreak). Until the event ends or the host restarts.
        self.xmas_admin = False
        self.xmas_timer = (200.0, 300.0, 0.35)
        self.xmas_max = 2  # the highest level it wanders to (--christmas-storm-max; the user: "Light to Medium only")
        self.xmas_medium = 0.25  # the picks over Light (--christmas-storm-medium)
        # Classic (1 Dec 2026, CLASSIC_WORLD): the original game's world, locked (an admin's change refused); custom: the
        # host's own world, listed as Reborn Operations. An event server is neither. configure() sets them.
        self.classic = self.custom = False
        self.refused_at = -100.0  # the last refused change said in the log (one line in ten seconds)
        self.map_seen = None  # the map whose world was last looked for (custom_map_file, apply_map)
        self.seconds = self.evolve = 0.0
        self.at = time.monotonic()
        self.admins, self.key = set(), ''
        self.ground_fog_height, self.ground_fog_sparse = 0.5, 0.7  # the surface fog's depth (m) and sparseness
        self.night_ops = False
        self.daybreak = False  # 26 Nov 2026: the second event (DAYBREAK_*); never both, Night Ops first
        # Reborn Operations (TekRantGaming, 1 Dec 2026): Night Ops and Daybreak rounds on one server, the server's
        # rotation dealing each round's map and time (server_rotation.cpp, rotation_deck.h). night_ops and daybreak
        # are then the round now running, switched from --event-file (rotation_event.txt) as the next level loads.
        self.reborn_ops = False
        self.times = []  # its times: 'night', 'dawn', 'plain'
        self.plain = False  # Reborn Operations: a plain round now (no event; the original game's daytime world)
        self.base_weather_system = False  # the server's own Weather switch (an event round turns the system on)
        self.event_file, self.event_read = '', 0.0
        self.event_seq = None  # rotation_event.txt's number last taken (None: not read yet)
        self.round_map = self.next_time = self.next_map = ''  # the round's map, and the next round's time and map
        self.stale_round = None  # after a switch: the round number match.txt still shows from the round before
        self.announce_at, self.announced = 0.0, None  # the round's chat line: when, and for which round
        self.base_wind = 0.3  # the server's own wind (Night Ops leaves it alone; Daybreak's build drives it)
        # Reborn Operations: the owner's cloud change rate and cloud height, the same for every round (0.4.8.9: a
        # Daytime (Classic) round used to put the original game's 33% and 450 m in their place for the rest of the run)
        self.base_rate, self.base_cloud_height = 0.33, 450.0
        self.round, self.progress, self.stage = None, 0.0, -1  # Night Ops: the round's build (match)
        # Community Night 1 (community_night.py, a map's show with hold_storm): the build held at most at storm_cap
        # while the show plays, and at least at storm_floor after it (None: the tickets alone)
        self.storm_cap = self.storm_floor = None
        self.held = set()  # Night Ops: what an admin set this round (NIGHT_OPS_HELD), which the build leaves alone
        self.tickets = 0  # each team's tickets at the round's start, from match.txt; 0: the level's own (read_match)
        # The round's time (match.txt's fourth and fifth values, 9 Dec 2026): the limit in minutes (0 none) and the
        # seconds left (-1 none) as of `time_at` (time.monotonic()), for the players' time above the ticket bars.
        self.time_limit, self.time_left, self.time_at = 0, -1.0, 0.0
        self.ramp_from = time.monotonic()
        self.round_from = time.monotonic()  # Daybreak: when this round's sunrise was (Back to Daybreak's clock)
        self.paused = False  # Daybreak: its clock waits while nobody is on the server (advance)
        self.pings = {}  # a joined player's name -> (their ping in ms, when they said it): the scoreboards' ping

    # Night Ops (16 Nov 2026, TekRantGaming: the night maps gone, "we would just start the match to always be at a set
    # time the full time so could have night ops maps"): a Night Ops server's world is the day and night cycle held at
    # this hour for the whole match. 20 Nov 2026, his presets: "time of day should be 1900h and is locked at that time";
    # the weather follows the tickets. 25 Nov 2026, TekRantGaming: 1830h instead ("it looks a lot better at 1830 hours").
    NIGHT_OPS_HOUR = 18.5
    # The storm's build over a round (TekRantGaming, 20 Nov 2026: "a nice clear day at the start ... we still want to see
    # the stars, and then the cloud coverage slowly builds up ... the weather gets stronger up until the point at the end
    # of the game. Now it's all based on tickets ... I do want a good chunk of the first half of the game to be rain
    # free"; 100% with 80% of the match gone). The progress is the share of its tickets the team with fewer left has
    # lost (match.txt, match_rules.cpp). Each row: progress, cloud cover, weather, fog (distance and ground); between two
    # rows the values go in a straight line, and players' games ease each change over about 25 s. Since pull request 62
    # the weather is a hurricane that forms at sea from 25%, rains where it is past 75% and covers the whole map at
    # 100% (85% left the carrier dry, run night048g). The progress never goes back within a round; a new round starts
    # clear. On a Night Ops server these four are the build's, except what an admin sets this round (NIGHT_OPS_HELD).
    NIGHT_OPS_STAGES = (
        (0.00, 0.15, 0.00, 0.00),  # a clear night: stars and the moon
        (0.40, 0.15, 0.00, 0.00),  # still clear at 40%
        (0.55, 0.60, 0.30, 0.00),  # the clouds gather, the storm forms out at sea: far lightning, no rain on the map
        (0.80, 0.90, 1.00, 0.50),  # it rolls in: the rain reaches the map about two thirds in, the fog rises with it
        (1.00, 0.90, 1.00, 0.50),  # the full storm to the end
    )
    NIGHT_OPS_STAGE_NAMES = ('a clear night', 'the clouds gather', 'the storm rolls in', 'the full storm')
    # An admin's F9 on a Night Ops server (TekRantGaming, 24 Nov 2026: "if an admin chooses to change these mid-game,
    # they should be able to"; they used to snap back to the build). Per setting: what the admin moves is held at their
    # value for the rest of the round, and the build keeps driving the rest (the time moved, the storm still builds;
    # the weather moved, it stays there while the clouds and fog still follow the tickets). The next round starts as
    # a plain Night Ops round (18:30, clear), and the panel's "Back to Night Ops" (ask flag 8) hands everything back to
    # the schedule at once. The settings the build drives: the clock (day and night, hour, a day's minutes), cloud
    # cover, weather, distance fog, ground fog. Cloud rate, wind and cloud height were always the admin's.
    NIGHT_OPS_HELD = ('clock', 'clouds', 'weather', 'fog', 'ground fog')
    # The ask's "touched" mask (world_sync.cpp, 24 Nov 2026, a u16 last after the ground fog's sparseness): which
    # settings the admin moved. A game from before it sends none: a setting then counts as moved when it is not the
    # server's (TOUCHED_BY_VALUE).
    TOUCHED = {'day_night': 1, 'hour': 2, 'day_minutes': 4, 'cover': 8, 'rate': 16, 'weather': 32, 'fog': 64,
               'ground_fog': 128, 'wind': 256, 'cloud_height': 512}

    # Daybreak (TekRantGaming, 26 Nov 2026): "start with the sun just rising on the horizon, and for it to play in real
    # time, so the sun will continue to rise as the game goes on ... I want a storm, not as strong as ... the nighttime
    # one, but a storm nonetheless, is to slowly come in throughout the match. Make sure that you're utilizing all
    # aspects of our new graphics ... a preset a lot like night ops, so that servers can pre-select it." His picks the
    # same day: every round starts again at sunrise; the storm a thunderstorm to 70%; servers only (no Custom Match).
    # 26 Nov 2026, after playing it (the real time sun and the 70% storm): "the storm value was too low ... day break
    # time starts at 06:10 and stays there. follow the same rules as night ops as the storm was too weak and i think
    # ground fog needs to be pulled back a little too". So: held at 06:10 (the sun just up, NativeXRenderer sky.cpp:
    # 70 sin(pi (hour - 6) / 12), about 3 degrees; the lamps nearly out, NXR D175), and Night Ops' build. A day's
    # minutes above 0 would run the clock from there (advance waits while nobody is joined); BF_DEV_DAYBREAK_MINUTES
    # sets them in tests.
    DAYBREAK_HOUR = 6.0 + 10 / 60.0
    DAYBREAK_DAY_MINUTES = 0.0
    # The build by tickets: Night Ops' rows (clear to 40%, the clouds gathering to 55%, the storm rolling in to 100%
    # weather by 80%, then the full storm, its 60 m mist from 75%), with Daybreak's own columns: progress, cloud cover,
    # weather, distance fog, ground fog, wind. A thinner morning mist at first light than the first cut (35%, was 60%)
    # that burns off by 40%, and less ground fog in the storm than Night Ops' (35%, Night Ops 50%). The wind rises
    # with the storm. Never backwards within a round; a new round is first light again.
    DAYBREAK_STAGES = (
        (0.00, 0.15, 0.00, 0.15, 0.35, 0.15),  # first light: clear, the low sun, a morning haze and a thin mist
        (0.40, 0.15, 0.00, 0.10, 0.10, 0.20),  # still clear at 40%, the mist gone
        (0.55, 0.60, 0.30, 0.10, 0.10, 0.35),  # the clouds gather, the storm forms out at sea: far lightning
        (0.80, 0.90, 1.00, 0.50, 0.35, 0.80),  # it rolls in: rain over the map, lightning, its mist
        (1.00, 0.90, 1.00, 0.50, 0.35, 0.80),  # the full storm to the end
    )
    DAYBREAK_STAGE_NAMES = ('first light', 'the clouds gather', 'the storm rolls in', 'the full storm')
    # The surface fog for the whole round (eased amounts above; its depth and sparseness are not eased by the games,
    # so they stay): calf deep in patches (the first cut's 2 m in wide patches was too much; the game's own default
    # is shin deep and sparse: 0.5 m, 0.7).
    DAYBREAK_GROUND_FOG_HEIGHT, DAYBREAK_GROUND_FOG_SPARSE = 1.2, 0.6
    # What its build drives, and so what an admin's F9 holds for the round: Night Ops' and the wind.
    DAYBREAK_HELD = NIGHT_OPS_HELD + ('wind',)

    @staticmethod
    def stage_values(rows, names, progress):
        """A schedule's values at a round's progress (0 to 1): each column after the progress in a straight line
        between two rows, and the stage's index (the first up to the second row, then one stage for each row after
        it, the last row's from its start)."""
        p = max(0.0, min(1.0, progress))
        i = 0
        while i < len(rows) - 2 and p > rows[i + 1][0]:
            i += 1
        a, b = rows[i], rows[i + 1]
        t = 0.0 if b[0] <= a[0] else max(0.0, min(1.0, (p - a[0]) / (b[0] - a[0])))
        values = tuple(a[k] + (b[k] - a[k]) * t for k in range(1, len(a)))
        stage = 0 if p <= rows[1][0] else min(len(names) - 1, i if p < rows[-2][0] else i + 1)
        return values, stage

    @classmethod
    def night_ops_values(cls, progress):
        """Night Ops' cloud cover, weather and fog at a round's progress (0 to 1), and the stage's index
        (NIGHT_OPS_STAGE_NAMES)."""
        (cover, weather, fog), stage = cls.stage_values(cls.NIGHT_OPS_STAGES, cls.NIGHT_OPS_STAGE_NAMES, progress)
        return cover, weather, fog, stage

    @classmethod
    def daybreak_values(cls, progress):
        """Daybreak's cloud cover, weather, distance fog, ground fog and wind at a round's progress, and the stage's
        index (DAYBREAK_STAGE_NAMES)."""
        values, stage = cls.stage_values(cls.DAYBREAK_STAGES, cls.DAYBREAK_STAGE_NAMES, progress)
        return values + (stage,)

    # Reborn Operations: what a Daytime (Classic) round leaves the owner's (the manager's "stay for every round").
    OWNER_KEEPS = ('wind', 'rate', 'cloud_height')

    @property
    def scheduled(self):
        """An event server (Night Ops or Daybreak): its schedule drives the world, the tickets its storm."""
        return self.night_ops or self.daybreak

    @property
    def event_name(self):
        return 'Night Ops' if self.night_ops else 'Daybreak' if self.daybreak else 'Daytime (Classic)' if self.plain else ''

    @property
    def round_time(self):
        """The round now as Reborn Operations says it: 'night', 'dawn', 'plain' or '' (Classic)."""
        return 'night' if self.night_ops else 'dawn' if self.daybreak else 'plain' if self.plain else ''

    def event_fog(self):
        """The surface fog's depth and sparseness for the event now running: Daybreak's calf deep patches, else the
        games' own (0.5 m, 0.7). Set at every switch (a night round after a dawn one must not keep the dawn's fog)."""
        if self.daybreak:
            self.ground_fog_height = self.DAYBREAK_GROUND_FOG_HEIGHT
            self.ground_fog_sparse = self.DAYBREAK_GROUND_FOG_SPARSE
        else:
            self.ground_fog_height, self.ground_fog_sparse = 0.5, 0.7

    def switch_event(self, time_, round_map, next_time, next_map, first):
        """Reborn Operations: the server's rotation dealt the next round (rotation_event.txt, written as the next level
        is asked for). Its time becomes the event: the hour, the stage table from its start, the surface fog, the wind;
        an admin's settings of the round before end. first: the file's first read (this host just started, perhaps
        mid-round): the event is taken, and the round's progress from match.txt as ever."""
        night, dawn, plain = time_ == 'night', time_ == 'dawn', time_ == 'plain'
        self.round_map, self.next_time, self.next_map = round_map, next_time, next_map
        if not (night or dawn or plain):
            return
        was = self.event_name
        self.night_ops, self.daybreak, self.plain = night, dawn, plain
        self.weather_system = self.base_weather_system or self.scheduled
        self.event_fog()
        if not dawn:
            self.wind = self.base_wind  # Night Ops' wind is the server's own (Daybreak's storm drove it)
        self.rate, self.cloud_height = self.base_rate, self.base_cloud_height  # the owner's, every round
        self.held = set()
        if plain:
            # A plain round: the original game's daytime world (CLASSIC_WORLD; its wind, cloud change rate and cloud
            # height the server's own), no storm, no event clock. Not locked as a Classic server's is: the server stays
            # Reborn Operations.
            self.advance()
            for key, value in CLASSIC_WORLD.items():
                if key not in self.OWNER_KEEPS:
                    setattr(self, key, value)
        else:
            self.night_ops_clock()
        self.stage = -1
        if not first:
            # The next level is loading: match.txt shows the last round until the new one's ticket counters are made
            # (match_rules.cpp), and its storm must not come back. Its rows are passed over until the round changes.
            self.stale_round = self.round
            self.ramp_from = self.round_from = time.monotonic()
            if not plain:
                self.set_night_ops(0.0)
        self.host.note('world: Reborn Operations: %s on %s%s (%s); next %s' % (
            self.event_name, round_map or '?', ' as the level loads' if not first else '',
            'was %s' % was if was and was != self.event_name else 'the same time as before' if was else 'the first round',
            self.next_said() or 'not dealt yet'))

    def next_said(self):
        name = TIME_SAID.get(self.next_time, '')
        return '%s on %s' % (name, self.next_words(self.next_map, self.next_mode)) if name and self.next_map else ''

    def sides_change(self):
        """Rush plays each map twice: the first of its two rounds is on, the next one is the same map."""
        said = self.now_read[1]
        return said.get('half') == '1' and said.get('mode') == 'rush'

    def next_words(self, title, mode):
        return '%s (Rush, the sides change)' % title if title and self.sides_change() else map_words(title, mode)

    # The round now and the next, with their modes (0.4.9): the server's rotation_now.txt, written before the level loads:
    # "<number> <map> <mode> <time> <next map> <next mode> <next time>", tab separated. {} with a server from before it.
    # From 0.4.9.2 four more: the round on this map (1 or 2 in Rush, else empty) and the map, mode and time a skip brings.
    now_file = ''
    now_read = (None, {})
    now_mode = next_mode = ''

    def read_round(self):
        try:
            st = os.stat(self.now_file)
            if self.now_read[0] != (st.st_mtime_ns, st.st_size):
                with open(self.now_file, encoding='utf-8') as f:
                    parts = f.read().rstrip('\r\n').split('\t')
                if len(parts) < 7:
                    return self.now_read[1]
                self.now_read = (st.st_mtime_ns, st.st_size), dict(zip(
                    ('number', 'map', 'mode', 'time', 'next_map', 'next_mode', 'next_time',
                     'half', 'skip_map', 'skip_mode', 'skip_time'), parts))
        except (OSError, ValueError):  # (none, or written this moment: what it last said)
            pass
        said = self.now_read[1]
        self.now_mode, self.next_mode = said.get('mode', ''), said.get('next_mode', '')
        return said

    def read_event(self):
        """Reborn Operations: the server's rotation_event.txt ("<number> <time> <map> <next time> <next map>", tab
        separated): a new number is a new round dealt."""
        if not self.reborn_ops or not self.event_file:
            return
        try:
            with open(self.event_file, encoding='utf-8') as f:
                parts = f.read().rstrip('\r\n').split('\t')
            seq = int(parts[0])
        except (OSError, ValueError, IndexError):
            return
        if len(parts) < 5 or seq == self.event_seq:
            return
        first = self.event_seq is None
        self.event_seq = seq
        self.switch_event(parts[1], parts[2], parts[3], parts[4], first)

    def announce(self):
        """Reborn Operations: a chat line 15 s into each round (the players' games are in the level by then): the round
        and the next, so nobody is surprised by the time of the next map."""
        if not self.reborn_ops or self.announced == self.round or not self.announce_at or time.monotonic() < self.announce_at:
            return
        self.announced = self.round
        self.read_round()
        text_ = 'Reborn Operations: %s on %s.' % (self.event_name, map_words(self.round_map or 'this map', self.now_mode))
        if self.next_said():
            text_ += ' Next round: %s.' % self.next_said()
        comms = getattr(self.host, 'comms', None)
        if comms is not None and hasattr(comms, 'server_chat'):
            comms.server_chat(text_)

    @property
    def event_held(self):
        return self.DAYBREAK_HELD if self.daybreak else self.NIGHT_OPS_HELD

    def apply_map(self, path):
        """A custom map's own world (the map editor's Environment tab: its file's [world] table, bf/src/map_file.h
        World), taken when the server starts playing it. A Night Ops server keeps its night (its time and day and
        night); the weather, fog, clouds and wind follow the map. Unreadable or no [world]: nothing changes."""
        try:
            import tomllib
            with open(path, 'rb') as f:
                w = tomllib.load(f).get('world')
        except Exception:
            return False
        if not isinstance(w, dict):
            return False
        num = lambda k, d, lo, hi: max(lo, min(hi, float(w.get(k, d)))) if isinstance(w.get(k, d), (int, float)) else d
        if not self.night_ops:
            self.day_night = bool(w.get('day_night', False))
            self.hour = num('hour', 16.0, 0.0, 24.0) % 24.0
            self.day_minutes = num('day_minutes', 0.0, 0.0, 1440.0)
        self.cover, self.rate = num('cloud_cover', 0.35, 0.0, 1.0), num('cloud_rate', 0.33, 0.0, 1.0)
        self.weather, self.fog = num('weather', 0.0, 0.0, 1.0), num('fog', 0.0, 0.0, 1.0)
        self.ground_fog, self.wind = num('ground_fog', 0.0, 0.0, 1.0), num('wind', 0.3, 0.0, 1.0)
        self.cloud_height = num('cloud_height', 450.0, 200.0, 1500.0)
        self.host.note('world: the map\'s own (%.1f h, clouds %.0f%%, weather %.0f%%, fog %.0f%%)' %
                       (self.hour, self.cover * 100, self.weather * 100, self.fog * 100))
        return True

    def configure(self, args):
        clamp = lambda v, lo, hi: max(lo, min(hi, float(v)))
        self.night_ops = bool(getattr(args, 'night', False))
        self.daybreak = bool(getattr(args, 'daybreak', False)) and not self.night_ops
        # Reborn Operations: its first time until the server's rotation says which round runs (read_event).
        self.reborn_ops = getattr(args, 'event', '') == 'reborn_ops'
        self.times = [t for t in event_times(getattr(args, 'times', '') or 'night,dawn')] if self.reborn_ops else []
        self.event_file = getattr(args, 'event_file', '') or '' if self.reborn_ops else ''
        self.event_seq, self.stale_round, self.announced, self.announce_at = None, None, None, 0.0
        self.round_map = self.next_time = self.next_map = ''
        self.plain = False
        if self.reborn_ops:
            self.night_ops, self.daybreak = self.times[0] == 'night', self.times[0] == 'dawn'
            self.plain = self.times[0] == 'plain'
        self.day_night = bool(args.day_night)
        self.hour = clamp(args.time, 0, 24) % 24
        self.day_minutes = clamp(args.day_minutes, 0, 1440)
        self.event_fog()
        if self.scheduled:
            self.night_ops_clock()
        self.cover, self.rate = clamp(args.cloud_cover, 0, 1), clamp(args.cloud_rate, 0, 1)
        self.weather = clamp(args.weather, 0, 1)
        self.fog, self.ground_fog = clamp(args.fog, 0, 1), clamp(args.ground_fog, 0, 1)
        self.wind = self.base_wind = clamp(args.wind, 0, 1)
        self.cloud_height = clamp(args.cloud_height, 100, 1500)
        self.base_rate, self.base_cloud_height = self.rate, self.cloud_height
        # The weather by category (13 Dec 2026): --weather-preset names the preset and brings its storm type,
        # temperature and dust (each still set apart by --storm-type, --temperature, --dust); the clouds, weather, wind
        # and fog are the ones given (the manager writes the preset's into them). Without it (a config from before), the
        # preset its weather falls in, and the temperature and dust as they were (15, 0).
        name = getattr(args, 'weather_preset', '') or ''
        found = preset_from_id(name) if name else None
        if name and found is None and name not in ('custom', 'none'):
            self.host.note('world: unknown weather preset %r: none' % name)
        if not name:
            found = preset_from_id(preset_from_old(self.weather, getattr(args, 'storm_type', None) or 0))
        self.line, self.level = found if found else (LINE_CUSTOM, LEVEL_CUSTOM)
        row = preset_values(self.line, self.level) if found else None
        given_type = getattr(args, 'storm_type', None)
        self.storm_type = (1 if given_type == 1 else 0) if given_type is not None else (
            WEATHER_LINES[self.line][2] if found else 0)
        given = getattr(args, 'temperature', None)
        self.temperature = clamp(given if given is not None else (row[4] if row else 15.0), -60, 60)
        given = getattr(args, 'dust', None)
        self.dust = clamp(given if given is not None else (row[5] if row else 0.0), 0, 1)
        self.aurora = int(getattr(args, 'aurora', 0) or 0)  # D661
        self.date = min(365, max(0, int(getattr(args, 'date', 0) or 0)))  # D662
        # D254 (the user, 28 Nov 2026): the weather system (the renderer's sky, volumetric clouds, rain and storm in
        # every player's game) only when the server's Weather switch is on, or an event has it. Off, players' games
        # draw the game's own sky, graded for the hour, and the world has no rain or fog.
        self.xmas_storm = not getattr(args, 'no_christmas_storm', False)  # D545
        top = getattr(args, 'christmas_storm_max', 'medium') or 'medium'
        self.xmas_max = WEATHER_LEVELS.index(top) if top in WEATHER_LEVELS[1:] else 2
        self.xmas_medium = min(1.0, max(0.0, float(getattr(args, 'christmas_storm_medium', 0.25))))
        timer = getattr(args, 'storm_wander', '') or ''
        try:
            if timer:
                lo, hi, blend = (float(v) for v in timer.split(','))
                self.xmas_timer = (lo, hi, blend)
        except ValueError:
            self.host.note('world: --storm-wander %r is not min,max,blend: 200,300,0.35' % timer)
        self.base_weather_system = bool(getattr(args, 'weather_system', False))
        self.weather_system = self.base_weather_system or self.scheduled
        if not self.weather_system:
            self.weather = self.fog = self.ground_fog = 0.0
        # Classic or customised (CLASSIC_WORLD): a Classic server's world is the original game's whatever it was given.
        self.custom = not self.scheduled and custom_world(args)
        self.classic = not self.scheduled and not self.custom and not self.reborn_ops
        if self.classic or self.plain:
            for key, value in CLASSIC_WORLD.items():
                if not (self.plain and key in self.OWNER_KEEPS):  # a first Daytime round keeps the owner's three
                    setattr(self, key, value)
            self.line, self.level, self.temperature, self.dust, self.storm_type = LINE_CUSTOM, LEVEL_CUSTOM, 15.0, 0.0, 0
            self.aurora = self.date = 0
            self.base_wind = self.wind
        self.round, self.progress, self.stage = None, 0.0, -1
        self.held = set()
        self.match_file, self.match_read = getattr(args, 'match_file', '') or '', 0.0
        self.now_file = os.path.join(os.path.dirname(args.map_file), 'rotation_now.txt') if getattr(args, 'map_file', '') else ''
        if self.scheduled:
            self.set_night_ops(0.0)
        # Player IDs as the game shows them (eight hex digits, the low half of the XUID).
        self.admins = {a.strip().upper().rjust(8, '0') for a in args.admins.replace(';', ',').replace(' ', ',').split(',')
                       if a.strip()}
        self.key = args.admin_key
        self.host.note('world: %s' % self.said())
        self.host.note('world: %s' % self.climate_said())
        if self.classic:
            self.host.note("world: Classic: the original game's world, locked (an admin's F9 change is refused); "
                           'listed as Classic')
        elif self.custom:
            self.host.note("world: customised (the host's own world): listed as Reborn Operations")

    def climate_said(self):
        return 'weather preset %s, storm type %s, temperature %.1f C, dust %.0f%%, aurora %d, date %d' % (
            preset_id(self.line, self.level) if self.line != LINE_CUSTOM else 'none',
            'hurricane' if self.storm_type == 1 else 'storm', self.temperature, self.dust * 100, self.aurora,
            self.date)

    def read_climate(self, name, data, at):
        """An admin's change, after its touched mask (at + 49): the storm's type (at + 38) and, from a game since 13 Dec
        2026, the weather's line and level, temperature and dust (two bytes and two floats). A game from before sends
        neither."""
        before = self.climate_said()
        if len(data) >= at + 39:
            self.storm_type = 1 if data[at + 38] == 1 else 0
        if len(data) >= at + 59:
            line, level = data[at + 49], data[at + 50]
            temperature, dust = struct.unpack_from('>2f', data, at + 51)
            self.line = line if line < len(WEATHER_LINES) else LINE_CUSTOM
            self.level = level if level < len(WEATHER_LEVELS) else LEVEL_CUSTOM
            self.temperature = max(-60.0, min(60.0, temperature if math.isfinite(temperature) else 15.0))
            self.dust = max(0.0, min(1.0, dust if math.isfinite(dust) else 0.0))
        if len(data) >= at + 60:  # D661 (a game from before 16 Dec 2026 sends none)
            self.aurora = min(4, data[at + 59])
        if len(data) >= at + 62:  # D662 (the same)
            self.date = min(365, struct.unpack_from('>H', data, at + 60)[0])
        if self.climate_said() != before:
            self.host.note('world: %s set %s' % (name or 'an admin', self.climate_said()))

    def said(self):
        return ('day and night %s, %.1f h, a day in %.0f min, clouds %.0f%% at rate %.0f%%, weather %.0f%%, fog %.0f%%, '
                'ground fog %.0f%%, wind %.0f%%, cloud height %.0f m, weather system %s') % (
            'on' if self.day_night else 'off', self.hour, self.day_minutes, self.cover * 100, self.rate * 100,
            self.weather * 100, self.fog * 100, self.ground_fog * 100, self.wind * 100, self.cloud_height,
            'on' if self.weather_system else 'off')

    def set_night_ops(self, progress):
        """An event's build (Night Ops or Daybreak) at a round's progress, on every setting an admin has not set this
        round (held)."""
        self.progress = progress
        if self.daybreak:
            cover, weather, fog, ground_fog, wind, stage = self.daybreak_values(progress)
            names = self.DAYBREAK_STAGE_NAMES
        else:
            cover, weather, fog, stage = self.night_ops_values(progress)
            ground_fog, wind, names = fog, None, self.NIGHT_OPS_STAGE_NAMES
        if 'clouds' not in self.held:
            self.cover = cover
        if 'weather' not in self.held:
            self.weather = weather
        if 'fog' not in self.held:
            self.fog = fog
        if 'ground fog' not in self.held:
            self.ground_fog = ground_fog
        if wind is not None and 'wind' not in self.held:  # Night Ops' wind was always the admin's
            self.wind = wind
        if stage != self.stage:
            self.stage = stage
            self.host.note('world: %s at %.0f%% of the round: %s, %s%s' % (
                self.event_name, progress * 100, names[stage], self.said(), self.held_said()))

    def held_said(self):
        held = [h for h in self.event_held if h in self.held]
        return '; held by an admin this round: %s' % ', '.join(held) if held else ''

    def night_ops_clock(self):
        """An event's clock at a round's start: Night Ops' held at 18:30, Daybreak's from sunrise in real time."""
        self.advance()  # the time so far on the old clock (and the clouds' clocks), so it runs from now
        if self.daybreak:
            minutes = self.DAYBREAK_DAY_MINUTES
            test = os.environ.get('BF_DEV_DAYBREAK_MINUTES', '')  # tests: a faster day
            if test:
                try:
                    minutes = max(1.0, min(1440.0, float(test)))
                except ValueError:
                    pass
            self.day_night, self.hour, self.day_minutes = True, self.DAYBREAK_HOUR, minutes
        else:
            self.day_night, self.hour, self.day_minutes = True, self.NIGHT_OPS_HOUR, 0.0

    def night_ops_back(self, who):
        """An event: everything an admin set this round back on the schedule (the panel's "Back to Night Ops" or
        "Back to Daybreak"). Daybreak's clock goes back to where the round's own would be: sunrise plus the round's
        time so far."""
        if not self.scheduled or not self.held:  # on it already (the panel sends it until an answer says so)
            return
        had = self.held_said()
        self.held = set()
        self.night_ops_clock()
        if self.daybreak and self.day_minutes > 0:
            self.hour = (self.hour + (time.monotonic() - self.round_from) / (self.day_minutes * 60) * 24) % 24
        self.stage = -1  # says the stage again
        self.host.note('world: %s put %s back on its schedule (%s)' % (who or 'an admin', self.event_name,
                                                                         had.lstrip('; ')))
        self.set_night_ops(self.progress)

    def match(self, round_number, left):
        """An event server: the round's progress from the server (round number, the share of tickets the team with fewer
        still has): the clouds, weather and fog of NIGHT_OPS_STAGES or DAYBREAK_STAGES. A new round starts clear, and
        on Daybreak at sunrise again (TekRantGaming, 26 Nov 2026: back at sunrise every round)."""
        if not self.scheduled:
            if self.plain:  # Reborn Operations' plain round: no build, but its round kept (the next switch's stale row)
                if self.stale_round is not None and round_number == self.stale_round:
                    return
                self.stale_round = None
                if round_number != self.round:
                    self.round = round_number
                    self.ramp_from = self.round_from = time.monotonic()
                    self.announce_at = time.monotonic() + 15.0
            return
        if self.stale_round is not None:  # Reborn Operations: the round before a switch, still in match.txt
            if round_number == self.stale_round:
                return
            self.stale_round, self.round = None, None  # the new level's first round: a fresh start below
        progress = max(0.0, min(1.0, 1.0 - left))
        # tests: the whole build in this many seconds, not the tickets
        test = os.environ.get('BF_DEV_NIGHT_RAMP', '') or os.environ.get('BF_DEV_EVENT_RAMP', '')
        if test:
            try:
                progress = min(1.0, (time.monotonic() - self.ramp_from) / max(1.0, float(test)))
            except ValueError:
                test = ''
        if self.storm_cap is not None:
            progress = min(progress, self.storm_cap)
        if self.storm_floor is not None and round_number == self.round:
            progress = max(progress, self.storm_floor)
        if round_number != self.round:
            if self.round is not None:
                self.host.note('world: %s round %s starts %s%s' % (
                    self.event_name, round_number, 'at sunrise' if self.daybreak else 'clear',
                    ', the last round\'s admin settings ended' if self.held else ''))
            # An admin's settings last the round: the next is a plain event round. Reborn Operations: always (its
            # clock and holds are the round's; a restart of the same level keeps the round's time: the time is the
            # rotation's pair, never counted from the rounds).
            if self.held or self.daybreak or self.reborn_ops:
                self.held = set()
                self.night_ops_clock()
            self.round, self.stage = round_number, -1
            self.storm_floor = None  # (the round before's show's; the new round's show sets its own)
            self.ramp_from = self.round_from = time.monotonic()
            if self.reborn_ops:
                self.announce_at = time.monotonic() + 15.0
            self.set_night_ops(0.0 if not test else progress)
            return
        if progress > self.progress + 1e-6:
            self.set_night_ops(progress)

    def read_match(self, every=0.5):
        """Night Ops: the round and its tickets from the server's match.txt (match_rules.cpp writes it each second it
        changes), read at most every `every` seconds: on players' asks too, not only the 5 s heartbeat, so a new round's
        clear night reaches their games within a second of its load (TekRantGaming, 20 Nov 2026: the last round's storm
        was seen and heard at the next one's start).

        Every server (24 Nov 2026): the third value is each team's tickets at the round's start (automatic tickets
        scaled to the server's size, or the owner's count; match_rules.cpp), for the players' HUD ticket bars."""
        now = time.monotonic()
        if self.reborn_ops and now - self.event_read >= min(every, 0.5):
            self.event_read = now
            self.read_event()  # Reborn Operations: a new round dealt, before its match rows
        if not self.match_file or now - self.match_read < every:
            self.announce()
            return
        self.match_read = now
        try:
            with open(self.match_file, encoding='utf-8') as f:
                parts = f.read().split()
            if len(parts) >= 3:
                tickets = max(0, min(0xFFFF, int(parts[2])))
                if tickets != self.tickets:
                    self.host.note('world: each team starts the round with %d tickets' % tickets)
                    self.tickets = tickets
            if len(parts) >= 5:
                # the file's age: the server writes it each second while a limit runs (match_rules.cpp)
                age = max(0.0, time.time() - os.stat(self.match_file).st_mtime)
                self.time_limit = max(0, min(0xFFFF, int(parts[3])))
                self.time_left, self.time_at = float(parts[4]), now - age
            if len(parts) >= 2:
                self.match(int(parts[0]), float(parts[1]))
        except (OSError, ValueError):
            pass
        self.announce()

    def round_clock(self):
        """(Not round_time: that name is the Reborn Operations round's time, a property above; a method of the same
        name replaced it and the heartbeat died on its first beat, 10 Dec 2026.)
        The time limit (minutes) and the round's seconds left for a world answer; (0, -1.0) for none, and when
        match.txt has not been written for 5 s (no round running: between levels, or the server stopped)."""
        if self.time_limit <= 0 or self.time_left < 0:
            return 0, -1.0
        since = time.monotonic() - self.time_at
        if since > 5.0 and self.time_left - since > 0:
            return 0, -1.0
        return self.time_limit, max(0.0, self.time_left - since)

    def advance(self):
        now = time.monotonic()
        dt, self.at = now - self.at, now
        # Daybreak's sun waits for players (26 Nov 2026, US Central: a round on a server nobody is on lasts hours, so
        # the first to join found mid morning): while no player is joined (bots never are), its clock stands still,
        # the round's own too (Back to Daybreak), unless an admin set the clock. (Since its clock is held at 06:10,
        # only when DAYBREAK_DAY_MINUTES or a test's BF_DEV_DAYBREAK_MINUTES runs it.)
        paused = (self.daybreak and self.day_minutes > 0 and 'clock' not in self.held and
                  not self.host.player_names())
        if paused != self.paused:
            self.paused = paused
            self.host.note('world: Daybreak: nobody on the server, the sun waits' if paused else
                           'world: Daybreak: a player is on, the sun rises from %.2f h' % self.hour)
        if paused:
            self.round_from += dt
        elif self.day_night and self.day_minutes > 0:
            hour = self.hour + dt / (self.day_minutes * 60) * 24
            if hour >= 24 and self.date:
                self.date = self.date % 365 + 1  # D662: midnight
            self.hour = hour % 24
        self.seconds += dt
        self.evolve += dt * self.rate

    def christmas_weights(self):
        """D545: the Christmas storm's picks by level: Light 1 - the medium share, the levels over it to
        --christmas-storm-max the share between them."""
        share = min(1.0, max(0.0, self.xmas_medium))
        over = max(1, self.xmas_max - 1)
        return tuple(1.0 - share if level == 1 else share / over if 1 < level <= self.xmas_max else 0.0
                     for level in range(len(WEATHER_LEVELS)))

    def christmas_storm(self, now):
        """D545 (the user: "Christmas event snow weather have dynamic storm enabled following our new dynamic storm
        rules"): while the server's Christmas event is on (events.json), the world is D522's dynamic storm on the
        blizzard line, wandering Storm - Light to Medium on its timer; every player's game takes it (its own hour, cold
        and lying snow are the event's). Not on an event server (Night Ops, Daybreak: their schedules drive the world).
        When the event ends, the world as it was before."""
        # Not on a Classic server either (the original game's world, locked: its players' games would refuse the storm
        # and say so once a minute). Merge fix, 14 Dec 2026.
        event = bool(getattr(self.host.comms, 'events_flags', 0) & EVENT_CHRISTMAS)
        if not event:
            self.xmas_admin = False
        # D610 (TekRantGaming, 14 Dec 2026: the boss fight's weather "too intense", he wants "a nice Sunny day with
        # light snowfall"): no storm while a boss round runs (server/xmas_boss.py's phase); the players' games draw the
        # boss round's own sunny sky and light snow (christmas.cpp). It wanders again from the next round that is not.
        xmas = getattr(self.host, 'xmas', None)
        boss = xmas is not None and getattr(xmas, 'phase', 0) != 0
        # D613: a Present Run round too (server/xmas_presents.py's phase): Iwo Jima's own sunny look, as the boss round's.
        presents = getattr(self.host, 'presents', None)
        boss = boss or (presents is not None and getattr(presents, 'phase', 0) != 0)
        on = (self.xmas_storm and not getattr(self, 'scheduled', False) and not getattr(self, 'classic', False) and
              event and not self.xmas_admin and not boss)
        dt = 0.0 if self.xmas_at is None else now - self.xmas_at
        self.xmas_at = now
        if not on:
            if self.xmas_wander is not None and self.xmas_admin:
                # D609: an admin's world: the storm stops where it is, nothing put back over what the admin set.
                self.xmas_wander = self.xmas_saved = None
                self.host.note('world: the Christmas event\'s storm stops: an admin set the world (D609)')
            elif self.xmas_wander is not None and getattr(self, 'scheduled', False):
                # A Reborn Operations rotation went from a plain round to Night Ops or Daybreak: that round's own world
                # is already set (switch_event); the plain round's, weather system off, must not be put back over it.
                # Merge fix, 14 Dec 2026.
                self.xmas_wander = self.xmas_saved = None
                self.host.note('world: the Christmas event\'s storm stops for the scheduled round')
            elif self.xmas_wander is not None:
                (self.cover, self.weather, self.wind, self.fog, self.temperature, self.dust, self.line, self.level,
                 self.storm_type, self.weather_system) = self.xmas_saved
                self.xmas_wander = self.xmas_saved = None
                self.host.note('world: %s, the world back to %s' % (
                    'a boss or Present Run round: the Christmas event\'s storm stops for it (D610, D613)' if boss and event
                    else 'the Christmas event ended', self.said()))
            return
        w = self.xmas_wander
        if w is None:
            self.xmas_saved = (self.cover, self.weather, self.wind, self.fog, self.temperature, self.dust, self.line,
                               self.level, self.storm_type, self.weather_system)
            lo, hi, blend = self.xmas_timer
            # Storm - Light to --christmas-storm-max (Medium by default; the user: "Light to Medium only"), Light the
            # most common (the user: "Let's have light storm be what rolls most commonly, with a less-than-common
            # chance to roll a medium storm"): the rest, --christmas-storm-medium (0.25), shared by the levels over
            # Light. The first level by the same weights; a pick of the level it is at holds it another interval.
            weights = self.christmas_weights()
            seed = int(time.time() * 1000) & 0xFFFFFFFF
            first = StormWander(BLIZZARD, 1, preset_values(BLIZZARD, 1), seed ^ 0x5A5A, lo, hi, blend, weights).pick()
            w = self.xmas_wander = StormWander(BLIZZARD, first, preset_values(BLIZZARD, first), seed, lo, hi, blend,
                                               weights)
            self.line, self.level, self.storm_type, self.weather_system = BLIZZARD, first, 0, True
            (self.cover, self.weather, self.wind, self.fog, self.temperature, self.dust) = w.now
            self.host.note('world: the Christmas event\'s storm (D545) wanders from %s: the next change in %.0f s' %
                           (preset_id(BLIZZARD, first), w.interval))
            return
        # D617 (TekRantGaming, 14 Dec 2026: "the weather is again to strong on the CTF mode can you reducse the
        # intensity"): a Capture the Flag round (server/xmas_ctf.py's phase) holds a calm snowy day of its own, overcast
        # with a gentle snowfall and little fog, instead of the storm's Light to Medium; the storm wanders on underneath
        # and takes over again from the next round.
        ctf = getattr(self.host, 'ctf', None)
        calm = ctf is not None and getattr(ctf, 'phase', 0) != 0
        stepped = w.step(dt)
        if calm:
            # Snow only with the Christmas event (TekRantGaming, 15 Dec 2026: snow is the event's alone): a community
            # Reborn Operations server's CTF round (0.4.8.11) is the same calm day, its storm's own temperature.
            snowy = christmas_listed(self.host)
            if getattr(self, 'ctf_calm', None) != snowy:
                self.host.note('world: a Capture the Flag round: a calm %s day (D617), not the storm' % ('snowy' if snowy else 'overcast'))
            self.ctf_calm = snowy
            (self.cover, self.weather, self.wind, self.fog, self.temperature, self.dust) = CTF_CALM
            if not snowy:
                self.temperature = max(w.now[4], 5.0)
            self.level = 0
            return
        if getattr(self, 'ctf_calm', None) is not None:
            self.ctf_calm = None
            (self.cover, self.weather, self.wind, self.fog, self.temperature, self.dust) = w.now
            self.host.note('world: the Capture the Flag round is over: the storm again')
        if stepped:
            self.host.note('world: the storm turns from %s to %s over %.0f s; the next change in %.0f s' %
                           (WEATHER_LEVELS[w.from_level], WEATHER_LEVELS[w.to_level], w.duration, w.interval))
        if w.duration > 0:
            (self.cover, self.weather, self.wind, self.fog, self.temperature, self.dust) = w.now
        level = w.level()
        if level != self.level:
            self.level = level
            self.host.note('world: the storm is now %s (clouds %.0f%%, weather %.1f%%, wind %.0f%%, fog %.0f%%)' %
                           (preset_id(BLIZZARD, level), self.cover * 100, self.weather * 100, self.wind * 100,
                            self.fog * 100))

    # "Skip to the next map" (the players' F9 panel; an ask with flag 16 and its own number, sent three times): the
    # server ends the match as its time limit would and goes on to its rotation's next map with everybody in it
    # (bf/src/match_rules.cpp reads skip_map.txt beside match.txt: "<number> <who>").
    SKIP_PAUSE = 10.0  # seconds before another ask counts
    skip_id = b''
    skip_at = None
    skip_from = None

    def skip_file(self):
        match = getattr(self, 'match_file', '')
        return os.path.join(os.path.dirname(match), 'skip_map.txt') if match else ''

    def next_map_said(self):
        """The map that a skip brings. A skip leaves both rounds of a map of Rush."""
        said = self.read_round()
        if self.sides_change() and said.get('skip_map'):
            words, name = map_words(said['skip_map'], said.get('skip_mode', '')), TIME_SAID.get(said.get('skip_time', ''))
            return '%s on %s' % (name, words) if name else words
        return self.next_said() or getattr(self.host, 'next_map', '')

    def skip_coming(self):
        """From an ask on until the map has changed, a minute and a half at the longest (a rotation of one map)."""
        return (self.skip_at is not None and time.monotonic() - self.skip_at < 90 and
                self.skip_from == (getattr(self.host, 'map_now', ''), self.round))

    def skip_map(self, name, number):
        if number == self.skip_id:
            return
        self.skip_id = number
        if self.skip_coming() or self.skip_at is not None and time.monotonic() - self.skip_at < self.SKIP_PAUSE:
            return
        path = self.skip_file()
        try:
            with open(path + '.tmp', 'w', encoding='utf-8') as f:
                f.write('%s %s\n' % (number.hex(), ' '.join(str(name).split())[:40]))
            os.replace(path + '.tmp', path)
        except OSError as e:
            self.host.note('match: the map could not be skipped: %s' % e)
            return
        self.skip_at = time.monotonic()
        self.skip_from = (getattr(self.host, 'map_now', ''), self.round)
        upcoming = self.next_map_said()
        said = 'An admin ended this match.' + (' Next: %s.' % upcoming if upcoming else '')
        self.host.note('match: %s skips the map; next %s' % (name or 'an admin', upcoming or 'not known'))
        comms = getattr(self.host, 'comms', None)
        if comms is not None and hasattr(comms, 'server_chat'):
            comms.server_chat(said)
            comms.broadcast(said, seconds=8)

    def skip_answer(self):
        upcoming = self.next_map_said().encode('utf-8')[:80]
        return b'BF43SKIP' + bytes([1, 1 if self.skip_coming() else 0, len(upcoming)]) + upcoming

    def admin(self, name, key, addr):
        if key:
            tries = self.key_tries.setdefault(addr[0], [0, time.monotonic()])
            if time.monotonic() - tries[1] > 60:
                tries[0], tries[1] = 0, time.monotonic()
            tries[0] += 1
            if len(self.key_tries) > 1024:
                self.key_tries.clear()
            if tries[0] > 10:  # ten tries a minute from one address: the rest refused unread
                return False
        if self.key and hmac.compare_digest(str(key), str(self.key)):
            return True
        return any(p.state == 'joined' and p.player and p.player.name == name and p.addr[0] == addr[0] and
                   '%08X' % (p.player.xuid & 0xFFFFFFFF) in self.admins for p in self.host.peers.values())

    def ping_list(self):
        """BF43PNGL: version, a count, then each joined player's ping (u16 ms, 0xFFFF not known: a game from before
        20 Nov 2026) and name (a length byte and text), for the players' scoreboards (bf/src/world_sync.cpp). Version 2:
        every joined player is on it, so a scoreboard row that is not is a bot (bots wear no tag since 20 Nov 2026);
        version 1 when they do not all fit (at most 64, the datagram under 1400 bytes): pings only, nobody taken for a
        bot. Pings heard in the last 10 s."""
        now = time.monotonic()
        for name in [n for n, (_, at) in self.pings.items() if now - at > 10]:
            del self.pings[name]
        names = self.host.player_names()
        names += [n for n in self.pings if n not in names]
        body, count, complete = b'', 0, True
        for name in names:
            raw = name.encode('utf-8')[:64]
            ms = self.pings[name][0] if name in self.pings else 0xFFFF
            entry = struct.pack('>HB', min(ms, 0xFFFF), len(raw)) + raw
            if count >= 64 or len(body) + len(entry) > 1380:
                complete = False
                break
            body += entry
            count += 1
        return b'BF43PNGL' + bytes([2 if complete else 1, count]) + body

    def night_ops_set(self, name, data, at):
        """Night Ops: an admin's change (an ask with flag 1 from `at`): each setting they moved takes their value, and
        those the build drives are held for the rest of the round (NIGHT_OPS_HELD); the rest stay as they are, so the
        asker's copy of a value the build moved since its last answer never sets it back."""
        day_night = data[at] != 0
        values = [v if math.isfinite(v) else 0.0 for v in struct.unpack_from('>8f', data, at + 1)]
        hour, minutes = max(0.0, values[0]) % 24, max(0.0, min(1440.0, values[1]))
        cover, rate, weather, fog, ground_fog, wind = (max(0.0, min(1.0, v)) for v in values[2:8])
        height = None
        if len(data) >= at + 37:
            h = struct.unpack_from('>f', data, at + 33)[0]
            if math.isfinite(h):
                height = max(100.0, min(1500.0, h))
        t = self.TOUCHED
        if len(data) >= at + 49:
            touched = struct.unpack_from('>H', data, at + 47)[0]
        else:  # a game from before the mask: what is not the server's (a step of a slider is 1%, of the time 1 s)
            touched = ((t['day_night'] if day_night != self.day_night else 0) |
                       (t['hour'] if abs(hour - self.hour) > 0.5 / 3600 else 0) |
                       (t['day_minutes'] if abs(minutes - self.day_minutes) > 0.5 else 0))
            for key, v in (('cover', cover), ('rate', rate), ('weather', weather), ('fog', fog),
                           ('ground_fog', ground_fog), ('wind', wind)):
                if abs(v - getattr(self, key)) > 0.005:
                    touched |= t[key]
            if height is not None and abs(height - self.cloud_height) > 0.5:
                touched |= t['cloud_height']
        before, held_before = self.said(), set(self.held)
        if touched & (t['day_night'] | t['hour'] | t['day_minutes']):
            self.day_night, self.hour, self.day_minutes = day_night, hour, minutes
            self.held.add('clock')
        for key, v, held in (('cover', cover, 'clouds'), ('weather', weather, 'weather'), ('fog', fog, 'fog'),
                             ('ground_fog', ground_fog, 'ground fog')):
            if touched & t[key]:
                setattr(self, key, v)
                self.held.add(held)
        if touched & t['rate']:
            self.rate = rate
        if touched & t['wind']:
            self.wind = wind
            if 'wind' in self.event_held:  # Daybreak's build drives the wind too
                self.held.add('wind')
        if touched & t['cloud_height'] and height is not None:
            self.cloud_height = height
        if self.said() != before or self.held != held_before:
            self.host.note('world: %s set %s%s' % (name or 'an admin', self.said(), self.held_said()))

    def receive(self, data, addr):
        try:
            version, flags = data[0], data[1]
            n = data[2]
            name = data[3:3 + n].decode('utf-8', 'replace')
            at = 3 + n
            k = data[at]
            key = data[at + 1:at + 1 + k].decode('utf-8', 'replace')
            at += 1 + k
            if version != 1 or at > len(data):
                return
            self.advance()
            self.read_match()  # Night Ops and Daybreak: a new round's world at once
            admin = self.admin(name, key, addr)
            if flags & 16 and not flags & 1 and admin and len(data) >= at + 4:
                self.skip_map(name, data[at:at + 4])
            if flags & 8 and admin:  # Night Ops: "Back to Night Ops" (24 Nov 2026); Daybreak's the same
                self.night_ops_back(name)
            if flags & 1 and admin and self.classic:
                # Classic (1 Dec 2026): the original game's world stays; the answer's flag 128 tells the panel why.
                if time.monotonic() - self.refused_at > 10:
                    self.refused_at = time.monotonic()
                    self.host.note("world: %s asked to change the world of a Classic server: refused (Classic keeps the "
                                   "original game's; the host can customise it, and the server is then listed as Reborn "
                                   "Operations)" % (name or 'an admin'))
            elif flags & 1 and admin and len(data) >= at + 33 and self.scheduled:
                self.night_ops_set(name, data, at)
                self.read_climate(name, data, at)
            elif flags & 1 and admin and len(data) >= at + 33:
                day_night = data[at] != 0
                values = [v if math.isfinite(v) else 0.0 for v in struct.unpack_from('>8f', data, at + 1)]
                before = self.said()
                if (bool(getattr(self.host.comms, 'events_flags', 0) & EVENT_CHRISTMAS) and not self.xmas_admin):
                    self.xmas_admin = True  # D609
                    self.host.note('world: %s set the world during the Christmas event: players\' games take the '
                                   'host\'s hour and weather from now (D609)' % (name or 'an admin'))
                self.day_night = day_night
                self.hour = max(0.0, values[0]) % 24
                self.day_minutes = max(0.0, min(1440.0, values[1]))
                (self.cover, self.rate, self.weather, self.fog, self.ground_fog,
                 self.wind) = (max(0.0, min(1.0, v)) for v in values[2:8])
                if not self.weather_system:  # D254: Weather off, no rain or fog
                    self.weather = self.fog = self.ground_fog = 0.0
                if len(data) >= at + 37:
                    height = struct.unpack_from('>f', data, at + 33)[0]
                    if math.isfinite(height):
                        self.cloud_height = max(100.0, min(1500.0, height))
                if self.said() != before:
                    self.host.note('world: %s set %s' % (name or 'an admin', self.said()))
                self.read_climate(name, data, at)
            # The asker's ping (flag 4, an ask without a change; a game from before 20 Nov 2026 sends none): kept for
            # a joined player, by the name it plays under.
            if flags & 4 and not flags & 1 and len(data) >= at + 2:
                ms = struct.unpack_from('>H', data, at)[0]
                if self.host.comms.joined_player(name, addr):
                    if ms != 0xFFFF:
                        if name not in self.pings:
                            self.host.note('ping: %s at %d ms' % (name, ms))
                        self.pings[name] = (ms, time.monotonic())
                    else:
                        self.pings.pop(name, None)
            # Flags 4 and 8 (24 Nov 2026; a game from before reads only 1 and 2): an event server (Night Ops, and since
            # 26 Nov 2026 Daybreak too), and an admin's settings hold some of its build this round (the panel's "Back
            # to Night Ops"). Flag 16 (26 Nov 2026): the event is Daybreak (the panel's "Back to Daybreak"; a game from
            # before says Night Ops). Flags 32 and 64 (D254, 28 Nov 2026; a game from before reads neither): 64, this
            # host says whether the weather system is on; 32, it is. Flag 128 (1 Dec 2026; a game from before reads
            # none): a Classic server, its world the original game's and locked (an admin's change is refused).
            reply = b'BF43WRLR' + bytes([1, (1 if self.day_night else 0) | (2 if admin else 0) |
                                         (4 if self.scheduled else 0) | (8 if self.held or self.xmas_admin else 0) |
                                         (16 if self.daybreak else 0) |
                                         (32 if self.weather_system else 0) | 64 |
                                         (128 if self.classic else 0)]) + struct.pack(
                '>8f2d', self.hour, self.day_minutes, self.cover, self.rate, self.weather, self.fog, self.ground_fog,
                self.wind, self.seconds, self.evolve) + struct.pack('>f', self.cloud_height)
            # Then as the game's own host sends them (gm_host.cpp, 19 Nov 2026; a game from before reads none): the
            # dynamic storm (off: this host has none), and the match's rules: each team's tickets at the round's start
            # (0 the level's own; the HUD's ticket bars, 24 Nov 2026), the time limit in minutes (0: not told) and the
            # round's seconds left (-1: none shown).
            # (9 Dec 2026: the time limit and the seconds left from match.txt; before, always 0 and -1.)
            reply += struct.pack('>BHHf', 0, self.tickets, *self.round_clock())
            # Then (26 Nov 2026, as gm_host.cpp sends them since D224 and 21 Nov; a game from before reads none): the
            # storm's type (0 a thunderstorm: what every game drew from this host before, which sent none), and the
            # surface fog's depth and sparseness (the games' own defaults, 0.5 m and 0.7, but on Daybreak).
            reply += struct.pack('>Bff', self.storm_type, self.ground_fog_height, self.ground_fog_sparse)
            # Then (13 Dec 2026; a game from before reads none): the weather's line and level, the temperature and the
            # dust.
            reply += struct.pack('>BBff', self.line, self.level, self.temperature, self.dust)
            # (The aurora, D661, and the date, D662: a game from before 16 Dec 2026 reads neither.)
            reply += struct.pack('>BH', self.aurora, self.date)
            self.host.transport.sendto(reply, addr)
            if admin:  # this host can skip the map, whether the next one is on its way, and its name
                self.host.transport.sendto(self.skip_answer(), addr)
            if flags & 4:
                self.host.transport.sendto(self.ping_list(), addr)
        except (IndexError, struct.error):
            pass


class GameHost(asyncio.DatagramProtocol):
    """The host side of one listed game: listens where the backend's EGEG points joiners (I, P)."""

    def __init__(self, address, server, user_id, pid, name, log, public=None):
        self.map_limit = MapLimit()
        self.address, self.server = address, server
        self.public = public or address  # where clients reach us (EGEG I and P, the host's XNADDR)
        self.user_id, self.pid, self.name = user_id, pid, name
        self.ident = tunnel_ident(user_id)
        self.xuid = 0x0009000000000000 + user_id
        self.log = log
        self.players = {}  # ticket -> Player, from the backend's EGAM
        self.peers = {}
        self.comms = Comms(self)
        self.world = World(self)
        self.community = None  # Community Night 1 (server/community_night.py): serve() sets it
        self.xmas = None  # the Christmas boss mode (server/xmas_boss.py): serve() sets it
        self.coral = None  # Santa's Air Raid (server/xmas_coral.py): serve() sets it
        self.presents = None  # Present Run (server/xmas_presents.py): serve() sets it
        self.frozen = None  # Wake Island Frozen (server/xmas_frozen.py): serve() sets it
        self.ctf = None  # Capture the Flag on Guadalcanal (server/xmas_ctf.py): serve() sets it
        self.rush = None  # Rush's state to the players (server/rush.py): serve() sets it
        self.transport = None
        self.tick_task = None
        self.error_noted = 0  # monotonic time of the last socket error written to the log
        self.note_window, self.notes_in_window, self.notes_dropped = 0.0, 0, 0
        self.bad_packets, self.refused_peers, self.quiet_noted = 0, 0, 0.0
        self.bytes_in, self.bytes_out, self.traffic_at = 0, 0, time.monotonic()  # players' traffic (tick)
        # Moderation (server/bans.py; docs/MODERATION.md): this server's ban list (the manager's, --bans-file), the
        # players the main backend told it to remove (a network ban: player id -> entry), addresses kept out for a
        # while after a removal, players being removed (address -> when their link is dropped) and the moderation log.
        self.bans = None
        self.server_number = 0
        self.network_out = {}
        self.blocked = {}
        self.removing = {}
        self.modlog = None
        self.backend_send = None    # the backend link's send (serve), for the ban list's summary
        self.bans_salt = os.urandom(8).hex()
        self.unlet, self.unlet_noted = 0, 0.0
        self.enforce_at = 0.0

    def close(self):
        """This host is replaced by another (a registration that gave other ids): its players' links, their sockets to
        the dedicated server, its tick and its socket end with it."""
        for addr in list(self.peers):
            self.drop(addr)
        if self.tick_task:
            self.tick_task.cancel()
        if self.community:
            self.community.playing = False
        if self.transport:
            self.transport.close()

    def note(self, text_):
        # A budget of lines each 10 s; what was left out is counted.
        now = time.monotonic()
        if now - self.note_window >= 10:
            dropped = self.notes_dropped
            self.note_window, self.notes_in_window, self.notes_dropped = now, 0, 0
            if dropped:
                self.note('%d log lines left out in the last 10 s (too many)' % dropped)
        self.notes_in_window += 1
        if self.notes_in_window > NOTE_BUDGET:
            self.notes_dropped += 1
            return
        text_ = str(text_).replace('\r', ' ').replace('\n', ' ')[:400]  # one line each, never forged ones
        line = '%s GMHOST %s' % (time.strftime('%H:%M:%S'), text_)
        print(line, flush=True)
        if self.log:
            self.log.write(line + '\n')
            self.log.flush()

    def expect(self, ticket, pid, name, xuid, address_b64, account=''):
        import base64
        try:
            address = base64.b64decode(address_b64)[:36]
        except ValueError:
            address = b''
        if len(address) != 36:
            address = xnaddr('0.0.0.0')
        self.players[ticket] = Player(int(pid), name, int(xuid or 0), address, ticket, str(account or '')[:64])
        self.players[ticket].expected_at = time.monotonic()

    # ---- moderation
    def refused(self, player, addr):
        """(the entry that keeps this player out, network: bool), or (None, False)."""
        pid = player.player_id()
        e = self.network_out.get(pid)
        if e and e['until'] > time.time():
            return e, True
        if self.bans:
            e = self.bans.match(pid, getattr(player, 'account', ''), addr[0], self.server_number)
            if e:
                return e, False
        return None, False

    def why_text(self, e, network):
        if network:
            return 'banned on the Reborn network'
        import bans
        return '%s %s (%s, %s): %s' % ('kicked' if e['kind'] == 'kick' else 'banned', e['id'],
                                         'until ' + bans.when_text(e['until']) if e['until'] else 'permanent',
                                         'by ' + e.get('by', ''), e.get('reason') or 'no reason given')

    def moderation_event(self, action, player, e, network=False):
        if self.modlog:
            self.modlog.write(action=action, server=self.server_number or None, name=player.name,
                              id=player.player_id(), ban=None if network else e.get('id'),
                              kind='network' if network else e.get('kind'),
                              reason=None if network else e.get('reason'), network=True if network else None)

    def block(self, addr, seconds):
        self.blocked[addr] = time.monotonic() + seconds

    def remove(self, peer, e, network):
        """A joined player taken off the server: told why (the pop-up in a v0.4.8 game, else the message box), then its
        link dropped two seconds later and its address kept out for two minutes."""
        if peer.addr in self.removing:
            return
        if network:
            title, message = e['title'], e['message']
        else:
            import bans
            title, message = bans.refusal(e, False)
        self.note('%s removed: %s' % (peer.player.name, self.why_text(e, network)))
        self.moderation_event('removed', peer.player, e, network)
        self.comms.kicked(peer.player.name, title, message)
        self.removing[peer.addr] = time.monotonic() + 2.0

    def enforce(self):
        """Every player on the server checked against the ban list as it is now."""
        for addr, peer in list(self.peers.items()):
            if peer.player and addr not in self.removing:
                e, network = self.refused(peer.player, addr)
                if e:
                    self.remove(peer, e, network)

    def muted(self, client):
        """The mute that holds this comms client (its player on this server, by name and address), or None."""
        if not self.bans:
            return None
        stamp, e = client.mute
        if stamp != (self.bans.stamp, int(time.time()) // 30):
            e = None
            for peer in self.peers.values():
                if peer.state == 'joined' and peer.player and peer.player.name == client.name and \
                        peer.addr[0] == client.addr[0]:
                    e = self.bans.match(peer.player.player_id(), getattr(peer.player, 'account', ''), peer.addr[0],
                                        self.server_number, kinds=('mute',))
                    break
            client.mute = ((self.bans.stamp, int(time.time()) // 30), e)
        if e and time.monotonic() - client.mute_told > 60:
            import bans
            client.mute_told = time.monotonic()
            self.comms.tell(client.name, bans.mute_text(e), seconds=10)
        return e

    def bans_summary(self):
        """This server's bans and kicks for the backend (plasma.py server_bans), so it refuses a banned player before
        the join with the pop-up: every id, account and address salted and hashed, with the player's title and
        message."""
        import bans
        rows = []
        now = time.time()
        for e in (self.bans.active() if self.bans else []):
            if e['kind'] not in ('ban', 'kick') or (e['servers'] and self.server_number not in e['servers']):
                continue
            ips = e['ips'] if not e['ip_until'] or e['ip_until'] > now else []
            title, message = bans.refusal(e, False, now)
            rows.append({'id': e['id'], 'ids': [bans.hashed(self.bans_salt, x) for x in e['ids']],
                         'accounts': [bans.hashed(self.bans_salt, x) for x in e['accounts']],
                         'ips': [bans.hashed(self.bans_salt, x) for x in ips], 'until': e['until'],
                         'ip_until': e['ip_until'], 'kind': e['kind'], 'title': title, 'message': message})
        return {'op': 'server_bans', 'salt': self.bans_salt, 'bans': rows[:2000]}

    def send_bans(self):
        if self.backend_send:
            try:
                self.backend_send(self.bans_summary())
            except Exception as e:  # never the host's loop for it
                self.note('moderation: the ban list could not be sent to the backend (%s)' % type(e).__name__)

    def moderation_tick(self, now):
        for addr, at in list(self.removing.items()):
            if now >= at:
                del self.removing[addr]
                self.block(addr, 120)
                self.drop(addr)
        for addr in [a for a, until in self.blocked.items() if until <= now]:
            del self.blocked[addr]
        changed = bool(self.bans and self.bans.reload())
        if changed:
            self.note('moderation: ban list read (%d entries)' % len(self.bans.entries))
            self.send_bans()
        if changed or now - self.enforce_at > 5:
            self.enforce_at = now
            self.enforce()
        if self.unlet and now - self.unlet_noted > 30:
            self.note('%d game packets from clients not let in were passed over' % self.unlet)
            self.unlet, self.unlet_noted = 0, now

    def connection_made(self, transport):
        self.transport = transport
        self.note('listening on %s:%d for game server %s:%d' % (self.address + self.server))
        if DEV_DELAY or DEV_JITTER:
            self.note('test delay: game datagrams held %.0f ms each way, plus up to %.0f ms' % (
                DEV_DELAY * 1000, DEV_JITTER * 1000))
        for ip, (delay, _) in DEV_DELAY_FOR.items():
            self.note('test delay: %s\'s game datagrams held %.0f ms each way' % (ip, delay * 1000))
        self.tick_task = asyncio.get_running_loop().create_task(self.tick())

    def datagram_received(self, data, addr):
        # A packet that cannot be read is passed over and counted.
        try:
            self.packet(data, addr)
        except Exception as e:
            self.bad_packets += 1
            self.quiet_note('packets that could not be read passed over (the last from %s:%d: %s)' % (
                addr[0], addr[1], type(e).__name__))

    def quiet_note(self, what):
        """At most one line each 10 s about passed over packets and refused clients."""
        now = time.monotonic()
        if now - self.quiet_noted >= 10:
            self.quiet_noted = now
            self.note('%d %s; %d clients that had not joined let go for new ones (%d at most)' % (
                self.bad_packets, what, self.refused_peers, MAX_LINKING))
            self.bad_packets = self.refused_peers = 0

    def packet(self, data, addr):
        # The server browser's ping and the backend's reachability probe (SERVERS-PLAN.md sections 5 and 6): answered
        # at once, never a game packet (those start with a flag byte, 0 or 1).
        if data[:8] in (PING, PROBE):
            delay, jitter = dev_delay(addr[0])
            if delay or jitter:
                # Tests (BF_DEV_NET_DELAY): the answer waits as a game datagram's round trip does (held each way), so
                # the browser's ping and the players' pings show the far server the test pretends to be.
                asyncio.get_running_loop().call_later(2 * delay + random.random() * jitter,
                                                      self.transport.sendto, PONG + data[8:40], addr)
            else:
                self.transport.sendto(PONG + data[8:40], addr)
            return
        self.bytes_in += len(data) + 28
        if addr in self.blocked:
            return  # removed by moderation a moment ago (GameHost.remove): nothing answered for a while
        # The match's clock and weather (World): asked for from a socket of the game's own.
        if data[:8] == b'BF43WRLD' and len(data) > 12:
            self.world.receive(data[8:], addr)
            return
        # A custom map's file (the map editor's maps), for a player's game that lacks it (bf/src/map_transfer.h).
        if data[:8] == b'BF43MAPQ' and len(data) > 14:
            if not self.map_limit.allow(addr):
                return
            reply = map_answer(data, MAPS_DIR)
            if reply:
                self.transport.sendto(reply, addr)
            return
        # Voice and text chat: from a client's comms socket, never the game's tunnel address.
        if data[:8] == COMMS and addr not in self.peers and len(data) > 8:
            self.comms.receive(data[8:], addr)
            return
        peer = self.peers.get(addr)
        if not peer:
            # Who gives way first: a client that never linked (no INIT), then one with no player yet, then the one heard
            # from longest ago (a real player's new link is never kept out for long). One address keeps at most
            # MAX_LINKING_PER_IP of these; its own oldest gives way to its next.
            waiting = [(p.player is not None, p.connected, p.last_heard, a) for a, p in self.peers.items()
                       if p.state != 'joined']
            same = [w for w in waiting if w[3][0] == addr[0]]
            if len(same) >= MAX_LINKING_PER_IP or len(waiting) >= MAX_LINKING:
                self.drop(min(same if len(same) >= MAX_LINKING_PER_IP else waiting)[3])
                self.refused_peers += 1
                self.quiet_note('packets passed over')
            peer = self.peers[addr] = Peer(self, addr)
            peer.note('new client')
        try:
            peer.receive(data)
        except Rejoin:
            peer.note('linking again with a new connection: its old session is dropped')
            self.drop(addr)
            peer = self.peers[addr] = Peer(self, addr)
            peer.note('new client (rejoin)')
            peer.receive(data)

    def error_received(self, exc):
        if time.monotonic() - self.error_noted > 10:
            self.error_noted = time.monotonic()
            self.note('socket error (%s), still listening' % exc)
        asyncio.get_running_loop().call_soon(read_again, self.transport)

    def drop(self, addr):
        peer = self.peers.pop(addr, None)
        if peer and peer.server and peer.server.transport:
            peer.server.transport.close()

    def player_count(self):
        return sum(1 for p in self.peers.values() if p.state == 'joined')

    def roster(self):
        """The joined players for the server manager's Moderation page (the status file, on this machine only): name,
        player id, address and account."""
        return [{'name': p.player.name, 'id': p.player.player_id(), 'ip': p.addr[0],
                 'account': getattr(p.player, 'account', ''), 'since': int(getattr(p, 'joined_at', 0))}
                for p in self.peers.values() if p.state == 'joined' and p.player][:MOST_PLAYERS]

    def player_names(self):
        """The joined players' names, for the backend's Join Match With Friends (our main menu)."""
        return [p.player.name for p in self.peers.values() if p.state == 'joined' and p.player][:MOST_PLAYERS]

    async def tick(self):
        pruned_at = time.monotonic()
        while True:
            await asyncio.sleep(0.1)
            now = time.monotonic()
            for addr, peer in list(self.peers.items()):
                peer.resend()
                if now - peer.last_heard > 30:
                    # 17 Nov 2026: on US Central most of these were addresses that sent one packet and never linked
                    # (336 of 414), so what they sent is said.
                    peer.note('silent for 30 s, dropped' + ('' if peer.connected else
                                                            ' (it never linked; its first packet %s)' % (peer.first or b'').hex()))
                    self.drop(addr)
            self.comms.tick(now)
            self.world.christmas_storm(now)  # D545
            if self.community:
                self.community.tick(now)
            if self.xmas:
                self.xmas.tick(now)
            if self.coral:
                self.coral.tick(now)
            if self.presents:
                self.presents.tick(now)
            if self.frozen:
                self.frozen.tick(now)
            if self.ctf:
                self.ctf.tick(now)
            if self.rush:
                self.rush.tick(now)
            # The players' traffic each minute (server sizes, docs/SERVER-SIZES.md: what a bigger server costs).
            if now - self.traffic_at >= 60:
                players = self.player_count()
                seconds = now - self.traffic_at
                if players and (self.bytes_out or self.bytes_in):
                    self.note('traffic over %d s: %d players, to them %.1f kB/s each (%.0f kB/s in all), from them '
                              '%.1f kB/s each' % (seconds, players, self.bytes_out / seconds / 1000 / players,
                                                  self.bytes_out / seconds / 1000, self.bytes_in / seconds / 1000 / players))
                self.traffic_at, self.bytes_out, self.bytes_in = now, 0, 0
            try:
                self.moderation_tick(now)
            except Exception as e:  # never the host's own loop for it
                if now - getattr(self, 'moderation_error_at', 0) > 60:
                    self.moderation_error_at = now
                    self.note('moderation: %s: %s' % (type(e).__name__, e))
            # A join the backend announced whose client never linked (its game failed to connect): forgotten after
            # 5 minutes, so a server that runs for weeks keeps no list of them.
            if now - pruned_at > 10:
                pruned_at = now
                for ticket in [t for t, p in self.players.items() if now - getattr(p, 'expected_at', now) > 300]:
                    del self.players[ticket]


class BotShare:
    """The shared bot data on an official server (botdata.py; TekRantGaming, 26 Nov 2026: the official servers share
    live, community servers get the set with each release). The game (bf/src/bots.cpp, --bf_bots_share) writes what its
    bots learned since the last hand-off into <user>/bots/outbox/; this sends each file to the main backend over the
    registry link (zlib, base64, in parts of CHUNK characters) and deletes it once the backend has it. A new merged set
    from the backend is checked (the official machine's signature, every file's checksum) and written to
    <user>/bots/network/, version.txt last: the bots use it from their next level, no restart."""

    CHUNK = 48000      # base64 characters in a line (plasma.py BotData: a reader takes lines up to 64 KiB)
    BIGGEST = 64 << 20

    def __init__(self, folder, keys, note):
        self.folder, self.keys, self.note = folder, keys, note
        self.acks = {}         # hand-off id -> the future its acknowledgement resolves
        self.incoming = None   # the set coming in: {'version', 'manifest', 'm', 'got': {name: {i: text}}, 'files'}

    def have(self):
        try:
            with open(os.path.join(self.folder, 'network', 'version.txt'), encoding='utf-8') as f:
                word, v = f.read().split()[:2]
            return int(v) if word == 'version' else 0
        except (OSError, ValueError):
            return 0

    def outbox(self):
        import botdata
        d = os.path.join(self.folder, 'outbox')
        try:
            names = [n for n in os.listdir(d) if botdata.NAME_RE.match(n)]
        except OSError:
            return []
        return sorted(names, key=lambda n: int(n.split('.')[-2]))  # oldest first

    async def run(self, send, writer):
        while True:
            await asyncio.sleep(20)
            for name in self.outbox():
                if not await self.upload(name, send, writer):
                    break  # no answer: the rest waits for the next look

    async def upload(self, name, send, writer):
        """One hand-off to the backend: True when it has been answered (taken or refused), False when not."""
        import base64
        import zlib
        path = os.path.join(self.folder, 'outbox', name)

        def pack():
            # On a thread of its own (30 Nov 2026): this loop passes every player's game packets, and a level's grid
            # (5 MB) took 250 ms to compress, every player's packets held that long at each hand-off.
            with open(path, 'rb') as f:
                data = f.read(self.BIGGEST + 1)
            if len(data) > self.BIGGEST:
                return len(data), None
            return len(data), base64.b64encode(zlib.compress(data, 6)).decode()
        try:
            size, b64 = await asyncio.to_thread(pack)
        except OSError:
            return True
        if b64 is None:
            self.refused(path, name, 'too big')
            return True
        ident = os.urandom(8).hex()
        parts = max(1, -(-len(b64) // self.CHUNK))
        future = asyncio.get_running_loop().create_future()
        self.acks[ident] = future
        try:
            for i in range(parts):
                send({'op': 'bot_data_put', 'id': ident, 'name': name, 'part': i, 'parts': parts,
                      'data': b64[i * self.CHUNK:(i + 1) * self.CHUNK]})
                await writer.drain()
            m = await asyncio.wait_for(future, 120)
        except (asyncio.TimeoutError, OSError):
            return False
        finally:
            self.acks.pop(ident, None)
        if m.get('ok'):
            try:
                os.remove(path)
            except OSError:
                pass
            self.note('bot data: %s handed to the shared set (%d KB)' % (name, size // 1024))
        else:
            self.refused(path, name, str(m.get('why', ''))[:200])
        return True

    def refused(self, path, name, why):
        """A hand-off the backend will not take: kept aside (the last 50), never sent again."""
        aside = os.path.join(self.folder, 'outbox', 'refused')
        os.makedirs(aside, exist_ok=True)
        try:
            os.replace(path, os.path.join(aside, name))
            for old in sorted(os.listdir(aside))[:-50]:
                os.remove(os.path.join(aside, old))
        except OSError:
            pass
        self.note('bot data: %s refused by the backend (%s)' % (name, why))

    def ack(self, m):
        future = self.acks.get(str(m.get('id', '')))
        if future and not future.done():
            future.set_result(m)

    def receive(self, m):
        """A part of a new set from the backend: checked, gathered, and written when whole."""
        import base64
        import zlib
        import botdata
        if m.get('op') == 'bot_data':
            why, man = botdata.check_manifest(str(m.get('manifest', '')), str(m.get('sig', '')), self.keys)
            if not why and man['version'] != m.get('version'):
                why = 'a version that is not its manifest\'s'
            if why:
                self.incoming = None
                self.note('bot data: a set from the backend refused (%s)' % why)
                return
            self.incoming = {'version': man['version'], 'manifest': m['manifest'], 'sig': m['sig'], 'm': man,
                             'got': {}, 'files': {}}
            return
        s = self.incoming
        if not s or m.get('version') != s['version']:
            return
        name = str(m.get('name', ''))
        try:
            part, parts = int(m.get('part')), int(m.get('parts'))
        except (TypeError, ValueError):
            return
        if name not in s['m']['files'] or not 0 <= part < parts <= 2000 or not isinstance(m.get('data'), str):
            return
        got = s['got'].setdefault(name, {})
        got[part] = m['data']
        if len(got) < parts:
            return
        try:
            joined = ''.join(got[i] for i in range(parts))
        except KeyError:
            joined = ''
        del s['got'][name]
        # Decoded, checked and written on a thread of its own (30 Nov 2026): this loop passes every player's game
        # packets. Parts of the next files go on arriving meanwhile.
        asyncio.get_running_loop().create_task(self.file_done(s, name, joined))

    async def file_done(self, s, name, joined):
        import base64
        import zlib
        import botdata

        def decode():
            try:
                data = zlib.decompressobj().decompress(base64.b64decode(joined, validate=True), self.BIGGEST)
            except (ValueError, zlib.error):
                data = b''
            return data, botdata.check_file(s['m'], name, data)
        data, why = await asyncio.to_thread(decode)
        if self.incoming is not s:
            return  # refused meanwhile, or a newer set came
        if why:
            self.incoming = None
            self.note('bot data: set %d refused: %s %s' % (s['version'], name, why))
            return
        s['files'][name] = data
        if len(s['files']) == len(s['m']['files']):
            self.incoming = None
            self.note(await asyncio.to_thread(self.install, s))

    def install(self, s):
        import botdata
        d = os.path.join(self.folder, 'network')
        os.makedirs(d, exist_ok=True)
        for n in os.listdir(d):  # a map the new set no longer has
            if n not in s['files'] and n not in ('manifest.json', 'manifest.sig') and not n.endswith('.new'):
                try:
                    os.remove(os.path.join(d, n))
                except OSError:
                    pass
        for n in sorted(s['files'], key=lambda n: n == 'version.txt'):  # version.txt last: the game looks at it
            botdata.write_whole(os.path.join(d, n), s['files'][n])
        botdata.write_whole(os.path.join(d, 'manifest.json'), s['manifest'])
        botdata.write_whole(os.path.join(d, 'manifest.sig'), s['sig'])
        return 'bot data: set %d installed (%s): the bots use it from their next level' % (
            s['version'], ', '.join('%s %d KB' % (n, len(b) // 1024) for n, b in sorted(s['files'].items())))


async def start(address, server, user_id, pid, name, log, public=None, sock=None):
    host = GameHost(address, server, user_id, pid, name, log, public)
    await asyncio.get_running_loop().create_datagram_endpoint(lambda: host, sock=sock or udp_socket(address))
    return host


# ---- the server package's side: register with the backend and take its join notices

async def serve(args):
    """Run one game: our GameManager host in front of a dedicated server, listed by the backend's server
    registry (one JSON object per line over TCP, see plasma.py's Registry)."""
    import json
    log = open(args.log, 'a') if args.log else None
    listen = parse_address(args.listen)
    public = parse_address(args.public) if args.public else listen
    backend = parse_address(args.backend)
    # The build check's report, once (hashing the package takes about a second); the host key when the manager gave one.
    try:
        build = build_report()
        print('%s build %s (%s, %d files): %s' % (time.strftime('%H:%M:%S'), build['version'] or '?', build['platform'],
                                                  build['files'], build['digest']), flush=True)
        for path, size in STRAY_CORES:
            print('%s build check: %s is a crash dump (%.0f MB), not a package file: not counted; it can be deleted' %
                  (time.strftime('%H:%M:%S'), path, size / 1e6), flush=True)
    except OSError as e:
        build = None
        print('%s build check: the package could not be read (%s)' % (time.strftime('%H:%M:%S'), e), flush=True)
    official_key = read_key(args.official_key_file) if args.official_key_file else None
    network = None  # NetworkCheck, made at the first registration
    host = None  # the GameHost, kept through a lost backend link (its players stay)
    # The game's bots folder (bots.cpp: <user data>/bots), beside the rotation's current_map.txt unless given.
    bot_folder = args.bot_data_dir or (os.path.join(os.path.dirname(args.map_file), 'bots') if args.map_file else '')
    bot_share = None
    host_seed = None
    if args.host_key_file:
        try:
            host_seed = host_key_seed(args.host_key_file)
        except (OSError, ValueError) as e:
            print('%s host key: %s' % (time.strftime('%H:%M:%S'), e), flush=True)
    while True:
        try:
            reader, writer = await asyncio.open_connection(*backend, limit=1 << 20)  # (a long career is one line)
        except OSError as e:
            print('%s backend %s:%d not reachable (%s), retrying' % (time.strftime('%H:%M:%S'), *backend, e),
                  flush=True)
            await asyncio.sleep(5)
            continue
        # A link that stops answering (no acknowledgement for 30 s) ends with an error instead of after the system's
        # own retransmission time (about 15 minutes on Linux), so the host registers again while its players play on.
        link = writer.get_extra_info('socket')
        if link is not None and hasattr(socket, 'TCP_USER_TIMEOUT'):
            try:
                link.setsockopt(socket.IPPROTO_TCP, socket.TCP_USER_TIMEOUT, 30000)
            except OSError:
                pass
        send = lambda obj: writer.write((json.dumps(obj) + '\n').encode())
        # The address comes from the connection (the backend sees it; nothing to type, SERVERS-PLAN.md section 6);
        # --public only when given (older packages and tests).
        reg = {'op': 'register', 'name': args.name, 'port': public[1], 'map': args.map,
               'max_players': args.max_players, 'mode': 'classic', 'description': args.description[:200],
               'maps': [m for m in args.maps.split(',') if m], 'listed': not args.unlisted, 'night': args.night,
               'daybreak': args.daybreak and not args.night, 'region': args.region, 'tick': args.tick}
        if args.match_mode:  # the first map's; every status says the round's own
            first_round = host.world.read_round() if host is not None else {}
            reg['match_mode'] = match_mode(first_round.get('map', args.map), first_round.get('mode', args.match_mode))
        if args.needs_version:  # an older game does not know a map or a mode of the rotation
            reg['needs_version'] = args.needs_version
        if args.event_tag:  # the owner's event tag (manager.py tag): a chip in the browser (plasma.py EVENT_TAGS)
            reg['event_tag'] = args.event_tag
        if args.event == 'reborn_ops':
            # Reborn Operations: one kind in the list; night and daybreak say the round now running (a game from before
            # still sets the look from them). The first status says the round the server's rotation dealt.
            times = event_times(args.times)
            now_time = host.world.round_time if host is not None else times[0]
            reg.update({'event': 'reborn_ops', 'times': times, 'night': now_time == 'night',
                        'daybreak': now_time == 'dawn'})
        # Classic or customised (CLASSIC_WORLD, 1 Dec 2026): a customised world is listed as Reborn Operations. The
        # backend checks it against the world's two switches, said too (plasma.py world_is_custom).
        reg.update({'custom_world': custom_world(args), 'day_night': bool(args.day_night),
                    'weather_system': bool(getattr(args, 'weather_system', False)),
                    # The Christmas event (christmas_listed): its own card in the server list.
                    'christmas': christmas_listed(host),
                    # The world settings an event leaves the host's (1 Dec 2026): a trusted Reborn Operations server
                    # keeps them as shipped (plasma.py world_preset).
                    'world': {'cloud_rate': round(float(args.cloud_rate), 4), 'wind': round(float(args.wind), 4),
                              'cloud_height': round(float(args.cloud_height), 1)}})
        # A host on one address of its own (tests: 127.0.0.2) says where; one on every address (the packages: 0.0.0.0)
        # is found by the backend.
        if args.public or listen[0] not in ('0.0.0.0', '::'):
            reg['address'] = list(public)
        if args.official_key_file:
            reg['official'] = official_code(read_key(args.official_key_file), args.name)
        if build is not None:
            reg['build'] = build
            if host_seed:
                try:
                    reg['host'] = host_proof(host_seed, args.name, build['digest'])
                except Exception as e:  # never stop a server over it: the backend then lists it not
                    print('%s host key: no signature (%r)' % (time.strftime('%H:%M:%S'), e), flush=True)
        # A host whose link to the backend dropped (the backend restarted, or the link timed out) keeps its players
        # (17 Nov 2026: each restart of the main backend dropped every player of US Central, which registers with it
        # from across the ocean, and on 16 Nov 08:59 a link that timed out ended its host and the whole server with
        # it). It asks to keep its user id (its tunnel's id) and player id, and names its players' ids so a backend
        # that restarted gives them to nobody else (plasma.py Registry.resume). A backend that keeps them leaves the
        # players' links as they are; one that cannot (or one from before this) gives other ids, and the host is
        # replaced as before.
        if host is not None:
            reg['resume'] = {'uid': host.user_id, 'pid': host.pid,
                             'pids': sorted({p.player.pid for p in host.peers.values() if p.player})[:MOST_PLAYERS]}
        # Listening before the backend is told: its reachability probe comes at once (a kept host listens already).
        sock = None
        try:
            if host is None:
                sock = udp_socket(listen)
            send(reg)
            await writer.drain()
            reply = json.loads(await reader.readline())
        except (OSError, ValueError) as e:  # the backend went away again or answered nothing, or the port is taken
            print('%s registration with the backend %s:%d failed (%s: %s), retrying' % (
                time.strftime('%H:%M:%S'), *backend, type(e).__name__, e), flush=True)
            if sock:
                sock.close()
            writer.close()
            await asyncio.sleep(5)
            continue
        if reply.get('op') == 'refused':
            print('%s backend refused the server: %s' % (time.strftime('%H:%M:%S'), reply.get('why')), flush=True)
            write_status(args, {'state': 'refused', 'why': reply.get('why', '')})
            if sock:
                sock.close()
            writer.close()
            await asyncio.sleep(30)
            continue
        if host is not None and reply.get('uid') == host.user_id and reply.get('pid') == host.pid:
            host.note('the backend kept this server\'s ids: its %d players stay' % host.player_count())
        else:
            if host is not None:
                host.note('the backend gave this server other ids: its %d players are dropped' % host.player_count())
                host.close()
                for _ in range(60):  # the old socket closes on one of the loop's next turns
                    await asyncio.sleep(0.05)
                    try:
                        sock = udp_socket(listen)
                        break
                    except OSError:
                        sock = None
                if sock is None:
                    print('%s the server\'s port is still taken, registering again' % time.strftime('%H:%M:%S'),
                          flush=True)
                    host = None
                    writer.close()
                    await asyncio.sleep(5)
                    continue
            host = await start(listen, parse_address(args.game_server), reply['uid'], reply['pid'], args.name, log,
                               public, sock)
            host.comms.broadcast_file = args.broadcast_file
            # The music it may stream (music_check): any on an official server, the package's own on a community one.
            host.music_allowed = music_check(bool(args.official_key_file))
            # The server's events (the Christmas event): events.json next to broadcast.json, or the file given.
            host.comms.events_file = args.events_file or (os.path.join(os.path.dirname(args.broadcast_file),
                                                                       'events.json') if args.broadcast_file else '')
            if args.map_file:
                host.comms.notice_file = os.path.join(os.path.dirname(args.map_file), 'restart_notice.txt')
            # Community Night 1: community_night.json in the server's folder (next to broadcast.json), or the file given.
            night_file = args.community_night or (os.path.join(os.path.dirname(args.broadcast_file),
                                                               'community_night.json') if args.broadcast_file else '')
            if night_file:
                try:
                    import community_night  # (the official servers' package only)
                    host.community = community_night.CommunityNight(host, night_file, args.map_file, args.map)
                except ImportError:
                    pass
            # The Christmas boss mode (server/xmas_boss.py): its switch and state files in the server's user data folder
            # (match.txt's), its music next to the events file.
            try:
                import xmas_boss  # (every server package since 0.4.8.11)
                host.xmas = xmas_boss.XmasBoss(host)
                data_dir = os.path.dirname(os.path.abspath(args.match_file)) if args.match_file else ''
                host.xmas.mode_file = os.path.join(data_dir, 'event_mode.txt') if data_dir else ''
                host.xmas.state_file = os.path.join(data_dir, 'boss_state.bin') if data_dir else ''
            except ImportError:
                pass
            # Santa's Air Raid (server/xmas_coral.py): its switch and state files in the same folder.
            try:
                import xmas_coral  # (every server package since 0.4.8.11)
                host.coral = xmas_coral.XmasCoral(host)
                data_dir = os.path.dirname(os.path.abspath(args.match_file)) if args.match_file else ''
                host.coral.mode_file = os.path.join(data_dir, 'coral_mode.txt') if data_dir else ''
                host.coral.state_file = os.path.join(data_dir, 'coral_state.bin') if data_dir else ''
            except ImportError:
                pass
            # Present Run (server/xmas_presents.py): its switch and state files in the same folder.
            try:
                import xmas_presents  # (every server package since 0.4.8.11)
                host.presents = xmas_presents.XmasPresents(host)
                data_dir = os.path.dirname(os.path.abspath(args.match_file)) if args.match_file else ''
                host.presents.mode_file = os.path.join(data_dir, 'presents_mode.txt') if data_dir else ''
                host.presents.state_file = os.path.join(data_dir, 'presents_state.bin') if data_dir else ''
            except ImportError:
                pass
            # Wake Island Frozen (server/xmas_frozen.py): its switch file in the same folder.
            try:
                import xmas_frozen  # (every server package since 0.4.8.11)
                host.frozen = xmas_frozen.XmasFrozen(host)
                data_dir = os.path.dirname(os.path.abspath(args.match_file)) if args.match_file else ''
                host.frozen.mode_file = os.path.join(data_dir, 'frozen_mode.txt') if data_dir else ''
            except ImportError:
                pass
            # Capture the Flag on Guadalcanal (server/xmas_ctf.py): its switch, state and asks in the same folder.
            try:
                import xmas_ctf  # (every server package since 0.4.8.11)
                host.ctf = xmas_ctf.XmasCtf(host)
                data_dir = os.path.dirname(os.path.abspath(args.match_file)) if args.match_file else ''
                host.ctf.mode_file = os.path.join(data_dir, 'ctf_mode.txt') if data_dir else ''
                host.ctf.state_file = os.path.join(data_dir, 'ctf_state.bin') if data_dir else ''
                host.ctf.inbox = os.path.join(data_dir, 'ctf_asks') if data_dir else ''
                host.ctf.round_mode = lambda: host.world.read_round().get('mode', '')
            except ImportError:
                pass
            # Rush (0.4.9.2, server/rush.py): the server's state of the round in the same folder.
            import rush
            host.rush = rush.Rush(host)
            host.rush.state_file = os.path.join(os.path.dirname(os.path.abspath(args.match_file)), 'rush_state.bin') if args.match_file else ''
            if network is None:  # once: the ids it has seen stay through a new registration
                network = NetworkCheck(trusted_broadcast_keys(official_key))
                if not network.keys:
                    host.note('network broadcasts: no official broadcast key known, none will be shown')
            host.comms.balance_file = args.balance_file
            host.comms.squad_inbox, host.comms.squad_events = args.squad_inbox, args.squad_events
            host.world.configure(args)
            host.server_number = args.server_number
            if args.bans_file:
                import bans
                host.bans = bans.BanList(args.bans_file, host.note)
                host.note('moderation: %d entries in the ban list' % len(host.bans.entries))
            if args.moderation_log:
                import bans
                host.modlog = bans.ModerationLog(args.moderation_log)
        host.note('registered with the backend as game %s%s%s' % (
            reply['gid'], ' (official)' if reply.get('official') else '', '' if reply.get('listed', True) else
            ' (not listed: Direct connect only)'))
        if reply.get('hidden'):
            host.note('not listed by the backend: %s. Only an official server package is listed; update the server '
                      'package (its manager updates itself) or download it again.' % reply['hidden'])
        state = {'state': 'registered', 'gid': reply['gid'], 'official': bool(reply.get('official')),
                 'listed': reply.get('listed', True), 'address': reply.get('address', ''), 'reachable': None,
                 'hidden': str(reply.get('hidden', ''))}
        write_status(args, state)
        host.backend_send = send
        host.send_bans()  # the backend refuses this server's banned players before their join, with the pop-up
        # The shared bot data (BotShare): an official server only, with its game's bots folder.
        share_task = None
        if state['official'] and official_key and bot_folder:
            if bot_share is None:
                bot_share = BotShare(bot_folder, network.keys, host.note)
            bot_share.note = host.note
            send({'op': 'bot_data_have', 'version': bot_share.have()})
            share_task = asyncio.get_running_loop().create_task(bot_share.run(send, writer))

        reported = [args.map]

        async def heartbeat():
            try:
                await beat_loop()
            except Exception as e:  # a dead heartbeat left the list's players and map stale
                host.note('heartbeat failed: %r' % e)

        stats_at = [None]  # how far into --stats-file has been sent (None: not looked yet)

        def stats_lines():
            """The players' careers from the game (careers.cpp, --bf_stats_file): the lines written since the last
            look, each a "career_put" message for the backend. What is there as the host starts is from an earlier
            run; a file that shrank started again."""
            if not args.stats_file:
                return []
            try:
                size = os.path.getsize(args.stats_file)
            except OSError:
                if stats_at[0] is None:
                    stats_at[0] = 0
                return []
            if stats_at[0] is None:
                stats_at[0] = size
                return []
            if size < stats_at[0]:
                stats_at[0] = 0
            if size == stats_at[0]:
                return []
            with open(args.stats_file, 'rb') as f:
                f.seek(stats_at[0])
                data = f.read(min(size - stats_at[0], 1 << 20))
            end = data.rfind(b'\n') + 1
            stats_at[0] += end
            out = []
            for line in data[:end].splitlines():
                try:
                    m = json.loads(line)
                except ValueError:
                    continue
                if isinstance(m, dict) and m.get('op') == 'career_put' and isinstance(m.get('rows'), list):
                    out.append(m)
            return out

        def to_game(m):
            """A career line from the backend, for the game (careers.cpp reads <stats file>.in every second)."""
            if not args.stats_file:
                return
            path = args.stats_file + '.in'
            try:
                old = os.stat(path)
                fresh = old.st_size > (1 << 20) and time.time() - old.st_mtime > 5  # the game has read all of it
            except OSError:
                fresh = True
            try:
                with open(path, 'w' if fresh else 'a', encoding='ascii', newline='\n') as f:
                    f.write(json.dumps(m) + '\n')
            except OSError as e:
                host.note('careers: %s cannot be written: %s' % (path, e))

        async def careers_loop():
            while True:
                try:
                    for m in stats_lines():  # what the players earned (careers.cpp), for the backend
                        send(m)
                except OSError:
                    pass
                await asyncio.sleep(1)

        async def beat_loop():
            while True:
                # The map now running: the server's rotation writes it (server_rotation.cpp), else --map.
                current = args.map
                if args.map_file:
                    try:
                        with open(args.map_file, encoding='utf-8') as f:
                            current = f.read().strip() or args.map
                    except OSError:
                        pass
                if current != reported[0]:
                    host.note('map now %s' % current)
                    reported[0] = current
                # A custom map with a world of its own: taken once each time the map changes, the server's first map
                # included (29 Nov 2026, run me603: it was taken only on a change, and only for "custom:<id>", which the
                # server never writes: current_map.txt holds the map's title, server_rotation.cpp TitleOf).
                if current != host.world.map_seen:
                    host.world.map_seen = current
                    path = custom_map_file(current, args.maps_dir)
                    if path:
                        host.world.apply_map(path)
                rotation = [m for m in args.maps.split(',') if m]
                upcoming = rotation[(rotation.index(current) + 1) % len(rotation)] if current in rotation else ''
                bots = bots_playing(args)
                world = host.world
                round_ = world.read_round()  # its next map is the rotation's own: a map may stand in it with two modes
                upcoming = round_.get('next_map') or upcoming
                host.map_now, host.next_map = current, world.next_words(upcoming, world.next_mode)  # "Skip to the next map" tells what comes
                status = {'op': 'status', 'players': host.player_count(), 'bots': bots, 'map': current,
                          'next_map': upcoming, 'names': host.player_names()}
                if round_ or args.match_mode:
                    status['match_mode'] = match_mode(current, round_.get('mode') or args.match_mode)
                if world.reborn_ops:
                    # Reborn Operations: the round now running and the next, as the server's rotation dealt them.
                    world.read_event()
                    status.update({'night': world.night_ops, 'daybreak': world.daybreak, 'round_time': world.round_time,
                                   'next_time': world.next_time})
                    if world.next_map:
                        status['next_map'] = upcoming = world.next_map
                if world.custom:  # a customised world (CLASSIC_WORLD): listed as Reborn Operations
                    status['custom_world'] = True
                # The Christmas event on or off (events.json, read again when it changes): the list's card follows it.
                status['christmas'] = christmas_listed(host)
                send(status)
                write_status(args, dict(state, players=host.player_count(), bots=bots, map=current, next_map=upcoming,
                                        round_time=world.round_time, next_time=world.next_time,
                                        mode=status.get('match_mode', ''), next_mode=world.next_mode,
                                        next_sides=world.sides_change(),
                                        names=host.player_names(), roster=host.roster(),
                                        pings={n: v[0] for n, v in host.world.pings.items()}))  # the dashboard
                host.world.read_match(every=0)  # the round's progress (match_rules.cpp): Night Ops' storm builds with it
                await writer.drain()
                await asyncio.sleep(5)

        beat = asyncio.get_running_loop().create_task(heartbeat())
        careers = asyncio.get_running_loop().create_task(careers_loop())
        try:
            while True:
                line = await reader.readline()
                if not line:
                    break
                m = json.loads(line)
                if m.get('op') == 'reachable':
                    # null: it answers, but it runs on the main backend's own machine, so whether players outside
                    # reach it is not known (the backend's probe skips the machine's firewall)
                    state['reachable'] = None if m.get('ok') is None else bool(m.get('ok'))
                    state['reachable_local'] = bool(m.get('local'))
                    write_status(args, state)
                    host.note('backend: %s at %s' % (
                        'players can reach this server' if m.get('ok')
                        else 'this server answers on the backend\'s own machine; whether players outside reach it '
                             'is not checked from there' if m.get('ok') is None
                        else 'players cannot reach this server', m.get('address', '?')))
                elif str(m.get('op', '')).startswith('career'):
                    to_game(m)  # a joining player's career, or a message counted
                elif m.get('op') == 'trust':
                    # A trusted (promoted) host's server (plasma.py refresh_promoted, 1 Dec 2026): listed as trusted
                    # only while it runs the Classic or Reborn Operations preset. The manager's page shows it.
                    state['trust_approved'] = m.get('approved') is True
                    state['trusted'] = m.get('trusted') is True
                    state['trust_why'] = str(m.get('why', ''))[:160]
                    write_status(args, state)
                    if state['trusted']:
                        host.note('backend: listed as a Trusted Community Server')
                    elif state['trust_approved']:
                        host.note('backend: a trusted host, but %s: listed as a normal community server until it runs '
                                  'the Classic or Reborn Operations preset again' % (state['trust_why'] or
                                                                                    'it runs no preset'))
                    else:
                        host.note('backend: not a Trusted Community Server now')
                elif m.get('op') == 'join':
                    try:
                        host.expect(m['ticket'], m['pid'], m['name'], m['xuid'], m['xnaddr'], m.get('account', ''))
                    except (KeyError, TypeError, ValueError) as e:  # never the host's end: the message is passed over
                        host.note('backend: a join notice that cannot be read (%s)' % type(e).__name__)
                        continue
                    host.note('backend: %s joins (PID %s)' % (m['name'], m['pid']))
                elif m.get('op') == 'remove':
                    # The main backend: a player on this server was banned on the Reborn network (plasma.py
                    # network bans). Only a player id: no address leaves the backend.
                    import bans
                    pid = bans.clean_id(m.get('player_id'))
                    if pid:
                        host.network_out[pid] = {'kind': 'network', 'title': str(m.get('title', ''))[:60],
                                                 'message': str(m.get('message', ''))[:400],
                                                 'until': time.time() + 600}
                        host.enforce()
                elif m.get('op') == 'refused_join':
                    # The main backend refused a player's join here: said in this server's moderation log (for a
                    # network ban only that it was the network's).
                    if host.modlog:
                        import bans
                        network = m.get('network') is True
                        host.modlog.write(action='refused', server=host.server_number or None,
                                          name=bans.clean_name(m.get('name')), id=bans.clean_id(m.get('player_id')),
                                          kind='network' if network else str(m.get('kind', ''))[:8],
                                          ban=None if network else str(m.get('ban', ''))[:16],
                                          network=True if network else None, where='backend')
                elif m.get('op') == 'bot_data_ack' and bot_share and share_task:
                    bot_share.ack(m)
                elif m.get('op') in ('bot_data', 'bot_data_file') and bot_share and share_task:
                    bot_share.receive(m)
                elif m.get('op') == 'network_broadcast':
                    # A broadcast from the official machine, through the main backend (sign_network): checked here
                    # again, whoever passed it on.
                    why, b = network.broadcast(m)
                    if not why and b['scope'] == 'official' and not state['official']:
                        why = 'meant for the official servers only'
                    if why:
                        host.note('network broadcast refused: %s' % why)
                    else:
                        host.note('network broadcast %s (to %s)' % (b['id'], b['scope']))
                        host.comms.broadcast(b['text'], b['kind'], b['seconds'])
        except (OSError, ValueError) as e:  # OSError: ConnectionError and also TimeoutError (errno 110, 16 Nov)
            host.note('backend link lost (%s)' % type(e).__name__)
        else:
            host.note('backend link lost (closed by the backend)')
        beat.cancel()
        careers.cancel()
        if share_task:
            share_task.cancel()
        host.backend_send = None
        writer.close()
        await asyncio.sleep(2)  # the host keeps its players; the next registration asks to keep its ids


def bots_playing(args):
    """The bots on the server now (bots.cpp writes <user data>/bots.txt, "<count>", on a change and every 10 s), for
    the server browser's PLAYERS column: "(4) 0 / 24" (TekRantGaming, 21 Nov 2026). The file is in the game's user
    data folder, beside the map rotation's current_map.txt (--map-file), unless --bots-file says where. 0 when there
    is none, or it is older than 30 s (a server that stopped, or a build from before 21 Nov 2026)."""
    path = args.bots_file or (os.path.join(os.path.dirname(args.map_file), 'bots.txt') if args.map_file else '')
    if not path:
        return 0
    try:
        if time.time() - os.path.getmtime(path) > 30:
            return 0
        with open(path, encoding='utf-8') as f:
            return max(0, min(MOST_PLAYERS, int(f.read().strip() or 0)))
    except (OSError, ValueError):
        return 0


def write_status(args, state):
    """The server package's window reads each server's state from here (--status-file)."""
    if not args.status_file:
        return
    import json
    try:
        with open(args.status_file + '.tmp', 'w', encoding='utf-8') as f:
            json.dump(dict(state, at=int(time.time())), f)
        os.replace(args.status_file + '.tmp', args.status_file)
    except OSError:
        pass


def parse_address(text):
    h, p = text.rsplit(':', 1)
    return h, int(p)


MAPS_DIR = ''  # --maps-dir: the server's custom maps
MAP_CHUNK = 1024
MAP_MAX = 4 * 1024 * 1024


class MapLimit:
    """How many map answers go out: MAP_PER_ADDRESS a second to one address (a download asks its chunks one after
    another, well under it) and MAP_PER_SECOND in all, each a bucket refilled as time passes. Map answers are larger
    than the asks, so without a limit a stream of asks could load the host or send its answers where they were not
    asked for."""

    def __init__(self, per_address=None, per_second=None):
        self.per_address = per_address or MAP_PER_ADDRESS
        self.per_second = per_second or MAP_PER_SECOND
        self.buckets = {}
        self.total = [float(self.per_second), time.monotonic()]

    def _take(self, bucket, rate, now):
        bucket[0] = min(float(rate), bucket[0] + max(0.0, now - bucket[1]) * rate)
        bucket[1] = now
        if bucket[0] < 1:
            return False
        bucket[0] -= 1
        return True

    def allow(self, addr, now=None):
        now = time.monotonic() if now is None else now
        if len(self.buckets) > 4096:  # forget the idle ones (spoofed sources must not grow this without end)
            self.buckets = {a: b for a, b in self.buckets.items() if now - b[1] < 10}
        b = self.buckets.setdefault(addr[0], [float(self.per_address), now])
        if not self._take(b, self.per_address, now):
            return False
        return self._take(self.total, self.per_second, now)


MAP_PER_ADDRESS = 200
MAP_PER_SECOND = 2000
_MAP_FILES = {}  # path: (modified time, size, bytes, SHA-256): a map read and hashed once, not at every ask


def map_file(path):
    try:
        st = os.stat(path)
    except OSError:
        return b'', b''
    known = _MAP_FILES.get(path)
    if known and known[0] == st.st_mtime_ns and known[1] == st.st_size:
        return known[2], known[3]
    try:
        with open(path, 'rb') as f:
            blob = f.read(MAP_MAX + 1)
    except OSError:
        return b'', b''
    sha = hashlib.sha256(blob).hexdigest().encode('ascii') if 0 < len(blob) <= MAP_MAX else b''
    if len(_MAP_FILES) > 256:
        _MAP_FILES.clear()
    _MAP_FILES[path] = (st.st_mtime_ns, st.st_size, blob, sha)
    return blob, sha


STOCK_MAP_TITLES = {'Wake Island', 'Guadalcanal', 'Iwo Jima', 'Coral Sea', 'Large Conquest', 'Gilbert Islands', 'Isle of Arran'}
TIME_SAID = {'night': 'Night Ops', 'dawn': 'Daybreak', 'plain': 'Daytime (Classic)'}


def match_mode(title, mode):
    """The round's mode for the backend and the players' lists. Coral Sea's Air Superiority is the original game's own
    mode for it, as Conquest is the others': a Classic server that plays it stays an untouched one."""
    return 'conquest' if title == 'Coral Sea' or mode not in ('ctf', 'air', 'large', 'rush') else mode


def map_words(title, mode):
    """A map with its mode for the players, where the map's name does not say it."""
    word = {'ctf': 'Capture the Flag', 'air': 'Air Superiority', 'large': 'Large Conquest', 'rush': 'Rush'}.get(match_mode(title, mode), '')
    return '%s (%s)' % (title, word) if word and word != title else title


def custom_map_file(current, maps_dir):
    """The custom map now playing, as its file in the maps folder, or None: "custom:<id>" (--map), or the title the
    server's rotation writes (current_map.txt: a custom map's own name, server_rotation.cpp TitleOf). Only files named
    as map ids, at most 4 MB, at most 500 looked at; read only when the map changes."""
    if not maps_dir or not current or current in STOCK_MAP_TITLES:
        return None
    sound = lambda i: 0 < len(i) <= 40 and all(c.isdigit() or c == '_' or ('a' <= c <= 'z') for c in i)
    if current.startswith('custom:'):
        ident = current[len('custom:'):]
        return os.path.join(maps_dir, ident + '.bfmap') if sound(ident) else None
    try:
        names = sorted(os.listdir(maps_dir))[:500]
        import tomllib  # Python 3.11 and on: the Linux server package's 3.10 has none (no map world there, as apply_map)
    except (OSError, ImportError):
        return None
    for n in names:
        if not n.endswith('.bfmap') or not sound(n[:-len('.bfmap')]):
            continue
        path = os.path.join(maps_dir, n)
        try:
            if os.path.getsize(path) > (4 << 20):
                continue
            with open(path, 'rb') as f:
                if tomllib.load(f).get('name') == current:
                    return path
        except Exception:
            continue
    return None


def map_answer(data, maps_dir):
    """The answer to BF43MAPQ (bf/src/map_transfer.h): version 1, the map's id (a length byte and text), the chunk wanted
    (u32 big endian; 0xFFFFFFFF: only what is here). Answer BF43MAPR: version 1, found, the id, the file's SHA-256 (hex,
    a length byte first), its size, the chunk, its length (u16) and bytes. The file: <maps_dir>/<id>.bfmap."""
    if data[8] != 1:
        return b''
    n = data[9]
    if len(data) < 10 + n + 4:
        return b''
    ident = data[10:10 + n].decode('latin-1')
    chunk = struct.unpack('>I', data[10 + n:14 + n])[0]
    out = b'BF43MAPR' + bytes([1])
    blob = b''
    sha = b''
    if maps_dir and ident and all(c.isdigit() or c == '_' or ('a' <= c <= 'z') for c in ident) and len(ident) <= 40:
        blob, sha = map_file(os.path.join(maps_dir, ident + '.bfmap'))
    found = 0 < len(blob) <= MAP_MAX
    out += bytes([1 if found else 0, len(ident)]) + ident.encode('latin-1')
    if not found:
        return out
    part = b''
    if chunk != 0xFFFFFFFF and chunk * MAP_CHUNK < len(blob):
        part = blob[chunk * MAP_CHUNK:(chunk + 1) * MAP_CHUNK]
    return out + bytes([len(sha)]) + sha + struct.pack('>IIH', len(blob), chunk, len(part)) + part


def main():
    import argparse
    ap = argparse.ArgumentParser(description='GameManager host for one BF1943 dedicated server')
    ap.add_argument('--backend', default='127.0.0.1:18250', help="the backend's server registry")
    ap.add_argument('--listen', default='0.0.0.0:1000', help='where joining clients link to us (UDP)')
    ap.add_argument('--public', default='', help='the address clients use to reach --listen (default: --listen)')
    ap.add_argument('--game-server', default='127.0.0.1:1003', help="the dedicated server's game socket (UDP)")
    ap.add_argument('--name', default='BF1943 server')
    ap.add_argument('--map', default='Wake Island')
    ap.add_argument('--max-players', type=int, default=32, help='the size of the server: 2 to 24 (24: the original), 32 (the default) or 64')
    # Movement and aiming: every server plays the game's own since v0.4.0 (Modern was retired; TekRantGaming, 13 Nov
    # 2026). The option is still accepted, so an older start script does no harm, and is not used: the server is
    # registered as classic, which is what the game plays.
    ap.add_argument('--mode', choices=['classic', 'modern'], default='classic',
                    help='not used since v0.4.0: every server plays the original movement and aiming')
    # Night Ops (TekRantGaming, 11 Nov 2026): the maps at night, shown in the server list. Since 16 Nov 2026 the night
    # is the server's world: the day and night cycle held at one hour for the whole match (World.NIGHT_OPS_HOUR, 18:30
    # since 25 Nov 2026, 19:00 from 20 Nov), drawn by players' games with the levels' lamps lit (NativeXRenderer D175); --day-night, --time
    # and --day-minutes are then not used. Its storm builds with each round's tickets (World.match, --match-file).
    ap.add_argument('--night', action='store_true',
                    help='a night server (Night Ops): its world held at 18:30, the storm building with the tickets')
    # Daybreak (TekRantGaming, 26 Nov 2026): the second event, as Night Ops: the world held at 06:10, just after sunrise,
    # the storm building with the tickets (World.DAYBREAK_*). Listed for the browser's DAYBREAK chip; --night wins if both are given.
    ap.add_argument('--daybreak', action='store_true',
                    help='a Daybreak server: its world held at 06:10, the storm building with the tickets')
    # Reborn Operations (TekRantGaming, 1 Dec 2026): Night Ops and Daybreak rounds on one server. The game server's
    # rotation (its --bf_rotation_times) deals each round's map and time and writes them to --event-file as the next
    # level loads; the world here follows them. Listed as one kind of server, with the round now and the next.
    ap.add_argument('--event', default='', choices=['', 'reborn_ops'],
                    help='reborn_ops: Reborn Operations, Night Ops and Daybreak rounds dealt by the server\'s rotation')
    ap.add_argument('--times', default='night,dawn',
                    help='Reborn Operations: its times, separated by commas (night, dawn); one time: that one only')
    ap.add_argument('--event-file', default='',
                    help="Reborn Operations: the server's rotation_event.txt (server_rotation.cpp): each round's time")
    # The Weather switch (D254; the user, 28 Nov 2026): the weather system and volumetric clouds only when it is on (or
    # on an event server); off, players' games draw the game's own sky for day and night, graded for the hour.
    # Customise the world (TekRantGaming, 1 Dec 2026, CLASSIC_WORLD): the server's world is the host's own (its values
    # below, and admins' F9 changes), and it is listed as Reborn Operations. Without it, day and night or the weather
    # system do the same; with neither, the server is Classic: the original game's world, locked.
    ap.add_argument('--custom-world', action='store_true',
                    help="the server's world is the host's own (listed as Reborn Operations); without it, --day-night or "
                         "--weather-system, a Classic server: the original game's world, locked")
    ap.add_argument('--weather-system', action='store_true',
                    help="the weather system: players' games draw the renderer's sky, volumetric clouds, rain and storm "
                         "(Night Ops and Daybreak always have it); without it, the game's own sky, graded for the hour")
    # Where the server is (TekRantGaming, 13 Nov 2026: the browser shows the region with its flag): one of the game's
    # region codes (bf/src/regions.h, the manager's drop down). And its tick rate, for the browser: the game's own
    # 30 Hz today.
    ap.add_argument('--broadcast-file', default='',
                    help='a JSON file the server manager writes to send a message to every player on the server: '
                         '{"seq": a new number each time, "kind": "custom", "update" or "restart", "text", "seconds"}')
    ap.add_argument('--community-night', default='',
                    help="Community Night 1's switch (server/community_night.py), a JSON file read every 2 s; by "
                         "default community_night.json next to --broadcast-file")
    ap.add_argument('--events-file', default='',
                    help='the event server switches, a JSON file read every 2 s when it changes: {"christmas": true} '
                         'turns the Christmas event on for every player here (official servers, and community servers '
                         'the main backend lists as running it, 0.4.8.11); by default '
                         'events.json next to --broadcast-file')
    ap.add_argument('--stats-file', default='',
                    help="the players' careers from the game (its --bf_stats_file): every new line goes to the backend, and the "
                         "backend's lines go to the game in <file>.in")
    ap.add_argument('--squad-inbox', default='',
                    help="the dedicated server's squad request folder (its --bf_squad_inbox; docs/SQUADS.md)")
    ap.add_argument('--squad-events', default='',
                    help="the dedicated server's squad answers and state (its --bf_squad_events)")
    ap.add_argument('--balance-file', default='',
                    help="the dedicated server's team balance events (its --bf_balance_events): players are told of "
                         'moves and refused team changes')
    # The server's world (World): its clock and weather, the same for every player; admins change it in game (F9).
    ap.add_argument('--day-night', action='store_true', help='day and night: the light follows the server\'s clock')
    ap.add_argument('--time', type=float, default=16.0, help='the time of day the server starts at, 0 to 24')
    ap.add_argument('--day-minutes', type=float, default=0.0,
                    help='minutes a whole day and night take; 0: the time stands still')
    ap.add_argument('--cloud-cover', type=float, default=0.35, help='the cloud cover, 0 to 1')
    ap.add_argument('--cloud-rate', type=float, default=0.33, help='how fast the clouds form and change, 0 to 1')
    ap.add_argument('--weather', type=float, default=0.0,
                    help='the weather, 0 fair to 1 a storm (overcast, mist, far rain shafts, lightning)')
    # The weather by category (13 Dec 2026, WEATHER_LINES): the preset's id; its storm type, temperature and dust
    # unless given apart. Configs from before have none: their weather's preset is named for them.
    ap.add_argument('--weather-preset', default='',
                    help='the weather preset: clear, rain, snow, dust (Fair), or a storm (thunderstorm, hurricane, '
                         'blizzard, sandstorm) and _light, _medium, _heavy or _full; <line>_custom when moved by hand '
                         '(empty: from --weather)')
    ap.add_argument('--no-christmas-storm', action='store_true',
                    help="D545: the Christmas event's world as before (no dynamic storm of its own: every player's "
                         "game holds its overcast); by default the event runs the blizzard's dynamic storm")
    ap.add_argument('--christmas-storm-max', default='medium', choices=['light', 'medium', 'heavy', 'full'],
                    help="D545: the Christmas storm's highest level (it wanders Storm - Light to this, evenly); by "
                         "default medium (the user: \"Light to Medium only\")")
    ap.add_argument('--christmas-storm-medium', type=float, default=0.25,
                    help="D545: the share of the Christmas storm's picks over Storm - Light (Medium; with "
                         "--christmas-storm-max over it, shared between them); by default 0.25, Light 0.75 (the user: "
                         "\"Let's have light storm be what rolls most commonly, with a less-than-common chance to roll a "
                         "medium storm\")")
    ap.add_argument('--storm-wander', default='',
                    help='D545 (tests): the Christmas storm\'s timer, "min,max,blend" (seconds, seconds, share); by '
                         'default 200,300,0.35 (D522\'s)')
    ap.add_argument('--storm-type', type=int, default=None, choices=[0, 1],
                    help="the storm: 0 a thunderstorm, 1 a hurricane (default: the preset's)")
    ap.add_argument('--temperature', type=float, default=None,
                    help="the air's temperature, degrees C: under about 2 what falls is snow (default: the preset's, else 15)")
    ap.add_argument('--dust', type=float, default=None,
                    help="the dust in the air, 0 to 1 (kept and sent; not drawn yet; default: the preset's, else 0)")
    ap.add_argument('--aurora', type=int, default=0, choices=[0, 1, 2, 3, 4],
                    help='the aurora in the night sky: 0 off, 1 calm, 2 moderate, 3 strong, 4 extreme')
    ap.add_argument('--date', type=int, default=0,
                    help="a day of 1943, 1 to 365, for the sun's path, the moon and the stars (0: none, the moon always full)")
    ap.add_argument('--fog', type=float, default=0.0, help='the distance fog, 0 to 1')
    ap.add_argument('--ground-fog', type=float, default=0.0, help='the ground fog, 0 to 1')
    ap.add_argument('--wind', type=float, default=0.3, help='the wind, 0 calm to 1 a gale: how far the rain leans')
    ap.add_argument('--cloud-height', type=float, default=450.0,
                    help='the cloud base over the sea, metres (100 to 1500): low, the planes fly through the clouds')
    ap.add_argument('--admins', default='',
                    help="player IDs (as the game shows them, separated by commas) who may change the world in game")
    ap.add_argument('--admin-key', default='', help='a key that makes the game showing it an admin; empty: none')
    ap.add_argument('--region', default='', help="the server's region code, e.g. gb, de, us-east (shown in the browser)")
    ap.add_argument('--tick', type=int, default=60, help="the server's tick rate in Hz (shown in the browser; 60 by default since 14 Nov 2026)")
    ap.add_argument('--map-file', default='', help="the server's current_map.txt (its map rotation)")
    ap.add_argument('--bot-data-dir', default='',
                    help="the game's bots folder (bots.cpp: its outbox and the shared set); empty: beside --map-file")
    ap.add_argument('--bots-file', default='',
                    help="the server's bots.txt (bots.cpp: its bots now, for the browser); empty: beside --map-file")
    ap.add_argument('--match-file', default='',
                    help="the server's match.txt (match_rules.cpp): the round and its tickets left, for Night Ops' storm")
    ap.add_argument('--maps', default='', help='the rotation, map titles separated by commas (for the next map)')
    ap.add_argument('--match-mode', default='', choices=['', 'conquest', 'ctf', 'air', 'large', 'rush'],
                    help="the first map's mode; the server's rotation_now.txt (beside --map-file) says every round's")
    ap.add_argument('--needs-version', default='', help='the oldest game that knows every map and mode of the rotation')
    ap.add_argument('--description', default='', help='shown in the server browser (200 characters)')
    ap.add_argument('--event-tag', default='', choices=['', 'event', 'community'],
                    help='a tag beside the name in the server browser: event (Event) or community (Community event)')
    ap.add_argument('--unlisted', action='store_true', help='registered but not listed: Direct connect only')
    ap.add_argument('--official-key-file', default='', help='official.key: the server shows as official')
    ap.add_argument('--host-key-file', default='', help="this host's key (the manager makes it in the data folder)")
    ap.add_argument('--status-file', default='', help="this server's state for the package's window (JSON)")
    # Moderation (server/bans.py, docs/MODERATION.md): the manager's ban list and moderation log, and which of its
    # servers this is (a ban can hold on some of them only).
    ap.add_argument('--bans-file', default='', help="the server manager's ban list (bans.json): read again when it changes")
    ap.add_argument('--moderation-log', default='', help="the server manager's moderation log (moderation_log.jsonl)")
    ap.add_argument('--server-number', type=int, default=0, help="this server's number in the manager (1 and on)")
    ap.add_argument('--maps-dir', default='',
                    help="the server's custom maps (<id>.bfmap): players' games that lack one get it from here")
    ap.add_argument('--log', default='')
    args = ap.parse_args()
    global MAPS_DIR
    MAPS_DIR = args.maps_dir
    asyncio.run(serve(args))


if __name__ == '__main__':
    main()
