"""Tests of the Christmas boss mode's host side (server/xmas_boss.py) without a game: the events file's switch, the
dedicated server's mode file, its state file read and relayed (kind 18), and the fight music's sections (its loop
wrapping, its rage branch and rage loop). Run: python -I server/test_xmas_boss.py"""
import asyncio
import os
import struct
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xmas_boss  # noqa: E402


class Client:
    def __init__(self, addr):
        self.addr = addr


class Comms:
    def __init__(self):
        self.clients = {1: Client(('127.0.0.1', 5000)), 2: Client(('127.0.0.1', 5001))}
        self.sent = []

    def send(self, kind, body, addr):
        self.sent.append((kind, body, addr))


class Host:
    def __init__(self):
        self.comms = Comms()
        self.notes = []

    def note(self, text):
        self.notes.append(text)


def write_song(path, count, rate=48000, samples=1152):
    """A .bfmusic file whose every frame holds its own index (4 bytes after its 6 byte look ahead)."""
    out = bytearray(b'BFMUSIC1' + struct.pack('>IIIff', rate, samples, count, 120.0, 0.5))
    for i in range(count):
        payload = struct.pack('>I', i)
        out += struct.pack('>H', len(payload)) + bytes(xmas_boss.LOOK) + payload
    with open(path, 'wb') as f:
        f.write(out)


def read(path):
    with open(path, encoding='utf-8') as f:
        return f.read()


def frame_index(data):
    return struct.unpack_from('>I', data, xmas_boss.LOOK)[0]


def state_bytes(phase, ending=0, flags=0, stage=1, version=2):
    """A state as the dedicated server writes it (bf/src/xmas_boss_shared.h Encode): no projectiles, minions, waves or
    events. Version 1 (before the three stages) is the same first 42 bytes without the stage block or the minions."""
    b = struct.pack('>BBHf', version, phase, 7, 3.5) + bytes([2, 3]) + struct.pack('>ff', 900.0, 1000.0)
    b += struct.pack('>ffff', 1100.0, 1200.0, 1000.0, 1300.0)
    b += bytes([2]) + struct.pack('>f', 0.5) + bytes([1, ending, flags]) + struct.pack('>f', 1.0)
    if version == 1:
        return b + bytes([0, 0, 0])
    b += bytes([stage]) + struct.pack('>fff', 12.0, 0.4, 300.0) + bytes([128])
    return b + bytes([0, 0, 0, 0])


class SwitchTest(unittest.TestCase):
    def test_config_values(self):
        x = xmas_boss.XmasBoss(Host())
        x.set_config(True, '/srv/events.json')
        self.assertTrue(x.on())
        self.assertEqual(x.cfg, {})
        x.set_config({'music': 'm.json', 'hp_scale': 0.5}, '/srv/events.json')
        self.assertEqual(x.cfg['hp_scale'], 0.5)
        x.set_config({'enabled': False}, '/srv/events.json')
        self.assertFalse(x.on())
        x.set_config(None, '/srv/events.json')
        self.assertFalse(x.on())
        x.set_config('yes', '/srv/events.json')  # anything but true or a table: off
        self.assertFalse(x.on())

    def test_mode_file(self):
        with tempfile.TemporaryDirectory() as d:
            x = xmas_boss.XmasBoss(Host())
            x.mode_file = os.path.join(d, 'event_mode.txt')
            x.set_config({'hp_scale': 0.25, 'attack_scale': 2, 'carrier_scale': True}, os.path.join(d, 'events.json'))
            x.write_mode()
            text = read(x.mode_file)
            self.assertEqual(text, 'boss 1\nhp_scale 0.25\nattack_scale 2\n')  # (a true/false is no number)
            x.set_config(None, '')
            x.write_mode()
            self.assertEqual(open(x.mode_file, encoding='utf-8').read(), 'boss 0\n')


class StateTest(unittest.TestCase):
    def test_read_and_relay(self):
        with tempfile.TemporaryDirectory() as d:
            host = Host()
            x = xmas_boss.XmasBoss(host)
            x.state_file = os.path.join(d, 'boss_state.bin')
            x.set_config(True, '')
            data = state_bytes(xmas_boss.LOST, ending=3, flags=1)
            with open(x.state_file, 'wb') as f:
                f.write(data)
            now = time.monotonic()
            x.read_state(now)
            self.assertEqual((x.phase, x.ending, x.flags), (xmas_boss.LOST, 3, 1))
            x.relay(now)
            self.assertEqual(len(host.comms.sent), 2)
            self.assertTrue(all(k == xmas_boss.C_BOSS and b == data for k, b, _ in host.comms.sent))
            x.relay(now + 0.05)  # (ten a second at most)
            self.assertEqual(len(host.comms.sent), 2)
            x.relay(now + 0.1)
            self.assertEqual(len(host.comms.sent), 4)
            # Stale (the server stopped writing): nothing more is sent.
            x.read_state(now + 10)
            self.assertEqual(x.phase, xmas_boss.OFF)
            x.relay(now + 10.2)
            self.assertEqual(len(host.comms.sent), 4)

    def test_stage_and_version_1(self):
        with tempfile.TemporaryDirectory() as d:
            x = xmas_boss.XmasBoss(Host())
            x.state_file = os.path.join(d, 'boss_state.bin')
            x.set_config(True, '')
            with open(x.state_file, 'wb') as f:
                f.write(state_bytes(xmas_boss.FIGHT, flags=1, stage=3))
            x.read_state(time.monotonic())
            self.assertEqual((x.phase, x.flags, x.stage), (xmas_boss.FIGHT, 1, 3))
            # A version 1 server (one stage) is still relayed: the ending and flags are where they were.
            with open(x.state_file, 'wb') as f:
                f.write(state_bytes(xmas_boss.SAVED, ending=1, version=1))
            os.utime(x.state_file, ns=(time.time_ns(), time.time_ns() + 5_000_000))
            x.read_state(time.monotonic())
            self.assertEqual((x.phase, x.ending, x.stage), (xmas_boss.SAVED, 1, 0))

    def test_short_or_other_version_ignored(self):
        with tempfile.TemporaryDirectory() as d:
            x = xmas_boss.XmasBoss(Host())
            x.state_file = os.path.join(d, 'boss_state.bin')
            x.set_config(True, '')
            with open(x.state_file, 'wb') as f:
                f.write(b'\x03' + state_bytes(xmas_boss.FIGHT)[1:])
            x.read_state(time.monotonic())
            self.assertEqual(x.state, b'')


