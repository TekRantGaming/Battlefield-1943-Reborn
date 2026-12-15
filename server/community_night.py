"""Community Night 1 (TekRantGaming, 3 Dec 2026; an event, not a permanent feature): "night ops match but the clouds,
distant fog, ground fog the horizon the storm the lightning are all in sync as a music visualiser to the beat of a song
that plays server wide for all players ... they all also change colour like its a disco nightclub the song starts when
the storm is on during the match". The server streams the song (the game ships none of it: "the server can ... pipe in
the audio"), on the voice chat's link (Comms), to every player linked to it, whatever their team or place; each game
plays it and lights its sky by the beats sent with it (bf/src/event_music.cpp). No player controls ("People know what
they're in for when they're joining this").

A map of its own look and songs (TekRantGaming, 3 Dec 2026: "a custom version of Iwo Jima where the map is themed in
like an 80s retro Far Cry Blood Dragon kind of mood with the neon colours ... 2 songs ... one should play at the
beginning ... when this storm comes in ... during the storm"): "maps" names a map's theme (neon80s: the sky, the fog,
the light and the lamps in neon purples, pinks and cyans) and its songs, each from a stage of the storm, with or
without the beats' disco.

Turned on per server by a file in the server's folder, read again every 2 s, so the event can change while the servers
run (one night with the music, the next day without): community_night.json (next to broadcast.json), e.g.

    {"enabled": true, "music": "C:/BF1943-event/storm_song.bfmusic", "start_stage": 2, "loop": true,
     "volume": 1.0,
     "maps": {"Iwo Jima": {"theme": "neon80s", "songs": [
         {"music": "C:/BF1943-event/first_song.bfmusic", "from_stage": 0, "disco": false},
         {"music": "C:/BF1943-event/second_song.bfmusic", "from_stage": 2, "disco": true}]}}}

enabled: false (or no file) stops it. music: the .bfmusic (tools/community_night/encode_music.py), a path absolute or
from the server's folder, for every map not in "maps". start_stage: the Night Ops stage it starts at
(World.NIGHT_OPS_STAGE_NAMES: 0 the round's start, 2 the storm rolls in, 3 the full storm); it plays to the round's end
(a new round starts clear, and it stops). loop: each song again from its start when it ends (else once a round).
volume: times the songs' own level (0 to 2; a song may have its own too). now: true plays at once on any round (tests,
or the admin's choice), false back to the storm's cue. maps: by the map's name (as the server's rotation writes it in
current_map.txt; any case, spaces and underscores aside): theme ("neon80s", or none) and songs, the one playing the last whose from_stage the storm
has reached (disco: the beats light the sky, as the storm song; false: the theme's look alone). Night Ops rounds only
(a Reborn Operations server's dawn rounds and a Daybreak or Classic server never).
A map's "playlist": true (TekRantGaming, 4 Dec 2026, Iwo Jima: "play continuously throughout the match ... start with
the Far Cry Blood Dragon one, then ... the Battlefield 80s theme tune. And then it just loops back"): its songs one
after the other from the round's start, in the order listed, back to the first after the last, to the round's end
(from_stage not read; each song its own disco and volume).

Wake Island's show (TekRantGaming, 4 Dec 2026: "anoncment 1m 30s into game ... right after ... I will survive plays
... a light show using the skybox ... night club lasers ... all white or yellow ... when I will survive has ended we move
onto our next song ... full RGB lighting ... all the light sources on the map should suddenly beat to the music and the
ground fog too ... our final song the one that plays during the storm"): a map's "show" is a list of tracks played
once a round, in turn, once a player is on: each at its "from_progress" (the share of the tickets gone, as the storm's
build counts it) and "at" (seconds after the round's first player came on), else right as the one before ends; a
point reached while a track plays waits for it to end. Each has its own "look" (0 none, 1 the white and yellow light
show, 2 the RGB club, 3 the storm's) and "disco" (the beats colour the sky's palette). With "hold_storm", the storm
waits as a clear night until the show is over, then rolls in (the full storm three minutes on, or sooner by the
tickets). The map's "songs" play from their stages once the show is over. TekRantGaming's order (4 Dec 2026, after
the first playtest): the speech once a few tickets are gone, I Will Survive straight after, a gap, the club at a
quarter of the tickets, then quiet until the full storm's song; the storm by the tickets as ever:

    "Wake Island": {"show": [{"music": "announcement.bfmusic", "from_progress": 0.03, "disco": false, "look": 0},
                             {"music": "song1.bfmusic", "disco": false, "look": 1},
                             {"music": "song2.bfmusic", "from_progress": 0.25, "disco": true, "look": 2}],
                    "songs": [{"music": "nsl_battlefield_remix.bfmusic", "from_stage": 3, "disco": true, "look": 3}]}

The Christmas boss round's song (TekRantGaming, 14 Dec 2026: Kinetic Krampus with "a version of the lights that were
white ... or yellow" as I Will Survive's, "a Christmassy light show ... a little less chaotic ... in step with the song";
"The song and light show start at the 7-minute marker on the countdown ... When the song ends, the light show should end
as well"): "boss_show" plays once a boss round (server/xmas_boss.py's phase 1, the match before the tree wakes) when
the tree's countdown (the state's match_limit less its phase time) is down to "at_left" seconds; once, never looped; it
stops if the tree wakes first. Any round, not Night Ops only. Its look 4 is the Christmas light show (calmer, warm
whites and golds with some red and green, its lights moving in step with the song's beats; D611):

    "boss_show": {"music": "kinetic_krampus.bfmusic", "at_left": 420, "look": 4, "disco": false, "volume": 1.0}

The stream: C_MUSIC (13) every frame's time (24 ms): version (2), the state (1 playing, 0 stopped: the games fade it
out), the play's number (u16: a new start), the gain (f32), how many frames, the theme (0 none, 1 neon80s), the flags
(1: the beats' disco), and each frame: its number in the play (u32), its MP3 bytes' length (u16), its look (6 bytes,
encode_music.py), the bytes. The flags' bits 1 and 2: the look (Wake Island's show; a game from before reads none). Each frame goes twice (in its own packet and the next one's), so one lost datagram costs
nothing. 128 kbps: about 33 kB/s to each player. A song changing to the next fades out for 2 s first.
"""
import asyncio
import json
import os
import struct
import time

