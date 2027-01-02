"""What a server's owner writes in server.json (0.4.9): the file read with comments, every setting with what it may be, and
the words for one that is wrong. The manager uses it at its start, `manager.py check [file]` alone, and
`manager.py settings` prints the whole list as a server.json with comments.

A file that is no JSON was read as an empty one until 0.4.8.14: the manager started with the first settings, and the next
change on its page wrote them over the owner's. Now it does not start, and it says the line."""
import difflib
import json
import re


class Broken(Exception):
    """The text is no JSON. str(): what is wrong and where."""


def plain(text):
    """The JSON without comments (// and # to the line's end, /* */) and without a comma before a closing bracket. What is
    taken out becomes spaces, so a line and a column mean the same place in both."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            end = i + 1
            while end < n and text[end] not in '"\n':
                end += 2 if text[end] == '\\' else 1
            out.append(text[i:end + 1])
            i = end + 1
        elif c == '#' or text.startswith('//', i):
            end = text.find('\n', i)
            end = n if end < 0 else end
            out.append(' ' * (end - i))
            i = end
        elif text.startswith('/*', i):
            end = text.find('*/', i + 2)
            end = n if end < 0 else end + 2
            out.append(re.sub(r'[^\n]', ' ', text[i:end]))
            i = end
        else:
            out.append(c)
            i += 1
    done = ''.join(out)
    # A comma before a closing bracket, outside of the words in quotes.
    parts = re.split(r'("(?:\\.|[^"\\\n])*")', done)
    parts[::2] = [re.sub(r',(\s*[\]}])', r' \1', p) for p in parts[::2]]
    return ''.join(parts)


def has_comments(text):
    return plain(text).split() != text.split() and bool(re.search(r'#|//|/\*', text))


def parse(text):
    """The settings of a server.json's text. Broken when it is none."""
    text = text.lstrip('\ufeff')
    if not text.strip():
        return {}
    bare = plain(text)
    try:
        raw = json.loads(bare)
    except ValueError as e:
        line, column = getattr(e, 'lineno', 1), getattr(e, 'colno', 1)
        shown = text.split('\n')
        what = getattr(e, 'msg', str(e))
        words = {"Expecting ',' delimiter": 'a comma is missing before this place, or a bracket is not closed',
                 'Expecting property name enclosed in double quotes': 'the name of a setting must stand here, in "double quotes"',
                 "Expecting ':' delimiter": 'a : must stand between a setting and its value',
                 'Expecting value': 'a value must stand here: a number, true, false, or words in "double quotes"',
                 'Invalid control character at': 'the words that begin on this line have no closing "',
                 'Unterminated string starting at': 'the words that begin here have no closing "',
                 'Invalid \\escape': 'a \\ inside words must be written twice, as in "D:\\\\Servers"',
                 'Extra data': 'something stands behind the last }'}.get(what, what)
        here = shown[line - 1].strip() if line <= len(shown) else ''
        raise Broken('line %d, column %d: %s%s' % (line, column, words, '\n    %s' % here[:100] if here else '')) from None
    if not isinstance(raw, dict):
        raise Broken('line 1, column 1: the whole file must be one { ... }')
    return raw


