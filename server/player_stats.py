"""A player's name as the backend keeps it. (Until 0.4.8.12 each player's stats by name too: careers.py now.)"""

TM = '\u2122'  # the trademark sign a soldier name may end with (since v0.4.7.4: ZALIAS plays as "ZALIAS\u2122")


def clean_name(name):
    """A name as players' games and the backend keep it: letters, digits, spaces and underscores, and one trademark
    sign kept at its end, at most 15 bytes in UTF-8 (the game's own name buffers: bf/src/player_name.h)."""
    raw = str(name)
    core = ''.join(c for c in raw if c.isalnum() or c in ' _')[:15].strip()
    if TM in raw and core:
        return core[:12].rstrip() + TM
    return core