C_MUSIC = 13
MUSIC_VERSION = 2
LOOK = 6
THEMES = {'': 0, 'none': 0, 'neon80s': 1}
FLAG_DISCO = 1
SWITCH_GAP = 2.0  # seconds between one song's stop (its fade out in the games) and the next's start
SHOW_GAP = 0.6    # within a show: the next track this soon after the last ends (it ended by itself, no fade)
STORM_CLEAR = 0.40  # the storm held at a clear night while a show runs (gmhost.py NIGHT_OPS_STAGES: clear to 40%)
STORM_IN, STORM_FULL, STORM_RAMP = 0.56, 0.80, 180.0  # after it: rolls in at once, the full storm 3 minutes on


def squash(name):
    """A map's name for matching: its letters and digits only, any case ("Iwo Jima", "iwo_jima", "IwoJima")."""
    return ''.join(ch for ch in str(name).lower() if ch.isalnum())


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
            self.frames.append(data[at + 2:at + 2 + LOOK + n])  # its look, then its MP3 bytes
            at += 2 + LOOK + n
        self.seconds = self.samples / float(self.rate)
        self.path, self.stamp = path, os.path.getmtime(path)


class CommunityNight:
    def __init__(self, host, file, map_file='', default_map=''):
        self.host, self.file = host, file
        self.folder = os.path.dirname(os.path.abspath(file)) if file else ''
        self.map_file, self.default_map = map_file, default_map
        self.map_name, self.map_looked = default_map or '', -10.0
        self.cfg, self.cfg_stamp, self.looked = {}, None, 0.0
        self.songs, self.song_errors = {}, {}  # path -> Song, path -> (its time, the error said)
        self.refused = set()  # music a community server may not stream (gmhost.py music_check), said once each
        self.song = None  # the song playing
        self.cur = None   # what plays: (path, theme, flags)
        self.playing, self.play, self.t0, self.sent = False, 0, 0.0, 0
        self.theme, self.flags, self.volume = 0, FLAG_DISCO, 1.0
        self.round = None  # the round it played in
        self.loop_now = True  # the song playing loops at its end (a show's tracks never)
        self.show_round, self.show_i, self.show_over_at = None, 0, None  # the show: its round, its next track, its end
        self.show_from = None  # when the show's clock started: the first player on in its round
        self.done = set()  # (round, path): played once (loop off)
        self.pl_round, self.pl_i, self.pl_now = None, 0, False  # a map's playlist: its round, the song now, one playing
        self.switch_at = 0.0
        self.task = None
        self.bytes, self.bytes_at = 0, time.monotonic()

    # ---- the control file
    def read(self, now):
        if not self.file or now - self.looked < 2.0:
            return
        self.looked = now
        try:
            stamp = os.path.getmtime(self.file)
        except OSError:
            stamp = None
        if stamp == self.cfg_stamp:
            return
        self.cfg_stamp = stamp
        if stamp is None:
            if self.cfg:
                self.host.note('community night: %s gone: off' % self.file)
            self.cfg = {}
            return
        try:
            with open(self.file, encoding='utf-8') as f:
                cfg = json.load(f)
            if not isinstance(cfg, dict):
                raise ValueError('not an object')
        except (OSError, ValueError) as e:
            self.host.note('community night: %s could not be read (%s): left as it was' % (self.file, e))
            return
        self.cfg = cfg
        self.host.note('community night: %s: %s' % (self.file, json.dumps(cfg, sort_keys=True)))

    def load(self, music):
        """The .bfmusic at that path (absolute or from the server's folder), read once and again when it changes."""
        music = str(music or '')
        if not music:
            return None
        if not os.path.isabs(music):
            music = os.path.join(self.folder, music)
        allowed = getattr(self.host, 'music_allowed', None)  # (gmhost.py music_check: a community server's own event music)
        if allowed and not allowed(music):
            if music not in self.refused:
                self.refused.add(music)
                self.host.note('community night: %s is not the package\'s own event music (server/event): a community '
                               'server plays only that' % music)
            return None
        song = self.songs.get(music)
        try:
            stamp = os.path.getmtime(music)
        except OSError as e:
            stamp, err = None, str(e)
        if song and song.stamp == stamp:
            return song
        if stamp is not None:
            try:
                song = self.songs[music] = Song(music)
                self.song_errors.pop(music, None)
                self.host.note('community night: the song %s: %d frames, %.1f s, %.1f beats a minute, gain %.3f' % (
                    music, len(song.frames), len(song.frames) * song.seconds, song.bpm, song.gain))
                return song
            except (OSError, ValueError, struct.error) as e:
                err = str(e)
        self.songs.pop(music, None)
        if self.song_errors.get(music) != (stamp, err):
            self.song_errors[music] = (stamp, err)
            self.host.note('community night: the song %s could not be read: %s' % (music, err))
        return None

    def number(self, cfg, key, default, lo, hi):
        try:
            return max(lo, min(hi, float(cfg.get(key, default))))
        except (TypeError, ValueError, AttributeError):
            return default

    # ---- the round's map
    def current_map(self, now):
        w = self.host.world
        if getattr(w, 'round_map', ''):
            return w.round_map  # (a Reborn Operations server's rotation said)
        if self.map_file and now - self.map_looked >= 2.0:
            self.map_looked = now
            try:
                with open(self.map_file, encoding='utf-8') as f:
                    self.map_name = f.read().strip() or self.default_map
            except OSError:
                pass
        return self.map_name

    def playlist(self, now):
        """Whether the round's map plays its songs as a playlist (one after the other, round and round)."""
        maps = self.cfg.get('maps')
        name = squash(self.current_map(now))
        if isinstance(maps, dict):
            for key, m in maps.items():
                if squash(key) == name and isinstance(m, dict):
                    return bool(m.get('playlist'))
        return False

    def plan(self, now):
        """The round's map's theme and songs: [(music, from_stage, flags, volume)]; else the server's own song."""
        maps = self.cfg.get('maps')
        name = squash(self.current_map(now))
        if isinstance(maps, dict):
            for key, m in maps.items():
                if squash(key) == name and isinstance(m, dict):
                    songs = []
                    for s in m.get('songs') or []:
                        if isinstance(s, dict) and s.get('music'):
                            songs.append((s['music'], int(self.number(s, 'from_stage', 0, 0, 3)), self.flags_of(s),
                                          self.number(s, 'volume', 1.0, 0, 2)))
                    return THEMES.get(str(m.get('theme') or '').lower(), 0), songs
        stage = int(self.number(self.cfg, 'start_stage', 2, 0, 3))
        return 0, ([(self.cfg['music'], stage, FLAG_DISCO, 1.0)] if self.cfg.get('music') else [])

    def flags_of(self, s):
        """A track's flags: the disco (bit 0) and its look (bits 1 to 3; 4, the Christmas show, D611: a game from
        before reads bits 1 and 2 alone, so none)."""
        return (FLAG_DISCO if s.get('disco', True) else 0) | (int(self.number(s, 'look', 0, 0, 4)) << 1)

    def boss_left(self):
        """The Christmas boss round's countdown (seconds before the tree wakes) while its match runs, else None: from
        xmas_boss.py's last state (bf/src/xmas_boss_shared.h Encode: the phase time at 4, match_limit after the lists)."""
        xmas = getattr(self.host, 'xmas', None)
        data = getattr(xmas, 'state', b'') if xmas is not None else b''
        if not data or getattr(xmas, 'phase', 0) != 1 or data[0] < 2 or len(data) < 61:
            return None
        try:
            phase_time, = struct.unpack_from('>f', data, 4)
            at = 60
            for size in (21, 22, 8, 10):  # projectiles, minions, waves, events: a count, then each this many bytes
                at += 1 + data[at] * size
            limit, = struct.unpack_from('>H', data, at)
        except (IndexError, struct.error):
            return None
        if not 60 <= limit <= 3600 or not 0.0 <= phase_time < 4000.0:
            return None
        return limit - phase_time

    def boss_step(self, now):
        """community_night.json's "boss_show": (song, key, volume, why) while it plays or is due, else None."""
        cfg = self.cfg.get('boss_show')
        if not isinstance(cfg, dict) or not cfg.get('music'):
            return None
        left = self.boss_left()
        if left is None:
            return None
        w = self.host.world
        song = self.load(cfg['music'])
        if not song or (w.round, song.path) in self.done:
            return None
        at_left = self.number(cfg, 'at_left', 420, 0, 3600)
        playing = self.playing and self.cur and self.cur[0] == song.path
        if not playing and not (at_left - 20.0 <= left <= at_left):  # (not begun 20 s late: it would end off its mark)
            return None
        return song, (song.path, 0, self.flags_of(dict(cfg, disco=cfg.get('disco', False)))), \
            self.number(cfg, 'volume', 1.0, 0, 2), 'the show: the boss round at %d:%02d' % (int(left) // 60, int(left) % 60)

    def show_of(self, now):
        """The round's map's show: ([(music, at, flags, volume)], hold_storm), or ([], False)."""
        maps = self.cfg.get('maps')
        name = squash(self.current_map(now))
        if isinstance(maps, dict):
            for key, m in maps.items():
                if squash(key) == name and isinstance(m, dict) and isinstance(m.get('show'), list):
                    out = [(s['music'], self.number(s, 'at', 0, 0, 3600), self.flags_of(s), self.number(s, 'volume', 1.0, 0, 2),
                            self.number(s, 'from_progress', 0, 0, 1))
                           for s in m['show'] if isinstance(s, dict) and s.get('music')]
                    return out, bool(m.get('hold_storm')) and bool(out)
        return [], False

    def show_step(self, now):
        """The show this round, if the map has one: (song, key, volume, why) to play now, or (None, None, 0, why)
        while it waits; None once it is over (or there is none). Holds the storm while it runs (World.storm_cap) and
        brings it in after (World.storm_floor)."""
        w = self.host.world
        show, hold = self.show_of(now)
        if not show or not w.night_ops:
            w.storm_cap = w.storm_floor = None
            return None
        if self.show_round != w.round:
            self.show_round, self.show_i, self.show_over_at, self.show_from = w.round, 0, None, None
        while self.show_i < len(show) and (w.round, self.path_of(show[self.show_i][0])) in self.done:
            self.show_i += 1  # (that track ended)
        if self.show_i >= len(show):
            if self.show_over_at is None:
                self.show_over_at = time.monotonic()
                self.host.note('community night: the show is over%s' % (': the storm rolls in' if hold else ''))
            if hold:
                w.storm_cap = None
                w.storm_floor = STORM_IN + (STORM_FULL - STORM_IN) * min(1.0, (time.monotonic() - self.show_over_at) / STORM_RAMP)
            return None
        if hold:
            w.storm_cap, w.storm_floor = STORM_CLEAR, None
        music, at, flags, volume, from_progress = show[self.show_i]
        # Its clock from the first player on in the round (an empty server's round plays no show to nobody: the
        # server is up before the night's players come)
        if self.show_from is None:
            if not self.host.comms.clients:
                return None, None, 0.0, 'the show waits for a player'
            self.show_from = time.monotonic()
            self.host.note('community night: a player is on: the show in %d s' % at)
        into = time.monotonic() - self.show_from
        if self.show_i == 0 and into < at:
            return None, None, 0.0, 'the show at %d s after the first player came on (%d s now)' % (at, into)
        # Its point in the match (TekRantGaming, 4 Dec 2026: the speech "when the first couple of tickets have been
        # knocked off", then a gap until the club "once the tickets reach a certain point again"): the share of the
        # tickets gone, as the storm's build counts it. One reached while a track plays waits for it to end.
        if from_progress > 0.0 and w.progress < from_progress - 1e-6:
            return None, None, 0.0, 'the show: track %d at %d%% of the tickets (%d%% now)' % (
                self.show_i + 1, round(from_progress * 100), round(w.progress * 100))
        song = self.load(music)
        if not song:  # (a track that cannot be read is passed over, said once by load)
            self.done.add((w.round, self.path_of(music)))
            return None, None, 0.0, 'the song could not be read'
        return song, (song.path, 0, flags), volume, 'the show, track %d of %d' % (self.show_i + 1, len(show))

    def path_of(self, music):
        music = str(music or '')
        return music if os.path.isabs(music) else os.path.join(self.folder, music)

    def wanted(self, now):
        """What should be playing now: (song, (path, theme, flags), volume, why), or (None, None, 0, why)."""
        w = self.host.world
        if not self.cfg.get('enabled'):
            w.storm_cap = w.storm_floor = None
            return None, None, 0.0, 'off'
        boss = self.boss_step(now)
        if boss is not None:
            return boss
        now_flag = bool(self.cfg.get('now'))
        if not now_flag:
            if not w.night_ops:
                return None, None, 0.0, 'not a Night Ops round'
            if w.round is None or w.stage < 0:
                return None, None, 0.0, 'no round yet'
            if getattr(w, 'stale_round', None) is not None:  # the next level loading: its round not started yet (a song
                return None, None, 0.0, 'the next level loading'  # begun now stopped 2 s later for the new round)
            step = self.show_step(now)
            if step is not None:
                return step
        theme, songs = self.plan(now)
        if songs and self.playlist(now):
            if self.pl_round != w.round:
                self.pl_round, self.pl_i = w.round, 0
            n = len(songs)
            for k in range(n):  # the next one that can be read
                pick = songs[(self.pl_i + k) % n]
                song = self.load(pick[0])
                if song:
                    self.pl_i = (self.pl_i + k) % n
                    return song, (song.path, theme, pick[2]), pick[3], 'the playlist, song %d of %d' % (self.pl_i + 1, n)
            return None, None, 0.0, "the playlist's songs could not be read"
        stage = max(w.stage, 0) if w.night_ops and w.stage >= 0 else (3 if now_flag else -1)
        pick = None
        for s in songs:
            if s[1] <= stage and (pick is None or s[1] >= pick[1]):
                pick = s
        if pick is None:
            if songs and stage >= 0:
                return None, None, 0.0, 'the storm not on yet (%s)' % w.NIGHT_OPS_STAGE_NAMES[min(stage, 3)]
            return None, None, 0.0, 'no song for this map'
        song = self.load(pick[0])
        if not song:
            return None, None, 0.0, 'the song could not be read'
        if not self.cfg.get('loop', True) and (w.round, song.path) in self.done:
            return None, None, 0.0, 'played once this round'
        why = 'now (community_night.json)' if now_flag else w.NIGHT_OPS_STAGE_NAMES[min(stage, 3)]
        return song, (song.path, theme, pick[2]), pick[3], why

    # ---- the host's tick (every 0.1 s)
    def tick(self, now):
        try:
            self.read(now)
            song, key, volume, why = self.wanted(now)
        except Exception as e:  # never the host's own loop for the event
            if now - getattr(self, 'error_at', 0) > 60:
                self.error_at = now
                self.host.note('community night: %s: %s' % (type(e).__name__, e))
            song, key, volume, why = None, None, 0.0, 'error'
        w = self.host.world
        if self.playing:
            if key != self.cur:
                self.stop(why if not song else 'the next song: %s' % os.path.basename(key[0]))
                self.switch_at = time.monotonic() + SWITCH_GAP
            elif self.round != w.round and not self.cfg.get('now'):
                self.stop('a new round')
                self.switch_at = time.monotonic() + SWITCH_GAP
            else:
                self.volume = volume
            return
        if song and time.monotonic() >= self.switch_at:
            self.start(song, key, volume, why)

    def start(self, song, key, volume, why):
        self.song, self.cur, self.volume = song, key, volume
        self.pl_now = why.startswith('the playlist')
        self.loop_now = self.cfg.get('loop', True) and not why.startswith('the show') and not self.pl_now
        self.theme, self.flags = key[1], key[2]
        self.playing, self.play = True, self.play % 0xFFFF + 1
        self.t0, self.sent, self.round = time.monotonic(), 0, self.host.world.round
        self.host.note('community night: %s starts (%s%s%s) for %d players, play %d' % (
            os.path.basename(song.path), why, ', the theme %d' % self.theme if self.theme else '',
            '' if self.flags & FLAG_DISCO else ', no disco', len(self.host.comms.clients), self.play))
        if not self.task or self.task.done():
            self.task = asyncio.get_running_loop().create_task(self.stream())

    def stop(self, why):
        self.playing = False
        self.host.note('community night: the song stops (%s) after %.0f s' % (why, time.monotonic() - self.t0))
        body = struct.pack('>BBHfBBB', MUSIC_VERSION, 0, self.play, 0.0, 0, self.theme, self.flags)
        for _ in range(3):
            for c in list(self.host.comms.clients.values()):
                self.host.comms.send(C_MUSIC, body, c.addr)

    def frame(self, i):
        song = self.song
        n = len(song.frames)
        if i >= n and not self.loop_now:
            return None
        data = song.frames[i % n]
        return struct.pack('>IH', i, len(data) - LOOK) + data

    async def stream(self):
        """Each frame when it is due on the server's clock (its play's start plus its time), with the one before it."""
        last, play = None, self.play
        while self.playing:
            if play != self.play:  # a new start while this ran on: its frames from its own first
                last, play = None, self.play
            await asyncio.sleep(0.008)
            if not self.playing or not self.song:
                break
            due = int((time.monotonic() - self.t0) / self.song.seconds) + 1
            gain = self.song.gain * self.number(self.cfg, 'volume', 1.0, 0.0, 2.0) * self.volume
            while self.sent < due and self.playing:
                cur = self.frame(self.sent)
                if cur is None:  # the song's end, played once
                    if self.pl_now:  # a playlist: its next song (wanted() picks it)
                        self.pl_i += 1
                        self.stop("the song ended: the playlist's next")
                        self.switch_at = time.monotonic() + SHOW_GAP
                        break
                    self.done.add((self.round, self.song.path))
                    self.stop('the song ended (loop off)')
                    self.switch_at = time.monotonic() + SHOW_GAP
                    break
                parts = [p for p in (last, cur) if p]
                body = struct.pack('>BBHfBBB', MUSIC_VERSION, 1, self.play, gain, len(parts), self.theme,
                                   self.flags) + b''.join(parts)
                for c in list(self.host.comms.clients.values()):
                    self.host.comms.send(C_MUSIC, body, c.addr)
                    self.bytes += len(body) + 9
                last, self.sent = cur, self.sent + 1
                if due - self.sent > 50:  # over a second behind (the host was stalled): skipped to now
                    self.sent = due
            now = time.monotonic()
            if now - self.bytes_at >= 60:
                self.host.note('community night: %.1f kB/s to %d players (frame %d of play %d)' % (
                    self.bytes / (now - self.bytes_at) / 1000, len(self.host.comms.clients), self.sent, self.play))
                self.bytes, self.bytes_at = 0, now
