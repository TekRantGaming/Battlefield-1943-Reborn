"""Santa's Air Raid, the Christmas event's second mode: its host side (docs/CHRISTMAS-CORAL.md; TekRantGaming, 9 Dec
2026). The event server's switch for the dedicated server, and its state to every player.

Switched on by the event server's events.json (the file gmhost.py --events-file reads for the Christmas look):

    {"christmas": true, "coral": true}

or with its tuning:

    {"coral": {"minutes": 10, "santa_scale": 1.0, "cracker_scale": 1.0, "depot_scale": 1.0, "kill_points": 2}}

- The dedicated server is told through coral_mode.txt in its user data folder (next to match.txt): "coral 1" and the
  tuning, one "key value" a line. It starts the mode with the next Coral Sea round (bf/src/xmas_coral.cpp).
- The server writes its state to coral_state.bin there every 100 ms; this sends it to every player as comms kind 19
  (C_CORAL), as it is, while it is fresh (3 s). Games from before the mode ignore the kind.
- The mode turns the Christmas look on, as "christmas": true does. Best run with --custom-world --weather-system
  --daybreak: Daybreak's dawn for the match. No snow in the mode since 15 Dec 2026 (TekRantGaming's word): the players'
  games keep it off the whole round.
"""
import os
import time

C_CORAL = 19
STATE_FRESH = 3.0
OFF, MATCH, OVER = range(3)
TUNING = ('minutes', 'santa_scale', 'cracker_scale', 'depot_scale', 'kill_points')


class XmasCoral:
    def __init__(self, host):
        self.host = host
        self.cfg = None          # the events file's "coral" (a dict) while on, else None
        self.mode_file = ''      # coral_mode.txt in the server's user data folder
        self.state_file = ''     # coral_state.bin there
        self.mode_written = None
        self.state, self.state_stamp, self.state_at = b'', None, 0.0
        self.phase = OFF
        self.points = (0, 0)
        self.sent_at = 0.0

    # ---- the switch (gmhost.Comms.read_events_file)
    def set_config(self, value, events_file):
        cfg = None
        if value is True:
            cfg = {}
        elif isinstance(value, dict) and value.get('enabled', True) is not False:
            cfg = dict(value)
        if (cfg is None) != (self.cfg is None):
            self.host.note('xmas coral: Santa\'s Air Raid is %s (%s)' % ('on' if cfg is not None else 'off', events_file))
        self.cfg = cfg

    def on(self):
        return self.cfg is not None

    def mode_text(self):
        lines = ['coral %d' % (1 if self.on() else 0)]
        for key in TUNING:
            v = (self.cfg or {}).get(key)
            if isinstance(v, (int, float)) and not isinstance(v, bool):
                lines.append('%s %g' % (key, v))
        return '\n'.join(lines) + '\n'

    def write_mode(self):
        if not self.mode_file or not os.path.isdir(os.path.dirname(self.mode_file)):
            return  # (the server's folder not made yet: told once it is)
        text = self.mode_text()
        if text == self.mode_written:
            return
        tmp = self.mode_file + '.new'
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        os.replace(tmp, self.mode_file)
        self.mode_written = text
        self.host.note('xmas coral: the server told: %s' % text.strip().replace('\n', ', '))

    # ---- the host's tick (every 0.1 s)
    def tick(self, now):
        try:
            self.write_mode()
            self.read_state(now)
            self.relay(now)
        except Exception as e:  # never the host's own loop for the event
            if now - getattr(self, 'error_at', 0) > 60:
                self.error_at = now
                self.host.note('xmas coral: %s: %s' % (type(e).__name__, e))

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
            # (On Windows the server's rename over the file can meet this read: that is only this read's miss, tried
            # again on the next tick.)
            try:
                with open(self.state_file, 'rb') as f:
                    data = f.read()
            except PermissionError:
                return
            self.state_stamp = stamp
            # version, phase, seq (2), clock (4), length (4), points (2 + 2), result, flags: 20 bytes and more.
            if len(data) >= 20 and data[0] == 1:
                self.state, self.state_at = data, now
                phase = data[1]
                points = (int.from_bytes(data[12:14], 'big'), int.from_bytes(data[14:16], 'big'))
                if phase != self.phase:
                    self.host.note('xmas coral: phase %d -> %d (team 1 %d, team 2 %d)' % (self.phase, phase, *points))
                self.phase, self.points = phase, points
        if now - self.state_at > STATE_FRESH or time.time() - st.st_mtime > STATE_FRESH:
            if self.phase != OFF:
                self.host.note('xmas coral: the server\'s state is stale: nothing sent')
            self.state, self.phase = b'', OFF

    def relay(self, now):
        # (Sent while the server's state is fresh, the switch or not: the server writes it only while a round of the
        # mode runs, and a mode switched off mid-round plays that round to its end. Before the polish pass the players
        # lost the mode at once while the server still ran it.)
        if not self.state or now - self.sent_at < 0.095:
            return
        self.sent_at = now
        for c in list(self.host.comms.clients.values()):
            self.host.comms.send(C_CORAL, self.state, c.addr)
