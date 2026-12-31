"""1943 Reborn server container: the container's settings into <data>/server.json before the manager starts.

Run by entrypoint.sh as the server's own user, at every start of the container. It lives outside the program folders
(bin, server, python), so the image's program files stay those of the release archive (the main backend's build check).

First start (no server.json yet): the package's server.default.json, with UPnP off (a container on Docker's own bridge
network cannot reach the router's UPnP; BF_UPNP=1 turns it back on for network_mode: host) and BF_SERVER_NAME as the
first server's name.

Every start: the BF_* settings below that are set win over what server.json holds (the page can change the others).
  BF_WEB_PASSWORD / BF_WEB_PASSWORD_FILE  the manager page's password (stored only as a salted hash, as the page's own
                                          Password does); with one, the page listens on every address (port 18280), so
                                          it can be reached through the container's published port
  BF_WEB_REMOTE=0                         the page stays inside the container even with a password
  BF_UPNP, BF_AUTO_UPDATE, BF_LAN_ONLY, BF_SHARED_BOT_DATA   1 or 0
  BF_PUBLIC_ADDRESS, BF_REGION            as on the page (Network)
  BF_BACKEND                              tests only: another main backend (leave it unset)
Never prints the password."""
import base64
import hashlib
import hmac
import json
import os
import secrets
import sys

DATA = os.path.abspath(os.environ.get('BF_SERVER_DATA') or '/data')
CONFIG = os.path.join(DATA, 'server.json')
PROGRAM = os.environ.get('BF_DOCKER_PROGRAM') or '/opt/bf1943-reborn-server'
TRUE, FALSE = ('1', 'true', 'yes', 'on'), ('0', 'false', 'no', 'off')


def say(text):
    print('bf1943-docker: ' + text, flush=True)


def flag(name):
    """True, False, or None when the variable is unset or empty."""
    value = (os.environ.get(name) or '').strip().lower()
    if not value:
        return None
    if value in TRUE:
        return True
    if value in FALSE:
        return False
    sys.exit('bf1943-docker: %s must be 1 or 0, not %r' % (name, os.environ.get(name)))


def text(name, limit=64):
    value = (os.environ.get(name) or '').strip()
    return value[:limit] if value else None


def password():
    """BF_WEB_PASSWORD_FILE (a Docker secret) first, else BF_WEB_PASSWORD."""
    path = os.environ.get('BF_WEB_PASSWORD_FILE')
    if path:
        try:
            with open(path, encoding='utf-8') as f:
                value = f.read().strip()
        except OSError as e:
            sys.exit('bf1943-docker: BF_WEB_PASSWORD_FILE %s cannot be read (%s)' % (path, e.strerror))
        if not value:
            sys.exit('bf1943-docker: BF_WEB_PASSWORD_FILE %s is empty' % path)
        return value
    return os.environ.get('BF_WEB_PASSWORD') or None


# The page's own password record (server/manager.py password_record / password_ok): PBKDF2-SHA256, 200,000 rounds.
def record(value):
    salt = secrets.token_bytes(16)
    digest = hashlib.pbkdf2_hmac('sha256', value.encode('utf-8'), salt, 200000)
    return {'salt': base64.b64encode(salt).decode(), 'hash': base64.b64encode(digest).decode()}


def matches(rec, value):
    try:
        salt, want = base64.b64decode(rec['salt']), base64.b64decode(rec['hash'])
    except (KeyError, TypeError, ValueError):
        return False
    return hmac.compare_digest(hashlib.pbkdf2_hmac('sha256', value.encode('utf-8'), salt, 200000), want)


def main():
    os.makedirs(DATA, exist_ok=True)
    first = not os.path.exists(CONFIG)
    if first:
        try:
            with open(os.path.join(PROGRAM, 'server.default.json'), encoding='utf-8') as f:
                cfg = json.load(f)
        except (OSError, ValueError):
            cfg = {}
        cfg['upnp'] = False
        name = text('BF_SERVER_NAME', 32)
        if name and cfg.get('servers'):
            cfg['servers'][0]['name'] = name
    else:
        # As the manager reads it (server/settings.py, 0.4.9): an owner's own file may have comments.
        sys.path.insert(0, os.path.join(PROGRAM, 'server'))
        import settings
        try:
            with open(CONFIG, encoding='utf-8') as f:
                before = f.read()
            cfg = settings.parse(before)
        except (OSError, ValueError, settings.Broken) as e:
            sys.exit('bf1943-docker: %s cannot be read: %s\nNothing was changed. Correct that line and start the container '
                     'again.' % (CONFIG, e))
        cfg.setdefault('upnp', False)

    changed = []
    for name, key in (('BF_UPNP', 'upnp'), ('BF_AUTO_UPDATE', 'auto_update'), ('BF_LAN_ONLY', 'lan_only'),
                      ('BF_SHARED_BOT_DATA', 'shared_bot_data')):
        value = flag(name)
        if value is not None and cfg.get(key) is not value:
            cfg[key] = value
            changed.append('%s %s' % (key, 'on' if value else 'off'))
    for name, key in (('BF_PUBLIC_ADDRESS', 'public_address'), ('BF_REGION', 'region'), ('BF_BACKEND', 'backend')):
        value = text(name)
        if value is not None and cfg.get(key) != value:
            cfg[key] = value
            changed.append(key)

    secret = password()
    if secret:
        if not (isinstance(cfg.get('web_password'), dict) and matches(cfg['web_password'], secret)):
            cfg['web_password'] = record(secret)
            changed.append('page password')
    remote = flag('BF_WEB_REMOTE')
    want_remote = bool(cfg.get('web_password')) if remote is None else (remote and bool(cfg.get('web_password')))
    if secret or remote is not None:
        if cfg.get('web_remote') is not want_remote:
            cfg['web_remote'] = want_remote
            changed.append('page %s' % ('on every address' if want_remote else 'inside the container only'))

    if first or changed:
        if not first and settings.has_comments(before):  # the owner's own file with its comments stays beside it
            with open(CONFIG + '.before', 'w', encoding='utf-8', newline='\n') as f:
                f.write(before)
        tmp = '%s.tmp%d' % (CONFIG, os.getpid())
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write(json.dumps(cfg, indent=2, ensure_ascii=False) + '\n')
        os.replace(tmp, CONFIG)
    if first:
        say('new settings in %s (UPnP %s)' % (CONFIG, 'on' if cfg.get('upnp') else 'off'))
    if changed:
        say('from the container\'s environment: ' + ', '.join(changed))
    port = cfg.get('web_port') or 18280
    if cfg.get('web_remote') and cfg.get('web_password'):
        say('the manager page: http://<this host>:%s/ (publish TCP %s; sign in with the page password)' % (port, port))
    else:
        say('the manager page listens inside the container only: set BF_WEB_PASSWORD (or BF_WEB_PASSWORD_FILE) to '
            'reach it on TCP %s, or use the command line: docker exec <container> bf1943-server status' % port)
    if not os.path.exists(os.path.join(DATA, 'game', 'default.xex')) and not os.environ.get('BF_GAME_PACKAGE'):
        say('the game is not installed yet: mount your own copy of the game and set BF_GAME_PACKAGE to its path in '
            'the container, or run: docker exec <container> bf1943-server install <path in the container>')


if __name__ == '__main__':
    main()
