"""NativeXRenderer's settings of Reborn 0.4.8.14 on our layer (task T-0244, track api): writes or checks settings.cpp.

  python -I port/renderer/features/api/settings.py --check   settings.cpp is what NativeXRenderer defines
  python -I port/renderer/features/api/settings.py --write   writes settings.cpp again

It reads every REXCVAR_DEFINE_* of NativeXRenderer's src in local/reborn-0814 of the main checkout (Reborn 7d2d6147,
read only) and gives each the same name, type, default, category, description and limits (.range, .allowed), in the order
of the files and their lines. One default depends on the system in NativeXRenderer: soft_shadows_alpha_tested is
false on macOS only, so it is true here (Windows and Linux, DECISIONS.md of 3 Dec 2026). A default that is a constant
of one of its headers is written as that constant's number. Nothing is written outside this folder. NativeXRenderer is
MIT (Copyright (c) 2026 Gustavo Garcia); its descriptions are kept as it wrote them.

LEFT_OUT has the settings that ours does not have, by reason: nothing here would read them, and Reborn's code does not name
them ("python -I port/reborn/build/uses.py --unread" lists such settings). A profile or a command line that still has one
does no harm: the program passes over a name that it does not know, and the profile keeps the line.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(HERE))))
sys.path.insert(0, os.path.join(ROOT, 'scripts'))
import bflib  # noqa: E402

OUT = os.path.join(HERE, 'settings.cpp')
BACKSLASH = chr(92)
# The defaults NativeXRenderer gives through a constant, as they are on Windows and Linux.
CONSTANTS = {'kSoftShadowsAlphaTested': 'true'}
TYPES = ('BOOL', 'INT32', 'UINT32', 'DOUBLE', 'STRING')
# Names without native_x_renderer_, but for native_partition_overlap.
LEFT_OUT = {
    'of the temporal upscalers, which 0.4.8.14 offers to nobody':
        'camera_vote dlss_bias_mask dlss_preset object_motion reactive_after_decals reactive_before_effects reactive_mask '
        'reactive_scale reactive_sea reactive_weapon upscaler_mip_bias upscaler_world_depth views',
    'how NativeXRenderer or DiligentCore works inside, which ours does in one way':
        'binding_cache dynamic_heap_mb keep_pipeline_cache map_guest_memory pipeline_storage '
        'present_with_swaps read_back_queued record_thread record_thread_cores replay_threads sparse_guest_memory thread '
        'unwatch_rewritten upload_ahead',
    'aids of its developers':
        'compare_unwatched debug_hud draw_log replay_recorded_targets trace trace_dump_at trace_dump_frames trace_interval '
        'verify verify_at verify_frames',
    'its default is a constant in our code':
        'param_gen_texel_centre scene_pipeline_wait_ms pipeline_wait_budget_ms wait_offscreen_pipelines '
        'native_partition_overlap',
    'off or without effect in the original too (planar: only with the switch NXR_PLANAR_REFLECTION)':
        'christmas_snow_bursts tick_interpolation flag_cloth planar_cull planar_every planar_scale',
}


def source_dir():
    return os.path.join(bflib.local_dir(), 'reborn-0814', 'bf', 'third_party', 'native-x-renderer', 'src')


def call_end(text, start):
    """The index after the closing parenthesis of a call whose arguments start at `start`."""
    depth, quoted, escaped, at = 1, False, False, start
    while depth:
        c = text[at]
        if quoted:
            if escaped:
                escaped = False
            elif c == BACKSLASH:
                escaped = True
            elif c == '"':
                quoted = False
        elif c == '"':
            quoted = True
        elif c == '(':
            depth += 1
        elif c == ')':
            depth -= 1
        at += 1
    return at


def arguments(body):
    parts, cur, quoted, escaped, depth = [], '', False, False, 0
    for c in body:
        if quoted:
            cur += c
            if escaped:
                escaped = False
            elif c == BACKSLASH:
                escaped = True
            elif c == '"':
                quoted = False
            continue
        if c == '"':
            quoted = True
        elif c in '([{':
            depth += 1
        elif c in ')]}':
            depth -= 1
        if c == ',' and depth == 0:
            parts.append(cur.strip())
            cur = ''
            continue
        cur += c
    parts.append(cur.strip())
    return parts


def literal_text(token):
    """The text of adjacent string literals, joined, with their escapes kept as written."""
    pieces = re.findall(r'"((?:[^"' + re.escape(BACKSLASH) + r']|' + re.escape(BACKSLASH) + r'.)*)"', token, re.S)
    if not pieces:
        raise SystemExit('settings.py: not a string: %s' % token[:80])
    return ''.join(pieces)


def chained(text, end):
    """The limits chained after a definition (.range(...), .allowed(...)), as written, up to its semicolon."""
    rest = text[end:]
    semicolon = rest.find(';')
    tail = ' '.join(rest[:semicolon].split())
    if tail and not re.fullmatch(r'(\.(range|allowed|lifecycle|debug_only)\(.*?\))+', tail.replace(' ', '')):
        raise SystemExit('settings.py: an unknown part after a setting: %s' % tail[:80])
    return tail


def constant(folder, name):
    """The number of a constexpr of a header of the folder (its name as a setting gives it), or None."""
    short = name.rsplit('::', 1)[-1]
    if not re.fullmatch(r'k[A-Z][A-Za-z0-9]*', short):
        return None
    for header in sorted(os.listdir(folder)):
        if header.endswith('.h'):
            with open(os.path.join(folder, header), encoding='utf-8') as inp:
                m = re.search(r'constexpr [^;]*?[ ,]%s = (-?[0-9]+(?:[.][0-9]+)?)f?[,;]' % short, inp.read())
            if m:
                return m.group(1)
    return None


def read_settings(folder):
    found = []
    for name in sorted(os.listdir(folder)):
        if not name.endswith(('.cpp', '.h', '.inc')):
            continue
        with open(os.path.join(folder, name), encoding='utf-8') as inp:
            text = inp.read()
        for m in re.finditer(r'REXCVAR_DEFINE_(%s)\(' % '|'.join(TYPES), text):
            end = call_end(text, m.end())
            parts = arguments(text[m.end():end - 1])
            if len(parts) != 4:
                raise SystemExit('settings.py: %s line %d has %d arguments' %
                                 (name, text.count('\n', 0, m.start()) + 1, len(parts)))
            setting, default, category, description = parts
            default = CONSTANTS.get(default) or constant(folder, default) or default
            if not re.fullmatch(r'true|false|-?[0-9]+(\.[0-9]+)?(e-?[0-9]+)?f?|"[^"]*"', default):
                raise SystemExit('settings.py: %s has a default that is not a plain value: %s' % (setting, default))
            found.append({'file': name, 'type': m.group(1), 'name': setting, 'default': default,
                          'category': literal_text(category), 'description': literal_text(description),
                          'limits': chained(text, end)})
    return found


def left_out():
    """The whole names of LEFT_OUT."""
    names = ' '.join(LEFT_OUT.values()).split()
    return {n if n.startswith('native_') else 'native_x_renderer_' + n for n in names}


def wrap(text, first, width=116):
    """A C string, as adjacent literals of at most `width` columns, split only after a space."""
    lines, cur = [], ''
    limit = width - first - 3
    for word in re.split(r'(?<= )', text):
        if cur and len(cur) + len(word) > limit:
            lines.append(cur)
            cur = ''
            limit = width - first - 3
        cur += word
    lines.append(cur)
    return ('\n' + ' ' * first).join('"%s"' % line for line in lines)


def render(settings, without):
    out = ['// NativeXRenderer\'s settings of Reborn 0.4.8.14 (7d2d6147) on our layer, written by settings.py from its src',
           '// (task T-0244): the same names, types, defaults, categories, descriptions and limits, so that saved settings',
           '// and the calls of Reborn\'s code (REXCVAR_GET of a NativeXRenderer setting) find them. NativeXRenderer is MIT,',
           '// Copyright (c) 2026 Gustavo Garcia. Only in a build with no NativeXRenderer (compat.h): the names would clash.',
           '// %d settings. %d more are left out, since nothing here would read them: LEFT_OUT in settings.py says why.'
           % (len(settings), without),
           '// Do not edit by hand: change settings.py and write it again.',
           '#include <rex/cvar.h>',
           '']
    current = None
    for s in settings:
        if s['file'] != current:
            current = s['file']
            out.append('// %s' % current)
        head = 'REXCVAR_DEFINE_%s(%s, %s, "%s",' % (s['type'], s['name'], s['default'], s['category'])
        indent = len('REXCVAR_DEFINE_%s(' % s['type'])
        line = head + '\n' + ' ' * indent + wrap(s['description'], indent) + ')'
        if s['limits']:
            line += '\n    ' + s['limits']
        out.append(line + ';')
    return '\n'.join(out) + '\n'


def main():
    parser = argparse.ArgumentParser()
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--check', action='store_true')
    group.add_argument('--write', action='store_true')
    args = parser.parse_args()
    folder = source_dir()
    if not os.path.isdir(folder):
        sys.exit('settings.py: NativeXRenderer is not at %s (scripts/coverage/setup.py makes the copy)' % folder)
    settings = read_settings(folder)
    names = [s['name'] for s in settings]
    if len(set(names)) != len(names):
        sys.exit('settings.py: a setting is defined twice')
    without = left_out()
    if without - set(names):
        sys.exit('settings.py: LEFT_OUT has names that NativeXRenderer does not define: %s' %
                 ' '.join(sorted(without - set(names))))
    ours = [s for s in settings if s['name'] not in without]
    text = render(ours, len(without))
    if args.write:
        with open(OUT, 'w', encoding='utf-8', newline='\n') as out:
            out.write(text)
        print('settings.py: %d settings written to %s, %d left out' % (len(ours), OUT, len(without)))
        return 0
    with open(OUT, encoding='utf-8') as inp:
        same = inp.read() == text
    print('settings.py: %d settings in NativeXRenderer, %d of them left out; settings.cpp %s'
          % (len(settings), len(without), 'matches' if same else 'DIFFERS (run --write)'))
    return 0 if same else 1


if __name__ == '__main__':
    sys.exit(main())
