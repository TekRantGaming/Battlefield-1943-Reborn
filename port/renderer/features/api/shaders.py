"""The SPIR-V of the graphics card's benchmark (gpu_benchmark.h).

  python -I port/renderer/features/api/shaders.py            check: the committed file is what the source gives
  python -I port/renderer/features/api/shaders.py --write    write it

The shader is NativeXRenderer's (renderer.cpp, class GpuBenchmark), so that a time means what Reborn takes it for. It is
taken from the text of Reborn 0.4.8.14 in the main checkout's local/reborn-0814 at this script's run and compiled as
features/extras/shaders.py does (its functions do the work).
"""
import argparse
import importlib.util
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]

spec = importlib.util.spec_from_file_location('extras_shaders', HERE.parent / 'extras' / 'shaders.py')
extras = importlib.util.module_from_spec(spec)
spec.loader.exec_module(extras)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--write', action='store_true', help='write the file instead of checking it')
    args = ap.parse_args()
    root = extras.copy_root()
    text = (root / extras.NXR / 'src' / 'renderer.cpp').read_text(encoding='utf-8')
    found = re.search(r'class GpuBenchmark \{.*?kSource = R"GLSL\((.*?)\)GLSL"', text, re.S)
    if not found:
        sys.exit('shaders.py: no benchmark in renderer.cpp')
    modules = [('gpu_benchmark', 'comp', found.group(1))]
    validator = extras.draw_run().glslang_validator()
    words, flags = extras.compile_all(validator, modules, ROOT / 'build' / 'r2d-api' / 'shaders')
    text = extras.spirv_inc("the graphics card's benchmark (gpu_benchmark.cpp)", 'renderer.cpp', modules, words, flags)
    path = HERE / 'gpu_benchmark_spirv.inc'
    if args.write:
        path.write_text(text + '\n', encoding='utf-8', newline='\n')
        print('gpu_benchmark_spirv.inc: written')
        return 0
    same = path.exists() and path.read_text(encoding='utf-8') == text + '\n'
    print('gpu_benchmark_spirv.inc: %s' % ('the same as the source gives' if same else 'differs (run with --write)'))
    return 0 if same else 1


if __name__ == '__main__':
    sys.exit(main())
