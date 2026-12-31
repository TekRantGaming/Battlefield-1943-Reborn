"""Build the programs that run the reference's own code beside ours (docs/renderer-shaders.md), outside its copy:
bf_shader_setup makes a prepared set with the translator of the SDK of Reborn 0.4.8.14, bf_both_translators compares that
translator with ours (setup/both_translators.cpp), and bf_compare_pipelines compares our conversion of the stored
pipelines with DiligentCore's (test/compare_stored_pipeline.cc).

  python -I port/renderer/shaders/setup/build_setup.py [--copy <local/reborn-0814>] [--out <folder>] [--only <program>]

The copy is only read: the SDK's headers, and the static libraries its own build of the game made (rexgpu-xenos-spirv
and rexgpu-xenos-base with the translator and the analysis, rexxenos, glslang's SPIR-V builder, xxHash) and rexbase.dll,
and one source file of DiligentCore. The programs go to <folder> (default: build/shader_setup of this tree) with the
DLLs they need beside them, so they run from anywhere. It prints their paths.

Windows with Visual Studio's clang, as the copy itself is built. Only these programs of ours have code of ReXGlue or
DiligentCore in them. They are tests, no part of the game.
"""
import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SHADERS = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(SHADERS, '..', '..', '..'))


def default_copy():
    for root in (ROOT, os.path.dirname(os.path.dirname(ROOT))):
        copy = os.path.join(root, 'local', 'reborn-0814')
        if os.path.exists(os.path.join(copy, 'sdk', 'src-bf')):
            return copy
    return os.path.join(ROOT, 'local', 'reborn-0814')


def sdk_flags(copy):
    """The flags and folders the copy's build gives a file that includes the translator (its build.ninja)."""
    sdk = os.path.join(copy, 'sdk', 'src-bf')
    build = os.path.join(copy, 'bf', 'out', 'build', 'bf-dev')
    third = os.path.join(sdk, 'thirdparty')
    flags = ['-O2', '-DNDEBUG', '-std=c++23', '-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt', '-msse4.1',
             '-fno-char8_t', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN', '-DREXGLUE_ENABLE_PERF_COUNTERS',
             '-DREX_PHYSICAL_OFFSET_IN_CODE=0', '-DREX_GPU_XENOS_STATIC', '-D_CRT_SECURE_NO_WARNINGS', '-w']
    for folder in (os.path.join(sdk, 'src'), os.path.join(build, 'rexglue-sdk', 'include'),
                   os.path.join(third, 'renderdoc'), sdk, os.path.join(sdk, 'include'), os.path.join(third, 'imgui'),
                   os.path.join(third, 'simde'), os.path.join(third, 'xxHash'), os.path.join(third, 'glslang'),
                   os.path.join(build, 'include'), os.path.join(third, 'Vulkan-Headers', 'include')):
        flags.append('-I' + folder)
    return flags


def sdk_libraries(copy):
    libs = os.path.join(copy, 'bf', 'out', 'build', 'bf-dev', 'rexglue-out', 'win-amd64')
    names = ['rexgpu-xenos-spirvrd', 'rexgpu-xenos-baserd', 'rexxenosrd', 'SPIRVrd', 'glslangrd', 'rexbaserd',
             'spdlogrd', 'xxhashrd']
    return [os.path.join(libs, n + '.lib') for n in names]


def compile_and_link(out, name, sources, flags, libraries=()):
    """Compile and link with the reference's compiler. Returns the program's path, or None."""
    sys.path.insert(0, os.path.join(ROOT, 'scripts', 'ci'))
    import check_cpp
    cxx, why = check_cpp.find_msvc_clang()
    if not cxx:
        print(why)
        return None
    os.makedirs(out, exist_ok=True)
    objects = []
    for source in sources:
        obj = os.path.join(out, name + '_' + os.path.splitext(os.path.basename(source))[0] + '.obj')
        if subprocess.run([cxx] + list(flags) + ['-c', '-x', 'c++', source, '-o', obj]).returncode:
            return None
        objects.append(obj)
    exe = os.path.join(out, name + '.exe')
    return None if subprocess.run([cxx] + objects + ['-o', exe, '-fuse-ld=lld'] + list(libraries)).returncode else exe


