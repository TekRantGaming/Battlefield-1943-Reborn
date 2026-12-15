"""The Christmas boss mode's host side (docs/CHRISTMAS-BOSS.md; TekRantGaming, 9 Dec 2026): the event server's switch
for the dedicated server, its state to every player, and the fight's music.

Switched on by the event server's events.json (the file gmhost.py --events-file reads for the Christmas look):

    {"christmas": true, "boss": true}

or with its tuning and music:

    {"christmas": true, "boss": {"hp_scale": 1.0, "carrier_scale": 1.0, "attack_scale": 1.0,
                                 "match_seconds": 900, "music": "xmas_boss_music.json", "volume": 1.0, "calm_db": 4}}

(match_seconds: the normal match before the fight, 900 (15 minutes) by default (xmas_boss_shared.h's kMatchLimit;
TekRantGaming, 14 Dec 2026), 60 to 3600.)

- The dedicated server is told through event_mode.txt in its user data folder (next to match.txt): "boss 1" and the
  tuning, one "key value" a line. It starts the mode with the next Wake Island round (bf/src/xmas_boss.cpp).
- The server writes its state to boss_state.bin there every 100 ms; this sends it to every player as comms kind 18
  (C_BOSS), as it is, while it is fresh (3 s). Games from before 0.4.8.10's boss mode ignore the kind. The state's
  version 2 (the three stage fight) keeps version 1's first 46 bytes, so the ending and the flags stay at 40 and 41;
  its stage is at 46, after the rise.
- The music: the arranged track (tools/xmas_boss/arrange_music.py: xmas_boss_fight/win/lose.bfmusic and the cue
  points in xmas_boss_music.json, a path absolute or from the events file's folder) streamed on the Community Night
  link (comms kind 13): the fight file from the tree's rise (its slow opening; the roar on the first hit at 0:26), its
  loop for as long as the fight lasts, into its rage section at the third stage (the hurricane; flags bit 1), then the
  win or lose ending (lose for a sunk carrier and for the fight's 10 minutes running out, ending 4). No game ships
  it; since 0.4.8.11 every server package does (server/event: the music is copyright free and ours to share,
  TekRantGaming, 15 Dec 2026), so community servers run the event too; a community host streams only those files
  (gmhost.py music_check).
- The fight's music before its rage plays calm_db louder (4 dB by default, 0 to 10; TekRantGaming, 15 Dec 2026: "the
  music only played on the 3rd stage"): the track was taken to -28 dB RMS as a whole, its rage the loudest part, so in
  a full server's fight the rise and the loop went under the guns and only the rage was heard. The level eases (about
  a third of a second) into the rage's own as it enters, and the endings play as they are.
"""
import asyncio
import json
import os
import struct
import time

C_BOSS = 18
C_MUSIC = 13
MUSIC_VERSION = 2
LOOK = 6
STATE_FRESH = 3.0
STATE_VERSIONS = (1, 2)
CALM_DB = 4.0
# The phases (bf/src/xmas_boss_shared.h).
OFF, MATCH, AWAKEN, FIGHT, SAVED, LOST, OVER = range(7)


class Song:
    def __init__(self, path):
        with open(path, 'rb') as f:
            data = f.read()
        if data[:8] != b'BFMUSIC1':
            raise ValueError('not a .bfmusic file')
        self.rate, self.samples, count, self.bpm, self.gain = struct.unpack_from('>IIIff', data, 8)
        at, self.frames = 28, []
        for _ in range(count):
            n, = struct.unpack_from('>H', data, at)
            self.frames.append(data[at + 2:at + 2 + LOOK + n])
            at += 2 + LOOK + n
        self.seconds = self.samples / float(self.rate)  # one frame's
        self.path = path

    def frame_at(self, seconds):
        return int(round(seconds / self.seconds))


