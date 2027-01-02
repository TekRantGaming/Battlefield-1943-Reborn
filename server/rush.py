"""Rush on a server (0.4.9.2): the server writes the round's state to rush_state.bin in its user data while a round of
Rush runs (bf/reborn/rush_state.h; the first byte is its version, 0 for another mode), and this sends it to every player
as comms kind 24, as it is, while it is fresh: twice a second and at once on a change. Nothing comes back from players.
A game that hosts by itself does the same (gm_host.cpp RushTick).
"""
import os
import time

C_RUSH = 24
STATE_FRESH = 3.0


class Rush:
    def __init__(self, host):
        self.host = host
        self.state_file = ''  # rush_state.bin in the server's user data folder
        self.state, self.state_stamp, self.state_at = b'', None, 0.0
        self.sent, self.sent_at = b'', 0.0
        self.live = False

    def tick(self, now):
        try:
            self.read_state(now)
            self.relay(now)
        except Exception as e:  # never the host's own loop for a mode
            if now - getattr(self, 'error_at', 0) > 60:
                self.error_at = now
                self.host.note('rush: %s: %s' % (type(e).__name__, e))

    def read_state(self, now):
        if not self.state_file:
            return
        try:
            st = os.stat(self.state_file)
        except OSError:
            self.state = b''
        else:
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
            if now - self.state_at > STATE_FRESH or time.time() - st.st_mtime > STATE_FRESH:
                self.state = b''
        live = self.state[:1] not in (b'', b'\0')
        if live != self.live:
            self.host.note('rush: %s' % ('a Rush round: its state to every player' if live else 'no Rush round now'))
        self.live = live

    def relay(self, now):
        if not self.state or (self.state == self.sent and now - self.sent_at < 0.5):
            return
        self.sent, self.sent_at = self.state, now
        for c in list(self.host.comms.clients.values()):
            self.host.comms.send(C_RUSH, self.state, c.addr)