# Every setting: (name, what it may be, what it does). The manager's own values stand in clean_config and new_server.
SERVER = [
    ('name', 'words, 48 characters at most', 'The name in the server browser.'),
    ('description', 'words, 200 characters at most', 'A line about the server, under its name.'),
    ('port', '1024 to 65535', 'UDP. Each server has its own. Open it in the firewall and forward it in the router.'),
    ('maps', 'a list of the maps below', 'What the server plays, in this order. Any mix of maps and modes.'),
    ('max_players', '2 to 24, 32 or 64', 'Places on the server, bots counted. Large Conquest always has 64. Rush has 32, or 64 beside Large Conquest.'),
    ('bots', '0 to max_players', 'Bots that play. They leave their places as players join.'),
    ('bots_total', '0 to max_players', 'Players and bots together at most this many while bots play. 0: the bots fill the server.'),
    ('bots_skill', '0 recruit, 1 regular, 2 veteran, 3 elite', 'How good the bots are.'),
    ('tickets', '"auto", "map" or 1 to 9999', 'Tickets of a team at the start of a round. auto: more on a server for more players. map: the map\'s own.'),
    ('time_limit', '0 to 600', 'Minutes until a round ends by its time. 0: no limit. In Rush the defenders win then.'),
    ('ctf_captures', '1 to 99', 'Capture the Flag: the captures that win a round.'),
    ('rush_tickets', '0, or 10 to 999', 'Rush: the tickets of the attackers at the start and after each base. 0: 75, and 150 on a server with 64 places. The defenders need none.'),
    ('round_end_delay', '15 to 300', 'Seconds between the end of a round and the next map.'),
    ('event', '"" Classic, or "reborn_ops" Reborn Operations', 'Classic is the original game\'s daytime. Reborn Operations has night, dawn and weather.'),
    ('times', 'a list of "night", "dawn" and "plain"', 'Reborn Operations: the hours it plays. plain is the original daytime.'),
    ('rotation', '"deck", "alternate" or "list"', 'Reborn Operations: the hours are dealt like cards, take turns, or stand in rounds.'),
    ('rounds', 'a list of "map" or "map:hour", 32 at most', 'Reborn Operations with the rotation "list": the rounds in their order, as "wake-ctf:night".'),
    ('event_coral', 'true or false', 'Reborn Operations: Coral Sea has rounds too, when it is in maps.'),
    ('christmas', 'true or false', 'The Christmas event on the four original maps.'),
    ('listed', 'true or false', 'The server is in the server browser. false: only Direct connect finds it.'),
    ('event_tag', '"", "event" or "community"', 'A tag beside the name in the browser: Event or Community event.'),
    ('autostart', 'true or false', 'The server starts with the manager.'),
    ('tick', '0, 30, 60, 75 or 100', 'Simulation steps a second of this server alone. 0: the tick below.'),
    ('team_balance', 'true or false', 'A player who dies on the bigger team moves over when the teams are uneven.'),
    ('balance_gap', '2 to 6', 'The teams are uneven from this difference on.'),
    ('balance_min_players', '2 to 24', 'Nobody is moved with fewer players than this.'),
    ('balance_delay', '5 to 300', 'Seconds that the teams must be uneven before somebody is moved.'),
    ('balance_block_stacking', 'true or false', 'Nobody can change to the bigger team when that makes the teams uneven.'),
    ('admins', 'player IDs with commas between them', 'Who may skip the map and change the world in the game with F9. The game shows a player\'s ID on that panel.'),
    ('custom_world', 'true or false', 'A world of your own: the settings below count only with it. The server is listed under Reborn Operations then.'),
    ('day_night', 'true or false', 'Your own world: the hour below is shown in the players\' games.'),
    ('time', '0 to 23.75', 'Your own world: the hour. 13.5 is half past one in the afternoon.'),
    ('day_minutes', '0 to 1440', 'Your own world: minutes that a whole day lasts. 0: the hour stands still.'),
    ('weather_system', 'true or false', 'Your own world: the weather below is shown.'),
    ('weather_preset', '"clear", "rain", "thunderstorm_heavy" and more, see the page', 'Your own world: the kind of weather. The page has them all in a list.'),
    ('storm_type', '0 a thunderstorm, 1 a hurricane', 'Your own world: the kind of storm.'),
    ('weather', '0 to 100', 'Your own world: how strong it is.'),
    ('cloud_cover', '0 to 100', 'Your own world: how much of the sky has clouds.'),
    ('cloud_rate', '0 to 100', 'Your own world: how fast the clouds move.'),
    ('cloud_height', '100 to 1500', 'Your own world: how high the clouds are, in metres.'),
    ('fog', '0 to 100', 'Your own world: how thick the fog is.'),
    ('ground_fog', '0 to 100', 'Your own world: how thick the mist near the ground is.'),
    ('wind', '0 to 100', 'Your own world: how strong the wind is.'),
]
WHOLE = [
    ('region', 'one of the regions in the list, or ""', 'Where the servers are. The browser shows it with its flag.'),
    ('lan_only', 'true or false', 'true: the servers are for the own network alone, and nothing goes over the internet.'),
    ('public_address', 'an address or a name, or ""', 'The address that players reach. Empty: found by itself.'),
    ('upnp', 'true or false', 'The router is asked to forward the ports.'),
    ('tick', '30, 60, 75 or 100', 'Simulation steps a second. 30 is the original game\'s, 60 is best, 75 and 100 are for trying.'),
    ('update_rate', '10 to 60', 'Updates a second to each player. 20 needs about 11 kB a second for each. 10 halves it.'),
    ('auto_update', 'true or false', 'New releases are installed by themselves. The players are told before.'),
    ('update_warning_minutes', '0 to 120', 'Minutes between that word and the update.'),
    ('start_servers', 'true or false', 'The servers start with the manager.'),
    ('shared_bot_data', 'true or false', 'The bots begin with what the bots of the official servers have learned.'),
    ('web_port', '1024 to 65535', 'TCP. The manager\'s page.'),
    ('web_remote', 'true or false', 'The page answers other machines too. It needs a password first, which the page sets.'),
]
# In the file, but not for an owner to write by hand.
KEPT = {'version', 'servers', 'backend', 'version_gate', 'required_version', 'stats_second', 'public_page', 'web_password'}
KEPT_SERVER = {'night', 'daybreak', 'ctf'}
WORLD = {'day_night', 'time', 'day_minutes', 'cloud_cover', 'cloud_rate', 'weather', 'fog', 'ground_fog', 'wind', 'cloud_height',
         'weather_system', 'weather_preset', 'storm_type'}


