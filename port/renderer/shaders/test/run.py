"""Build and run the host tests of the shaders, without the game.

  python -I port/renderer/shaders/test/run.py [--set <prepared set>] [--storage <storage or folder>]
                                              [--files <storage of every shader in the game's files>] [--validator <spirv-val>]

test_prepared_set: the set's file and the modifications. Needs nothing.
test_shader_store: the store on disk, its checks and repairs, the stored pipelines, the driver's cache and the pipelines
the driver refused. Needs xxhash.h.
test_shader_maker: shaders made in the program when they are asked for, and the list of the setup tools, with two made
up shaders. Needs xxhash.h.
test_zero_sign: which products may lose the sign of their zero, on programs made at random, and counted over the shaders of
the storage and of the game's files. The storage's modules in that form (ZeroProducts::kNative) go through the validator.
compare_translator: our translator against the SDK's: every translation of a set made with the SDK's translator, and the
analysis of every shader, word for word. Then each translation in the game's own format, which may differ from the SDK's
in the places of eight system constants alone. Needs the set and the storage its microcode came from (reference.py merge,
and reference.py setup --tool sdk).
test_short_ways: the translator's shorter ways of the gamma and of a texel offset against the SDK's, in every translation
of the storage. Its first part needs no storage.
test_tile_index: the read that asks which tile of the burnt marks a square of the ground has: what is found in programs
made there and in the storage's, the numbers for every rounding a card may have, and that no other shader changes.
test_matched: the pixel shaders that know their textures, for every pixel shader in the game's own format, and for the
snow and the grass made of them, and for the shaders as the game has them, which test_zero_sign wrote. Needs the set.
compare_variants: our motion, snow and tint shaders against NativeXRenderer's own, for every translation in the game's own
format. Its reference is spirv_patch.cpp of the private copy of Reborn 0.4.8.14, compiled into the test only. With a
validator (spirv-val of the Khronos SPIRV-Tools), these modules and the translations are checked with it too, by the rules
for a device with no scalar block layout.
compare_stored_pipeline: our conversion of the stored pipelines against DiligentCore's, and both_translators: our
translator and the SDK's in one program, each shader in forms drawn at random. Both are built beside the private copy
with its compiler (setup/build_setup.py), so on Windows only.

What a test lacks is said, and the test is left out. Exit code 0 when all that ran passed.
"""
import argparse
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
SHADERS = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(SHADERS, 'setup'))
import our_build  # noqa: E402

OUT = our_build.OUT


def sources(*names):
    return [os.path.join(SHADERS, *n.split('/')) for n in names]


def validate(validator, folder):
    files = sorted(os.path.join(folder, n) for n in os.listdir(folder) if n.endswith('.spv'))

    def one(path):
        r = subprocess.run([validator, '--target-env', 'vulkan1.2', path], capture_output=True, text=True)
        return path, r.returncode, (r.stdout + r.stderr).strip()

    with ThreadPoolExecutor(6) as pool:
        results = list(pool.map(one, files))
    failed = [r for r in results if r[1]]
    for path, _code, said in failed[:5]:
        print(f'{os.path.basename(path)}: {said.splitlines()[0] if said else "refused"}')
    print(f'{len(files) - len(failed)} of {len(files)} modules pass spirv-val')
    return not failed and bool(files)


def ran_into(folder, exe, *arguments):
    """ran() for a program that puts its modules into the empty `folder`. What the run before made is beside it meanwhile
    (<folder>.before): a file that would come out the same is moved back and not written again (module_folder.h)."""
    before = folder + '.before'
    shutil.rmtree(before, ignore_errors=True)
    try:
        os.rename(folder, before)
    except OSError:  # the first run, or somebody has a file of it open: all of it is written
        shutil.rmtree(folder, ignore_errors=True)
    good = ran(exe, *arguments)
    shutil.rmtree(before, ignore_errors=True)
    return good


