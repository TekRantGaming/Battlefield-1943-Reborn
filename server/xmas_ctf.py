"""Capture the Flag on the event server: its host side (bf/src/ctf.cpp, decision D322; TekRantGaming, 14 Dec 2026:
"Fix it so CTF works", the Christmas event's "Return of a Battlefield Classic" on Guadalcanal).

Custom Match's own host (gm_host.cpp) plays CTF with the server in its process; the official servers' host is this
one, so the server and it talk through files in the server's user data folder (next to match.txt), as Present Run's:

- Switched on by the events file (gmhost.py --events-file):

      {"christmas": true, "ctf": true}        or        {"ctf": {"captures": 3}}

  told to the server through ctf_mode.txt ("ctf 1", "captures N"). The server plays it on Guadalcanal's rounds alone
  (its two airfields), Conquest on every other map.
- The server writes its state (ctf.cpp HostBody) to ctf_state.bin every 100 ms while a CTF round runs; this sends it
  to every player as comms kind 21 (C_CTF), as it is, while it is fresh (3 s).
- A player's drop and take keys (kinds 22 and 23) go to the server as files in ctf_asks/ ("drop<TAB>name").

Capture the Flag in a server's own rotation (0.4.9: the maps wake-ctf, guadalcanal-ctf and iwo-ctf, on any server) needs no
switch: the server writes the mode of its round to rotation_now.txt before the level loads, and the state in
ctf_state.bin is that round's from then on. So it is sent while the server loads too, when it writes nothing: the
players' games ask for the mode as they make their level. A round of another mode is the one byte 5.
"""
import os
import time

C_CTF = 21
C_CTF_DROP = 22
C_CTF_TAKE = 23
STATE_FRESH = 3.0
ASKS_MAX = 64          # files waiting in ctf_asks: past this the server is not reading them, none more
ASKS_PER_SECOND = 4    # a player's asks a second (a game asks twice a key press)
NOT_CTF = b'\x05'      # the state of a round that is another mode (the server's rotation mixes them)


class XmasCtf:
    def __init__(self, host):
        self.host = host
        self.cfg = None          # the events file's "ctf" (a dict) while on, else None
        self.mode_file = ''      # ctf_mode.txt in the server's user data folder
        self.state_file = ''     # ctf_state.bin there
        self.inbox = ''          # ctf_asks there
        self.round_mode = lambda: ''  # the mode of the round by rotation_now.txt ('' the server does not say it)
        self.mode_written = None
        self.state, self.state_stamp, self.state_at = b'', None, 0.0
        self.sent, self.sent_at = b'', 0.0
        self.live = False
        self.asks = {}           # a player's name: the times of its last asks
        self.ask_n = 0
        self.phase = 0           # (gmhost's modes(): 1 while a CTF round's state is fresh)

    # ---- the switch (gmhost.Comms.read_events_file)
    def set_config(self, value, events_file):
        cfg = None
        if value is True:
            cfg = {}
        elif isinstance(value, dict) and value.get('enabled', True) is not False:
            cfg = dict(value)
        if (cfg is None) != (self.cfg is None):
            self.host.note('ctf: Capture the Flag on Guadalcanal is %s (%s)' % ('on' if cfg is not None else 'off',
                                                                              events_file))
        self.cfg = cfg

    def on(self):
        return self.cfg is not None

    def mode_text(self):
        lines = ['ctf %d' % (1 if self.on() else 0)]
        captures = (self.cfg or {}).get('captures')
        if isinstance(captures, (int, float)) and not isinstance(captures, bool) and 1 <= captures <= 99:
            lines.append('captures %d' % int(captures))
        # Its round's length (18 Dec 2026): {"ctf": {"minutes": 0}} no time limit; none given, the event's 15 (ctf.cpp).
        minutes = (self.cfg or {}).get('minutes')
        if isinstance(minutes, (int, float)) and not isinstance(minutes, bool) and 0 <= minutes <= 600:
            lines.append('minutes %g' % minutes)
        return '\n'.join(lines) + '\n'

    def write_mode(self):
        if not self.mode_file or not os.path.isdir(os.path.dirname(self.mode_file)):
            return
        text = self.mode_text()
        if text == self.mode_written:
            return
        tmp = self.mode_file + '.new'
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        os.replace(tmp, self.mode_file)
        self.mode_written = text
        self.host.note('ctf: the server told: %s' % text.strip().replace('\n', ', '))

    # ---- the host's tick (every 0.1 s)
    def tick(self, now):
        try:
            self.write_mode()
            self.read_state(now)
            self.relay(now)
        except Exception as e:  # never the host's own loop for the event
            if now - getattr(self, 'error_at', 0) > 60:
                self.error_at = now
                self.host.note('ctf: %s: %s' % (type(e).__name__, e))

    def read_state(self, now):
        if not self.state_file:
            return
        try:
            st = os.stat(self.state_file)
        except OSError:
            self.state = b''
            return
        stamp = (st.st_mtime_ns, st.st_size)
        if stamp != self.state_stamp:
            try:
                with open(self.state_file, 'rb') as f:
                    data = f.read()
            except PermissionError:
                return  # (the server's rename over it: tried again next tick)
            self.state_stamp = stamp
            if data:
                self.state, self.state_at = data, now
        said = self.round_mode()
        if said and not self.on():  # the rotation's own: true until the next round's (the server loads: no new state)
            live = bool(self.state) and self.state != NOT_CTF
            if live != self.live:
                self.host.note('ctf: %s' % ('a Capture the Flag round: its state to every player' if live
                                            else 'this round is another mode'))
            self.live = live
            self.phase = 0  # (the event's own weather and look are not for it)
            return
        live = bool(self.state) and now - self.state_at <= STATE_FRESH and time.time() - st.st_mtime <= STATE_FRESH
        if live != self.live:
            self.host.note('ctf: %s' % ('a Capture the Flag round: its state to every player' if live
                                        else 'the server\'s state is stale: nothing sent'))
        self.live = live
        self.phase = 1 if live and self.on() else 0
        if not live:
            self.state = b''

    def relay(self, now):
        # Twice a second, and at once on a change (as gm_host.cpp's CtfTick).
        if not self.state or (self.state == self.sent and now - self.sent_at < (2.0 if self.state == NOT_CTF else 0.5)):
            return
        self.sent, self.sent_at = self.state, now
        for c in list(self.host.comms.clients.values()):
            self.host.comms.send(C_CTF, self.state, c.addr)

    # ---- a player's drop or take key (gmhost.Comms, kinds 22 and 23)
    def ask(self, kind, name, now):
        if not (self.on() or self.live) or not self.inbox or not name:
            return
        times = [t for t in self.asks.get(name, []) if now - t < 1.0]
        if len(times) >= ASKS_PER_SECOND:
            return
        times.append(now)
        self.asks[name] = times
        try:
            waiting = sum(1 for e in os.scandir(self.inbox) if e.name.endswith('.txt'))
        except OSError:
            waiting = 0
        if waiting >= ASKS_MAX:
            return
        os.makedirs(self.inbox, exist_ok=True)
        self.ask_n += 1
        base = os.path.join(self.inbox, '%d-%06d' % (int(time.time() * 1000), self.ask_n))
        what = 'drop' if kind == C_CTF_DROP else 'take'
        clean = name.replace('\t', ' ').replace('\n', ' ').replace('\r', ' ')[:64]
        with open(base + '.tmp', 'w', encoding='utf-8') as f:
            f.write('%s\t%s\n' % (what, clean))
        os.replace(base + '.tmp', base + '.txt')  # whole, or not there
