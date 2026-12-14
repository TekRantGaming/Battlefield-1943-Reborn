"""The Christmas event's storm (server/gmhost.py, D545 and D547) without the game: a World on a stand-in host.

Checks: the picks' weights (Light 0.75, Medium 0.25 by default; --christmas-storm-medium and --christmas-storm-max
move them); the split over many rolls of the wander's pick, for the first level and for each change; nothing over
Medium by default; the blizzard's Light to Heavy on the straight line from its Soft (D547); the event's world while
events.json has it on, and the world as it was once it is off.

    python -I tools/test_christmas_storm.py
"""
import os
import sys
import types

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'server'))
import gmhost  # noqa: E402

FAILS = []


def check(what, ok, detail=''):
    print('%s  %s%s' % ('PASS' if ok else 'FAIL', what, '' if ok else '   ' + str(detail)[:400]))
    if not ok:
        FAILS.append(what)


def world(medium=0.25, top=2):
    host = types.SimpleNamespace(comms=types.SimpleNamespace(events_flags=0), notes=[])
    host.note = host.notes.append
    w = gmhost.World(host)
    w.xmas_medium, w.xmas_max = medium, top
    return w, host


w, host = world()
weights = w.christmas_weights()
check('the default weights are Light 0.75 and Medium 0.25, nothing else', weights == (0.0, 0.75, 0.25, 0.0, 0.0),
      weights)

# Each change's pick, many rolls.
wander = gmhost.StormWander(gmhost.BLIZZARD, 1, gmhost.preset_values(gmhost.BLIZZARD, 1), 1234, 20, 30, 0.35, weights)
picks = [wander.pick() for _ in range(40000)]
light = picks.count(1) / len(picks)
check('over 40,000 picks Light is 75 % within 1 %', abs(light - 0.75) < 0.01, light)
check('no pick over Medium or under Light', set(picks) <= {1, 2}, set(picks))

# The first level, as christmas_storm starts it (a new seed each time).
firsts = [gmhost.StormWander(gmhost.BLIZZARD, 1, gmhost.preset_values(gmhost.BLIZZARD, 1), s ^ 0x5A5A, 20, 30, 0.35,
                             weights).pick() for s in range(20000)]
light = firsts.count(1) / len(firsts)
check('over 20,000 starts Light is 75 % within 1.5 %', abs(light - 0.75) < 0.015, light)

# The changes as the wander runs them (a repeat holds the level).
wander = gmhost.StormWander(gmhost.BLIZZARD, 1, gmhost.preset_values(gmhost.BLIZZARD, 1), 99, 1, 1, 0.35, weights)
tos = []
for _ in range(200000):
    if wander.step(0.1):
        tos.append(wander.to_level)
light = tos.count(1) / len(tos)
check('over %d changes Light is 75 %% within 1.5 %%' % len(tos), abs(light - 0.75) < 0.015, light)

w2, _ = world(medium=0.5, top=4)
check('--christmas-storm-medium 0.5 with --christmas-storm-max full shares 0.5 over Medium, Heavy and Full',
      all(abs(a - b) < 1e-9 for a, b in zip(w2.christmas_weights(), (0.0, 0.5, 0.5 / 3, 0.5 / 3, 0.5 / 3))),
      w2.christmas_weights())

# D547: Light to Heavy on the straight line in the knobs from the blizzard's Soft to its Full.
soft, full = gmhost.preset_values(gmhost.BLIZZARD, 0), gmhost.preset_values(gmhost.BLIZZARD, 4)
ps, pf = gmhost.StormWander.precipitation(soft[1]), gmhost.StormWander.precipitation(full[1])
for level, t in ((1, 0.25), (2, 0.5), (3, 0.75)):
    row = gmhost.preset_values(gmhost.BLIZZARD, level)
    want = (soft[0] + t * (full[0] - soft[0]), gmhost.StormWander.weather_of(ps + t * (pf - ps)),
            ((soft[2] ** (2 / 3) + t * (full[2] ** (2 / 3) - soft[2] ** (2 / 3)))) ** 1.5, soft[3] + t * (full[3] - soft[3]))
    check('blizzard %s on the line from Soft (D547)' % gmhost.WEATHER_LEVELS[level],
          all(abs(a - b) < 0.0015 for a, b in zip(row[:4], want)), (row, want))
check('blizzard Light snows at about a quarter of the full fall',
      abs(gmhost.StormWander.precipitation(gmhost.preset_values(gmhost.BLIZZARD, 1)[1]) - 0.264) < 0.01)

# The event on, then off.
w, host = world()
w.cover, w.weather, w.fog = 0.35, 0.0, 0.0
host.comms.events_flags = gmhost.EVENT_CHRISTMAS
w.christmas_storm(10.0)
check('with the event on the world is the blizzard at Light or Medium', w.line == gmhost.BLIZZARD and w.level in (1, 2)
      and w.weather_system, (w.line, w.level))
host.comms.events_flags = 0
w.christmas_storm(11.0)
check('with the event off the world is as it was', (w.cover, w.weather, w.fog, w.xmas_wander) == (0.35, 0.0, 0.0, None),
      (w.cover, w.weather, w.fog))

print('%d failed' % len(FAILS) if FAILS else 'all passed')
sys.exit(1 if FAILS else 0)
