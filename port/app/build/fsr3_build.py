"""AMD FSR 3.1's upscaler for Linux, out of AMD's source (port/third_party/fidelityfx-fsr3-vk). On Windows the program takes
AMD's own library.

objects(): the objects for the program's link, built when something of them changed.
"""
import concurrent.futures
import hashlib
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(os.path.dirname(HERE))
SOURCE = os.path.join(PORT, 'third_party', 'fidelityfx-fsr3-vk')
sys.path[:0] = [os.path.join(PORT, 'runtime', 'build'), os.path.join(PORT, 'reborn', 'build'),
                os.path.join(PORT, 'renderer', 'shaders'), SOURCE]
import glslang_build  # noqa: E402
import reborn_build  # noqa: E402
import runtime_build  # noqa: E402
import shaders  # noqa: E402

SDK = os.path.join(SOURCE, 'sdk')
SOURCES = ['src/components/fsr3upscaler/ffx_fsr3upscaler.cpp', 'src/backends/vk/ffx_vk.cpp',
           'src/backends/shared/ffx_shader_blobs.cpp', 'src/backends/shared/blob_accessors/ffx_fsr3upscaler_shaderblobs.cpp',
           'src/shared/ffx_assert.cpp', 'src/shared/ffx_breadcrumbs_list.cpp', 'src/shared/ffx_message.cpp',
           'src/shared/ffx_object_management.cpp']
# Names in a context take twice as much on Linux, where a letter of wchar_t has four bytes.
DEFINES = ['-DFFX_GCC', '-DFFX_SDK_DEFAULT_CONTEXT_SIZE=262144']


def flags():
    """What a file needs that includes AMD's headers."""
    return DEFINES + ['-isystem', os.path.join(SDK, 'include')]


def made_shaders(folder):
    """The headers with the shaders, made again when a file of theirs or glslang changed."""
    glslang = glslang_build.validator()
    seen = hashlib.sha256()
    for path in shaders.inputs() + [glslang]:
        with open(path, 'rb') as inp:
            seen.update(inp.read())
    out, stamp = os.path.join(folder, 'shaders'), os.path.join(folder, 'shaders', 'made_of.txt')
    old = ''
    if os.path.isfile(stamp):
        with open(stamp, encoding='utf-8') as inp:
            old = inp.read()
    if old != seen.hexdigest():
        shaders.make(glslang, out, 2)
        with open(stamp, 'w', encoding='utf-8') as f:
            f.write(seen.hexdigest())
    return out


def objects():
    folder = os.path.join(reborn_build.OUT, 'libraries', 'fsr3')
    os.makedirs(folder, exist_ok=True)
    with runtime_build.alone(folder):
        includes = [made_shaders(folder), os.path.join(SDK, 'include', 'FidelityFX', 'host')]
        includes += [os.path.join(SDK, 'src', *part.split('/')) for part in
                     ('shared', 'components', 'backends/shared', 'backends/shared/blob_accessors')]
        command = [runtime_build.tool('clang++'), '-O2', '-DNDEBUG', '-std=gnu++20', '-w', '-DFFX_FSR3UPSCALER',
                   '-DVK_NO_PROTOTYPES'] + flags()
        command += ['-isystem', os.path.join(reborn_build.THIRD, 'Vulkan-Headers', 'include')]
        for include in includes:
            command += ['-I' + include]
        command += ['-include', os.path.join(SOURCE, 'bf_compat.h')]
        command += ['-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt'] if runtime_build.WINDOWS else ['-fPIC']

        def one(name):
            source = os.path.join(SDK, *name.split('/'))
            return reborn_build.library_object(command, source, os.path.join(folder, os.path.basename(name) + '.o'))

        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            return list(pool.map(one, SOURCES))


if __name__ == '__main__':
    print('\n'.join(objects()))