def diligent_flags(copy):
    """The flags and folders the copy's build gives DiligentCore's Vulkan files (its build.ninja)."""
    core = os.path.join(copy, 'bf', 'third_party', 'native-x-renderer', 'thirdparty', 'diligent-core')
    third = os.path.join(copy, 'sdk', 'src-bf', 'thirdparty')
    flags = ['-O2', '-DNDEBUG', '-std=c++20', '-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt', '-DNOMINMAX', '-w',
             '-DD3D11_SUPPORTED=0', '-DD3D12_SUPPORTED=0', '-DGLES_SUPPORTED=0', '-DGL_SUPPORTED=0', '-DMETAL_SUPPORTED=0',
             '-DWEBGPU_SUPPORTED=0', '-DVULKAN_SUPPORTED=1', '-DDILIGENT_NO_GLSLANG=1', '-DDILIGENT_NO_HLSL=1',
             '-DDILIGENT_SPIRV_CROSS_NAMESPACE=diligent_spirv_cross', '-DDILIGENT_USE_VOLK=1', '-DPLATFORM_WIN32=1',
             '-DVK_USE_PLATFORM_WIN32_KHR=1', '-D__forceinline=inline']
    for folder in ('Graphics/GraphicsEngineVulkan/include', 'Common/interface', 'Platforms/Win32/interface',
                   'Platforms/Basic/interface', 'Primitives/interface', 'Platforms/interface',
                   'Graphics/GraphicsEngineNextGenBase/include', 'Graphics/GraphicsAccessories/interface',
                   'Graphics/GraphicsEngine/interface', 'Graphics/GraphicsEngine/include', 'Graphics/ShaderTools/include',
                   'ThirdParty/DirectXShaderCompiler', 'ThirdParty/volk', 'Graphics/GraphicsEngineVulkan/interface'):
        flags.append('-I' + os.path.join(core, *folder.split('/')))
    return flags + ['-I' + os.path.join(third, 'Vulkan-Headers', 'include'), '-I' + os.path.join(third, 'xxHash')]


def compare_pipelines(copy, out):
    core = os.path.join(copy, 'bf', 'third_party', 'native-x-renderer', 'thirdparty', 'diligent-core')
    theirs = os.path.join(core, 'Graphics', 'GraphicsEngineVulkan', 'src', 'VulkanTypeConversions.cpp')
    ours = [os.path.join(SHADERS, n) for n in ('storage_reader.cpp', 'stored_pipeline.cpp')]
    return compile_and_link(out, 'bf_compare_pipelines',
                            [os.path.join(SHADERS, 'test', 'compare_stored_pipeline.cc'), theirs] + ours,
                            diligent_flags(copy))


def build(copy, out, name, sources, extra=()):
    """Compile and link a program of ours with the SDK's translator. Returns its path, or None."""
    libraries = sdk_libraries(copy)
    missing = [p for p in libraries if not os.path.exists(p)]
    if missing:
        print('the copy is not built: ' + missing[0] + ' is missing')
        return None
    # Strings go between this program and rexbase.dll, which has its own new and delete.
    sources = list(sources) + [os.path.join(copy, 'sdk', 'src-bf', 'cmake', 'rexglue_host_alloc_stub.cpp')]
    exe = compile_and_link(out, name, sources, sdk_flags(copy) + list(extra), libraries)
    if not exe:
        return None
    bin_dir = os.path.dirname(libraries[0])
    for dll in ('rexbaserd.dll',):
        shutil.copy2(os.path.join(bin_dir, dll), os.path.join(out, dll))
    return exe


# The main file of each program, and whether our own translator is in it.
PROGRAMS = {'bf_shader_setup': ('setup/shader_setup.cpp', False),
            'bf_both_translators': ('setup/both_translators.cpp', True)}


def sources_of(name):
    main_file, ours = PROGRAMS[name]
    names = [main_file, 'prepared_set.cpp', 'storage_reader.cpp', 'shader_list.cpp']
    if ours:
        folder = os.path.join(SHADERS, 'translate')
        names += ['translate/' + n for n in sorted(os.listdir(folder)) if n.endswith('.cpp')]
    return [os.path.join(SHADERS, *n.split('/')) for n in names]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--copy', default=default_copy())
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'shader_setup'))
    names = sorted(PROGRAMS) + ['bf_compare_pipelines']
    ap.add_argument('--only', choices=names)
    args = ap.parse_args()
    copy, out = os.path.abspath(args.copy), os.path.abspath(args.out)
    for name in [args.only] if args.only else names:
        exe = build(copy, out, name, sources_of(name)) if name in PROGRAMS else compare_pipelines(copy, out)
        if not exe:
            return 1
        print(exe)
    return 0


if __name__ == '__main__':
    sys.exit(main())