def near(word, words):
    found = difflib.get_close_matches(str(word).lower(), list(words), 1, 0.6)
    return ' Did you mean "%s"?' % found[0] if found else ''


def region_hint(value, regions):
    known = {'uk': 'gb', 'england': 'gb', 'us': 'us-east', 'usa': 'us-east', 'eu': 'eu-central', 'europe': 'eu-central'}.get(str(value).lower())
    return ' Did you mean "%s"?' % known if known else near(value, regions)


def say(value):
    return json.dumps(value, ensure_ascii=True)


def same(raw, used):
    if isinstance(raw, str) and isinstance(used, (int, float)) and not isinstance(used, bool):
        try:
            return float(raw) == float(used)
        except ValueError:
            return False
    if isinstance(raw, bool) != isinstance(used, bool):
        return False
    return raw == used


def notes(raw, used, maps, regions):
    """What is wrong in the settings `raw`, in the owner's words. `used`: the same as the manager will use them
    (clean_config). maps: the keys a server can play, with their names. Nothing: every setting counts as it was written."""
    out = []
    names = {n for n, _, _ in WHOLE}
    for key, value in raw.items():
        if key in names:
            if not same(value, used.get(key)):
                allowed = next(a for n, a, _ in WHOLE if n == key)
                out.append('"%s" is %s, and it can be %s. %s is used.%s' % (
                    key, say(value), allowed, say(used.get(key)), region_hint(value, regions) if key == 'region' else ''))
        elif key not in KEPT and not (key in ('name', 'maps', 'round_end_delay') and 'servers' not in raw):
            here = ' It is a setting of one server and belongs inside "servers".' if key in {n for n, _, _ in SERVER} else near(key, names)
            out.append('There is no setting "%s": it does nothing.%s' % (key, here))
    if raw.get('lan_only') is True and raw.get('web_remote') is True and not used.get('web_password'):
        out.append('"web_remote" is true without a password: the page answers this machine alone until you set one on it.')
    servers = raw.get('servers')
    if 'servers' in raw and (not isinstance(servers, list) or not servers):
        out.append('"servers" must be a list with a { ... } for each server, as in the examples. One server with the first settings is used.')
        servers = []
    names, seen = {n for n, _, _ in SERVER}, {}
    if len(servers or []) > len(used['servers']):
        out.append('There are %d servers, and one manager runs %d at most. The others are left out.' % (len(servers), len(used['servers'])))
    for n, (s, u) in enumerate(zip(servers or [], used['servers']), 1):
        who = 'Server %d' % n
        if not isinstance(s, dict):
            out.append('%s must be a { ... } with its settings. The first settings are used.' % who)
            continue
        world = u['event'] != 'reborn_ops' and not u['custom_world'] and s.get('custom_world') is not False
        for key, value in s.items():
            if key == 'maps':
                out += ['%s: %s' % (who, x) for x in map_notes(value, u['maps'], maps)]
            elif key == 'rounds':
                out += ['%s: %s' % (who, x) for x in round_notes(value, u, maps)]
            elif key == 'port':
                if not same(value, u['port']):
                    twice = 'server %d has it already' % seen[value] if value in seen else 'it can be 1024 to 65535 and none of the manager\'s own'
                    out.append('%s: "port" is %s, and %s. %d is used.' % (who, say(value), twice, u['port']))
            elif key == 'max_players' and u['max_players'] == 64 and any(m == 'large' or m.endswith('-large') for m in u['maps']):
                if not same(value, 64):
                    out.append('%s: "max_players" is %s, and Large Conquest always has 64. 64 is used.' % (who, say(value)))
            elif key == 'max_players' and u['max_players'] == 32 and any(m.endswith('-rush') for m in u['maps']):
                if not same(value, 32):
                    out.append('%s: "max_players" is %s, and a server with Rush has 32. 32 is used.' % (who, say(value)))
            elif key in ('bots', 'bots_total') and isinstance(value, int) and value > u['max_players']:
                out.append('%s: "%s" is %d, more than the server\'s %d places. %d is used.' % (who, key, value, u['max_players'], u[key]))
            elif key == 'times':
                wrong = [t for t in value if t not in ('night', 'dawn', 'plain')] if isinstance(value, list) else [value]
                if wrong or not value:
                    out.append('%s: "times" can hold "night", "dawn" and "plain". %s is used.' % (who, say(u['times'])))
            elif key == 'admins':
                left = [a for a in re.split('[,; ]+', str(value).strip()) if a and not re.fullmatch('[0-9A-Fa-f]{8}', a)]
                if left:
                    out.append('%s: "admins" holds %s, and a player ID has 8 characters, 0 to 9 and A to F.' % (who, say(left[0])))
            elif key in WORLD:
                if world and key in ('day_night', 'weather_system') and value is True and not u[key]:
                    out.append('%s: "%s" counts only with "custom_world": true.' % (who, key))
                elif (u['custom_world'] or u['event'] == 'reborn_ops') and not same(value, u[key]):
                    out.append('%s: "%s" is %s, and it can be %s. %s is used.' % (
                        who, key, say(value), next(a for k, a, _ in SERVER if k == key), say(u[key])))
            elif key in names:
                if key == 'event' and u['event'] == 'reborn_ops' and s.get('christmas') is True:
                    continue
                if not same(value, u[key]):
                    out.append('%s: "%s" is %s, and it can be %s. %s is used.' % (
                        who, key, say(value) if len(say(value)) < 60 else say(value)[:56] + '..."',
                        next(a for k, a, _ in SERVER if k == key), say(u[key]) if len(say(u[key])) < 60 else 'The beginning'))
            elif key not in KEPT_SERVER:
                here = ' It is a setting of the whole package and belongs outside of "servers".' if key in {k for k, _, _ in WHOLE} else near(key, names)
                out.append('%s: there is no setting "%s": it does nothing.%s' % (who, key, here))
        seen[u['port']] = n
        if u['event'] != 'reborn_ops' and s.get('rounds'):
            out.append('%s: "rounds" counts only with "event": "reborn_ops" and "rotation": "list".' % who)
        elif u['rotation'] != 'list' and s.get('rounds'):
            out.append('%s: "rounds" counts only with "rotation": "list".' % who)
    return out


