"""Wake Island Frozen, the Christmas event's frozen lagoon: its host side (docs/CHRISTMAS-FROZEN.md; TekRantGaming, 13
Dec 2026). The event server's switch for the dedicated server.

Switched on by the event server's events.json (the file gmhost.py --events-file reads for the Christmas look):

    {"christmas": true, "frozen": true}

- The dedicated server is told through frozen_mode.txt in its user data folder (next to match.txt): "frozen 1". From
  the next Wake Island round it loads Wake Island Frozen (Levels/Wake_island_frozen) in Wake Island's place
  (bf/src/xmas_frozen.cpp, server_rotation.cpp). Off ("frozen 0", or no key): Wake Island as it always is, from the
  next Wake Island round.
- Nothing is sent to the players: their games know the level from the level they load, and build it from their own
  game files as the server does.
- The mode turns the Christmas look on, as "christmas": true does.
"""
import os


class XmasFrozen:
    def __init__(self, host):
        self.host = host
        self.on_now = False
        self.mode_file = ''      # frozen_mode.txt in the server's user data folder
        self.mode_written = None

    # ---- the switch (gmhost.Comms.read_events_file)
    def set_config(self, value, events_file):
        on = value is True or (isinstance(value, dict) and value.get('enabled', True) is not False)
        if on != self.on_now:
            self.host.note('xmas frozen: Wake Island Frozen is %s (%s)' % ('on' if on else 'off', events_file))
        self.on_now = on

    def on(self):
        return self.on_now

    def write_mode(self):
        if not self.mode_file or not os.path.isdir(os.path.dirname(self.mode_file)):
            return  # (the server's folder not made yet: told once it is)
        text = 'frozen %d\n' % (1 if self.on_now else 0)
        if text == self.mode_written:
            return
        tmp = self.mode_file + '.new'
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        os.replace(tmp, self.mode_file)
        self.mode_written = text
        self.host.note('xmas frozen: the server told: %s' % text.strip())

    # ---- the host's tick (every 0.1 s)
    def tick(self, now):
        try:
            self.write_mode()
        except OSError as e:
            self.host.note('xmas frozen: %s' % e)