class MusicTest(unittest.TestCase):
    def make(self, d):
        host = Host()
        x = xmas_boss.XmasBoss(host)
        path = os.path.join(d, 'fight.bfmusic')
        write_song(path, 150)
        x.fight = x.song = xmas_boss.Song(path)
        # Frames: the loop 50 to 100, the branch at 83, the rage 100 to 150, its loop from 125.
        f = x.fight.seconds
        x.cues = {'loop': [50 * f, 100 * f], 'rage_branch': 83 * f, 'rage': [100 * f, 150 * f],
                  'rage_loop_start': 125 * f}
        return x

    def test_loop_wraps_then_rage(self):
        with tempfile.TemporaryDirectory() as d:
            x = self.make(d)
            seq = [frame_index(x.next_frame()) for _ in range(260)]
            self.assertEqual(seq[:100], list(range(100)))
            self.assertEqual(seq[100], 50)  # the loop's end goes back to its start, never on into the rage
            self.assertTrue(max(seq) < 100)
            x.raging = True
            seq = [frame_index(x.next_frame()) for _ in range(200)]
            self.assertIn(100, seq)
            i = seq.index(100)
            self.assertEqual(seq[i - 1], 82)  # the branch: frame 83's place plays the rage's first frame
            after = seq[i:]
            self.assertTrue(all(v >= 100 for v in after))
            self.assertIn(125, after[50:])  # its end goes back to the rage loop's start
            self.assertTrue(max(after) < 150)

    def test_cue_by_phase(self):
        with tempfile.TemporaryDirectory() as d:
            for name in ('fight', 'win', 'lose'):
                write_song(os.path.join(d, 'xmas_boss_%s.bfmusic' % name), 40)
            with open(os.path.join(d, 'xmas_boss_music.json'), 'w', encoding='utf-8') as f:
                f.write('{"loop": [0.2, 0.6], "rage_branch": 0.4, "rage": [0.6, 0.9], "rage_loop_start": 0.7}')
            host = Host()
            x = xmas_boss.XmasBoss(host)
            x.set_config(True, os.path.join(d, 'events.json'))

            async def run():
                x.phase = xmas_boss.FIGHT
                x.music(time.monotonic())
                self.assertEqual(x.cue, 'fight')
                await asyncio.sleep(0.2)
                x.phase = xmas_boss.SAVED
                x.music(time.monotonic())
                self.assertEqual(x.cue, 'win')
                x.phase = xmas_boss.OFF
                x.music(time.monotonic())
                self.assertEqual(x.cue, '')
                await asyncio.sleep(0.05)

            asyncio.run(run())
            music = [b for k, b, _ in host.comms.sent if k == xmas_boss.C_MUSIC]
            self.assertTrue(any(b[1] == 1 for b in music))   # frames of the fight
            self.assertTrue(any(b[1] == 0 for b in music))   # the stop
            self.assertTrue(any('music win starts' in n for n in host.notes))

    def test_calm_louder_until_the_rage(self):
        """The fight's music before its rage goes out calm_db louder; in the rage it eases back to the track's gain."""
        with tempfile.TemporaryDirectory() as d:
            for name in ('fight', 'win', 'lose'):
                write_song(os.path.join(d, 'xmas_boss_%s.bfmusic' % name), 60)
            with open(os.path.join(d, 'xmas_boss_music.json'), 'w', encoding='utf-8') as f:
                f.write('{"loop": [0.24, 0.72], "rage_branch": 0.48, "rage": [0.72, 1.44], "rage_loop_start": 0.96}')
            host = Host()
            x = xmas_boss.XmasBoss(host)
            x.set_config({}, os.path.join(d, 'events.json'))

            async def run():
                x.phase = xmas_boss.FIGHT
                x.music(time.monotonic())
                await asyncio.sleep(0.4)
                x.raging = True
                await asyncio.sleep(1.2)
                x.phase = xmas_boss.OFF
                x.music(time.monotonic())
                await asyncio.sleep(0.05)

            asyncio.run(run())
            gains = [struct.unpack_from('>f', b, 4)[0] for k, b, _ in host.comms.sent if k == xmas_boss.C_MUSIC and b[1] == 1]
            base = 0.5  # (write_song's gain)
            self.assertAlmostEqual(gains[0], base * 10 ** (4 / 20.0), places=4)  # 4 dB louder from the start
            self.assertTrue(x.in_rage)
            self.assertAlmostEqual(gains[-1], base, delta=0.03)  # the rage eased to the track's own gain


if __name__ == '__main__':
    unittest.main()