def map_notes(value, used, maps):
    if not isinstance(value, list):
        return ['"maps" must be a list, as in "maps": ["wake", "wake-ctf"]. %s is used.' % say(used)]
    out = ['there is no map "%s": it is left out.%s' % (m, near(m, maps)) for m in value if m not in maps]
    if not [m for m in value if m in maps]:
        out.append('no map of "maps" is known. %s is used.' % say(used))
    if len(set(map(str, value))) < len(value):
        out.append('a map stands twice in "maps" and is played once in a turn. "rounds" can play one more than once.')
    return out


def round_notes(value, used, maps):
    if not isinstance(value, list):
        return ['"rounds" must be a list, as in "rounds": ["wake:night", "iwo-ctf:plain"].']
    out = ['"rounds" holds %d, and 32 are played.' % len(value)] if len(value) > 32 else []
    for r in value[:32]:
        key, _, when = str(r).rpartition(':') if str(r).rpartition(':')[2] in ('night', 'dawn', 'plain') else (str(r), '', '')
        if key not in maps:
            word = str(r).split(':')[0]
            out.append('the round "%s" is left out: there is no map "%s".%s' % (r, key, near(word, maps)) if word not in maps else
                       'the round "%s" is left out: behind the : stands "night", "dawn" or "plain".' % r)
        elif when and when not in used['times']:
            out.append('the round "%s" is left out: "%s" is not in "times".' % (r, when))
    return out


def listing(first, server, labels, regions):
    """Every setting as a server.json with comments. first, server: the first settings (clean_config, new_server)."""
    def lines(rows, values, indent):
        out = []
        for name, allowed, does in rows:
            out += ['%s// %s' % (indent, does), '%s// Can be: %s' % (indent, allowed), '%s%s: %s,' % (indent, say(name), say(values.get(name, 0))), '']
        return out
    out = ['// Every setting of a Battlefield 1943 Reborn server, with its first value.',
           '// You need only the lines that you want to change. A setting that is not in the file has its first value.',
           '// Lines that begin with // are comments. The manager\'s page writes the file anew without them when you save there,',
           '// and keeps the one before as server.json.before.',
           '//', '// The maps:']
    out += ['//   %-18s %s' % (k, t) for k, t in labels]
    out += ['//', '// The regions:']
    row = '//  '
    for k in regions:
        if len(row) + len(k) > 110:
            out.append(row)
            row = '//  '
        row += ' ' + k
    out += [row, '{']
    out += lines(WHOLE, first, '  ')
    out += ['  // One { ... } for each server, 16 at most, with a comma between them.', '  "servers": [', '    {']
    out += lines(SERVER, server, '      ')
    while not out[-1]:
        out.pop()
    out[-1] = out[-1].rstrip(',')
    out += ['    }', '  ]', '}']
    return '\n'.join(out) + '\n'