def ran(exe, *arguments):
    return bool(exe) and subprocess.run([exe] + [str(a) for a in arguments]).returncode == 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    platform = os.path.join(our_build.main_root(), 'local', 'r2d', 'platform')
    ap.add_argument('--set', default=os.path.join(platform, 'set-sdk-25.bfps'))
    ap.add_argument('--storage', default=os.path.join(platform, 'all.pipelines'))
    ap.add_argument('--files', default=os.path.join(platform, 'files-wild.pipelines'))
    ap.add_argument('--validator', default=os.path.join(platform, 'spirv-tools-build', 'tools', 'spirv-val.exe') if os.name == 'nt'
                    else shutil.which('spirv-val') or '')
    args = ap.parse_args()
    if not os.path.exists(args.validator):
        print('note: no spirv-val; no shader is validated')
    results = []

    def done(name, good):
        results.append((name, good))
        print(f'{name}: {"passed" if good else "FAILED"}\n', flush=True)

    exe = our_build.build('test_prepared_set', sources('test/test_prepared_set.cpp', 'prepared_set.cpp',
                                                       'modification.cpp'))
    done('test_prepared_set', ran(exe, os.path.join(OUT, 'scratch')))

    if our_build.xxhash():
        exe = our_build.build('test_shader_store', sources('test/test_shader_store.cpp', 'storage_reader.cpp',
                                                           'shader_store.cpp', 'stored_pipeline.cpp',
                                                           'driver_cache.cpp', 'matched_list.cpp'))
        folder = os.path.join(OUT, 'scratch_store')
        shutil.rmtree(folder, ignore_errors=True)
        done('test_shader_store', ran(exe, folder))
        exe = our_build.build('test_shader_maker', our_build.maker() + sources('test/test_shader_maker.cpp'))
        done('test_shader_maker', ran(exe, os.path.join(OUT, 'scratch_maker')))
    else:
        print('note: no xxhash.h; the shader maker is not tested')

    exe = our_build.build('test_zero_sign', our_build.translator() + sources(
        'test/test_zero_sign.cpp', 'prepared_set.cpp', 'storage_reader.cpp', 'modification.cpp'))
    folder = os.path.join(OUT, 'native')
    storages = [s for s in (args.storage, args.files) if os.path.exists(s)]
    done('test_zero_sign', ran_into(folder, exe, '--out', folder, *storages))
    if os.path.exists(folder) and os.path.exists(args.validator):
        done('spirv-val of the shaders with native products', validate(args.validator, folder))
    if len(storages) < 2:
        print('note: no storage or no files.pipelines; the signs of zero are not counted over all of the game\'s shaders')

    exe = our_build.build('test_short_ways', our_build.translator() + sources(
        'test/test_short_ways.cpp', 'storage_reader.cpp', 'modification.cpp'))
    done('test_short_ways', ran(exe, *storages[:1]))
    exe = our_build.build('test_tile_index', our_build.translator() + sources(
        'test/test_tile_index.cpp', 'storage_reader.cpp', 'modification.cpp'))
    done('test_tile_index', ran(exe, *storages))

    ours = os.path.join(OUT, 'ours.bfps')
    if os.path.exists(ours):
        os.remove(ours)
    if os.path.exists(args.set) and os.path.exists(args.storage):
        exe = our_build.build('compare_translator', our_build.translator() + sources(
            'test/compare_translator.cpp', 'prepared_set.cpp', 'storage_reader.cpp'))
        done('compare_translator', ran(exe, args.set, args.storage, '--ours', ours))
    else:
        print('note: no prepared set or no storage; our translator is not compared with the SDK\'s')

    if os.path.exists(args.set):
        exe = our_build.build('test_matched', sources('test/test_matched.cpp', 'prepared_set.cpp', 'matched.cpp',
                                                      'variants.cpp'))
        folder = os.path.join(OUT, 'matched')
        native = os.path.join(OUT, 'native')  # test_zero_sign's
        as_game = [native] if os.path.exists(native) else []
        done('test_matched', ran_into(folder, exe, ours if os.path.exists(ours) else args.set, folder, *as_game))
        if os.path.exists(args.validator):
            done('spirv-val of the matched shaders', validate(args.validator, folder))

    patch = os.path.join(our_build.main_root(), 'local', 'reborn-0814', 'bf', 'third_party', 'native-x-renderer', 'src',
                         'spirv_patch.cpp')
    if os.path.exists(patch) and os.path.exists(ours):
        exe = our_build.build('compare_variants', [(patch, ['-w'])] + sources('test/compare_variants.cpp',
                                                                              'prepared_set.cpp', 'variants.cpp'))
        folder = os.path.join(OUT, 'variants')
        done('compare_variants', ran_into(folder, exe, ours, folder))
        if os.path.exists(args.validator):
            done('spirv-val of the shaders', validate(args.validator, folder))
    else:
        print('note: no copy of Reborn 0.4.8.14 or no prepared set; our variants are not compared with NativeXRenderer\'s')

    # The programs beside the private copy.
    if os.name == 'nt' and os.path.exists(patch) and os.path.exists(args.storage):
        tool = [sys.executable, '-I', os.path.join(SHADERS, 'reference.py')]
        done('compare_stored_pipeline', subprocess.run(tool + ['pipelines', '--build', args.storage]).returncode == 0)
        config = os.path.join(OUT, 'config-both.txt')
        subprocess.run(tool + ['config', '--scale', '2.5', '--out', config], check=True)
        done('both_translators', subprocess.run(tool + ['both', '--build', '--config', config, '--forms', '4', '--out',
                                                        os.path.join(OUT, 'both.tsv'), args.storage]).returncode == 0)
    else:
        print('note: no copy of Reborn 0.4.8.14, no storage or not Windows; nothing is compared beside the copy')
    good = all(g for _name, g in results)
    print('all passed' if good else 'FAILED: ' + ', '.join(n for n, g in results if not g))
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main())
