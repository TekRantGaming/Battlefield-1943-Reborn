"""Only fn_827D8B98 of the game reads KeTimeStampBundle, the kernel's count of milliseconds: python -I port/runtime/build/test_clock_word.py

port/app/src/bind_time.cpp answers that function out of the clock itself, and nothing writes the kernel's count any more. A
second reader would see a count that stands. So this goes through every load and every address of the game's generated
code, as the program is built from it, and through the words of the game's image, and fails when the variable is named
anywhere else.
"""
import array
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import runtime_build as rb  # noqa: E402

VARIABLE = 0x82000954  # the import's place: it holds the address of the 24 bytes
READER = 'sub_827D8B98'
# A line of the generated code names the instruction it stands for. Constants: lis, li, addi, ori. Loads and stores: d(rA), rA,rB.
# In two pieces: the search for the game's code (scripts/ci/check_game_files.py) stops at the whole word.
BEGIN = b'DEFINE_REX_' b'FUNC('
LINE = re.compile(rb'DEFINE_REX_FUNC\((\w+)\)|^\s*// (?:(lis|li) (r\d+),(-?\d+)|(addi|ori) (r\d+),(r\d+),(-?\d+)|'
                  rb'(mr) (r\d+),(r\d+)|((?:l|st)\w+) \w+,(-?\d+)\((r\d+)\)|((?:l|st)\w+) \w+,(r\d+),(r\d+))', re.M)


def users(text, variable=VARIABLE):
    """(function, instruction) for each place that reads, writes or makes the address. A register keeps the last constant
    it got, also past a branch or a call, so a place can be named wrongly but none is left out."""
    function, value, found = '', {}, []
    for m in LINE.finditer(text):
        name, wide, wide_to, wide_value, add, add_to, add_from, add_value, move, move_to, move_from, _, near, base, _, one, two = m.groups()
        address = None
        if name:
            function, value = name.decode(), {}
        elif wide:
            value[wide_to] = int(wide_value) << (16 if wide == b'lis' else 0)
        elif add:
            if add_from in value:
                more = int(add_value)
                address = value[add_to] = value[add_from] + more if add == b'addi' else value[add_from] | more
        elif move:
            if move_from in value:
                value[move_to] = value[move_from]
        elif base:
            if base in value:
                address = value[base] + int(near)
        elif one in value and two in value:
            address = value[one] + value[two]
        if address is not None and variable <= address & 0xFFFFFFFF < variable + 4:
            found.append((function, m[0].decode().strip()))
    return found


def main():
    failed = 0

    def check(what, holds):
        nonlocal failed
        failed += not holds
        print('%s %s' % ('ok    ' if holds else 'FAILED', what))

    ways = (b'lwz r3,2388(r11)', b'addi r9,r11,2388', b'li r4,2388\n\t// lwzx r3,r11,r4', b'addi r9,r11,2300\n\t// mr r7,r9\n\t// lwz r3,88(r7)')
    for way in ways:
        text = BEGIN + b'sub_1) {\n\t// lis r11,-32256\n\t// ' + way + b'\n'
        check('seen: %s' % way.decode().replace('\n\t//', ';'), [f for f, _ in users(text)] == ['sub_1'])

    found, functions, files = [], 0, sorted(os.path.join(rb.code_dir(), n) for n in os.listdir(rb.code_dir()) if n.endswith('.cpp'))
    for path in files:
        with open(path, 'rb') as inp:
            text = inp.read().replace(b'\r\n', b'\n')
        functions += text.count(BEGIN)
        found += users(text)
    print('       %d functions in %d files of %s' % (functions, len(files), rb.code_dir()))
    check('the whole game was looked through', functions > 30000)
    check('one function names KeTimeStampBundle, and once: %s' % (found,), [f for f, _ in found] == [READER])

    with open(os.path.join(rb.bflib.local_dir(), 'image.bin'), 'rb') as inp:
        image = inp.read()
    words = array.array('I', image[:len(image) & ~3])
    words.byteswap()
    check('no table of the image holds its address', VARIABLE not in words)
    print('%d failed' % failed)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