class XmasBoss:
    def __init__(self, host):
        self.host = host
        self.cfg = None          # the events file's "boss" (a dict) while on, else None
        self.events_dir = ''
        self.mode_file = ''      # event_mode.txt in the server's user data folder
        self.state_file = ''     # boss_state.bin there
        self.mode_written = None
        self.state, self.state_stamp, self.state_at = b'', None, 0.0
        self.phase, self.flags, self.ending = OFF, 0, 0
        self.sent_at = 0.0
        # The music.
        self.music_key, self.fight, self.win, self.lose, self.cues = None, None, None, None, {}
        self.song, self.cue, self.playing, self.play = None, '', False, 0
        self.pos, self.t0, self.sent, self.ended = 0, 0.0, 0, False
        self.raging = self.in_rage = False
        self.task = None
        self.volume = 1.0
        self.level, self.calm = 1.0, 1.0  # the music's level now and before the rage (calm_db), times its gain

    # ---- the switch (gmhost.Comms.read_events_file)
    def set_config(self, value, events_file):
        cfg = None
        if value is True:
            cfg = {}
        elif isinstance(value, dict) and value.get('enabled', True) is not False:
            cfg = dict(value)
        if (cfg is None) != (self.cfg is None):
            self.host.note('xmas boss: the boss mode is %s (%s)' % ('on' if cfg is not None else 'off', events_file))
        self.cfg = cfg
        self.events_dir = os.path.dirname(os.path.abspath(events_file)) if events_file else ''

    def on(self):
        return self.cfg is not None

    def write_mode(self):
        if not self.mode_file or not os.path.isdir(os.path.dirname(self.mode_file)):
            return  # (the server's folder not made yet: told once it is)
        lines = ['boss %d' % (1 if self.on() else 0)]
        for key in ('hp_scale', 'carrier_scale', 'attack_scale', 'match_seconds'):
            v = (self.cfg or {}).get(key)
            if isinstance(v, (int, float)) and not isinstance(v, bool):
                lines.append('%s %g' % (key, v))
        text = '\n'.join(lines) + '\n'
        if text == self.mode_written:
            return
        tmp = self.mode_file + '.new'
        with open(tmp, 'w', encoding='utf-8') as f:
            f.write(text)
        os.replace(tmp, self.mode_file)
        self.mode_written = text
        self.host.note('xmas boss: the server told: %s' % text.strip().replace('\n', ', '))

    # ---- the host's tick (every 0.1 s)
    def tick(self, now):
        try:
            self.write_mode()
            self.read_state(now)
            self.relay(now)
            self.music(now)
        except Exception as e:  # never the host's own loop for the event
            if now - getattr(self, 'error_at', 0) > 60:
                self.error_at = now
                self.host.note('xmas boss: %s: %s' % (type(e).__name__, e))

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
            # (On Windows the server's rename over the file can meet this read: only this read's miss, tried again on
            # the next tick, as xmas_coral.py; 10 Dec 2026, the EU test server logged it once a minute.)
            try:
                with open(self.state_file, 'rb') as f:
                    data = f.read()
            except PermissionError:
                return
            self.state_stamp = stamp
            if len(data) >= 46 and data[0] in STATE_VERSIONS:
                self.state, self.state_at = data, now
                phase = data[1]
                # The ending and the flags: after version, phase, seq (2), phase time (4), wrenches (2), the tree (8),
                # the carriers (16), anim (1), anim time (4), target (1): the ending at 40, the flags at 41.
                self.ending, self.flags = data[40], data[41]
                if phase != self.phase:
                    self.host.note('xmas boss: phase %d -> %d' % (self.phase, phase))
                self.phase = phase
                stage = data[46] if data[0] >= 2 and len(data) > 46 else 0  # (after the rise, 42 to 45)
                if stage != getattr(self, 'stage', 0):
                    self.host.note('xmas boss: stage %d' % stage)
                self.stage = stage
        if now - self.state_at > STATE_FRESH or time.time() - st.st_mtime > STATE_FRESH:
            if self.phase != OFF:
                self.host.note('xmas boss: the server\'s state is stale: nothing sent')
            self.state, self.phase = b'', OFF

    def relay(self, now):
        # (Sent while the server's state is fresh, the switch or not: the server writes it only while a round of the
        # mode runs, and a mode switched off mid-round plays that round to its end. Before the polish pass the players
        # lost the mode at once while the server still ran it.)
        if not self.state or now - self.sent_at < 0.095:
            return
        self.sent_at = now
        for c in list(self.host.comms.clients.values()):
            self.host.comms.send(C_BOSS, self.state, c.addr)

    # ---- the music
    def load_music(self):
        name = (self.cfg or {}).get('music', 'xmas_boss_music.json')
        path = name if os.path.isabs(name) else os.path.join(self.events_dir, name)
        if path == self.music_key:
            return self.fight is not None
        self.music_key = path
        self.fight = self.win = self.lose = None
        allowed = getattr(self.host, 'music_allowed', None)  # (gmhost.py music_check: a community server's own event music)
        if allowed and not allowed(path):
            self.host.note('xmas boss: no music (%s is not the package\'s own event music, server/event: a community '
                           'server plays only that)' % path)
            return False
        try:
            with open(path, encoding='utf-8') as f:
                self.cues = json.load(f)
            folder = os.path.dirname(path)
            self.fight = Song(os.path.join(folder, 'xmas_boss_fight.bfmusic'))
            self.win = Song(os.path.join(folder, 'xmas_boss_win.bfmusic'))
            self.lose = Song(os.path.join(folder, 'xmas_boss_lose.bfmusic'))
            self.host.note('xmas boss: the music from %s (%d, %d and %d frames)' % (
                path, len(self.fight.frames), len(self.win.frames), len(self.lose.frames)))
        except (OSError, ValueError, KeyError) as e:
            self.host.note('xmas boss: no music (%s: %s)' % (type(e).__name__, e))
            self.fight = None
        return self.fight is not None

    def music(self, now):
        want = ''
        if self.phase in (AWAKEN, FIGHT):
            want = 'fight'
        elif self.phase == SAVED:
            want = 'win'
        elif self.phase == LOST:
            want = 'lose'
        elif self.phase == OVER and self.cue in ('win', 'lose'):
            # The ending plays to its own end over the end of round (saved lasts 10 s, lost 12 s, both shorter than
            # their tracks: before the polish pass the win track stopped after 8 s and the lose track half way).
            want = self.cue
        if want == self.cue:
            if want == 'fight' and self.flags & 1 and not self.raging:
                self.raging = True
                self.host.note('xmas boss: the music goes to its rage at the next branch')
            return
        if self.playing:
            self.stop('the %s cue' % (want or 'end'))
        self.cue = want
        if not want or not self.load_music():
            return
        self.song = {'fight': self.fight, 'win': self.win, 'lose': self.lose}[want]
        self.volume = float((self.cfg or {}).get('volume', 1.0))
        try:
            calm_db = min(10.0, max(0.0, float((self.cfg or {}).get('calm_db', CALM_DB))))
        except (TypeError, ValueError):
            calm_db = CALM_DB
        self.calm = 10 ** (calm_db / 20.0)
        self.level = self.calm if want == 'fight' else 1.0
        self.raging = self.in_rage = False
        self.pos, self.sent, self.ended = 0, 0, False
        self.playing, self.play = True, self.play % 0xFFFF + 1
        self.t0 = time.monotonic() + (2.0 if want != 'fight' else 0.0)  # an ending after the fight's 2 s fade
        self.host.note('xmas boss: music %s starts (play %d) for %d players' % (want, self.play,
                                                                                len(self.host.comms.clients)))
        if not self.task or self.task.done():
            self.task = asyncio.get_running_loop().create_task(self.stream())

    def stop(self, why):
        self.playing = False
        self.host.note('xmas boss: the music stops (%s)' % why)
        body = struct.pack('>BBHfBBB', MUSIC_VERSION, 0, self.play, 0.0, 0, 0, 0)
        for _ in range(3):
            for c in list(self.host.comms.clients.values()):
                self.host.comms.send(C_MUSIC, body, c.addr)

    def next_frame(self):
        """The next frame of the cue: the fight file's sections looped (the loop, or the rage once raging)."""
        song = self.song
        if song is not self.fight:
            if self.pos >= len(song.frames):
                return None
            data = song.frames[self.pos]
            self.pos += 1
            return data
        c = self.cues
        loop_a, loop_b = song.frame_at(c['loop'][0]), song.frame_at(c['loop'][1])
        branch = song.frame_at(c['rage_branch'])
        rage_a, rage_b = song.frame_at(c['rage'][0]), song.frame_at(c['rage'][1])
        rage_loop = song.frame_at(c['rage_loop_start'])
        # (The loop's end and the rage's start are the same frame: which one plays is the in_rage flag's.)
        if self.raging and not self.in_rage and self.pos == branch:
            self.pos, self.in_rage = rage_a, True
            self.host.note('xmas boss: the music enters its rage')
        if not self.in_rage and self.pos >= loop_b:
            self.pos = loop_a
        if self.in_rage and self.pos >= rage_b:
            self.pos = rage_loop
        data = song.frames[min(self.pos, len(song.frames) - 1)]
        self.pos += 1
        return data

    async def stream(self):
        last, play = None, self.play
        while self.playing:
            if play != self.play:
                last, play = None, self.play
            await asyncio.sleep(0.008)
            if not self.playing or not self.song:
                break
            if time.monotonic() < self.t0:
                continue
            due = int((time.monotonic() - self.t0) / self.song.seconds) + 1
            while self.sent < due and self.playing:
                data = self.next_frame()
                if data is None:
                    self.playing = False
                    self.host.note('xmas boss: the %s ending played' % self.cue)
                    break
                target = self.calm if self.song is self.fight and not self.in_rage else 1.0
                self.level += (target - self.level) * 0.07  # (each 24 ms frame: about a third of a second)
                gain = min(4.0, self.song.gain * max(0.0, min(2.0, self.volume)) * self.level)
                cur = struct.pack('>IH', self.sent, len(data) - LOOK) + data
                parts = [p for p in (last, cur) if p]
                body = struct.pack('>BBHfBBB', MUSIC_VERSION, 1, self.play, gain, len(parts), 0, 0) + b''.join(parts)
                for c in list(self.host.comms.clients.values()):
                    self.host.comms.send(C_MUSIC, body, c.addr)
                last, self.sent = cur, self.sent + 1
                if due - self.sent > 50:
                    self.sent = due
