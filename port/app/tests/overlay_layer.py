"""An overlay for one run alone (overlay_layer.cpp).

  python -I overlay_layer.py <folder>    builds the layer there, with the file by which Vulkan's loader finds it

A run gets it with VK_ADD_IMPLICIT_LAYER_PATH=<folder> in its environment and does what BF_OVERLAY says. Nothing is
written into the registry, so no other program of this PC meets it. The loader of a driver from 2025 on is needed.
"""
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(PORT, 'runtime', 'build'))
import runtime_build as rb  # noqa: E402


def main():
    folder = os.path.abspath(sys.argv[1])
    os.makedirs(folder, exist_ok=True)
    windows = os.name == 'nt'
    library = 'bf_overlay.dll' if windows else 'libbf_overlay.so'
    subprocess.run([rb.tool('clang++'), '-std=c++20', '-O1', '-Wall', '-Werror', '-shared',
                    '-I' + os.path.join(PORT, 'third_party', 'Vulkan-Headers', 'include'),
                    os.path.join(HERE, 'overlay_layer.cpp'), '-o', os.path.join(folder, library)] +
                   (['-Wno-dll-attribute-on-redeclaration'] if windows else ['-fPIC']), check=True)
    with open(os.path.join(folder, 'bf_overlay.json'), 'w', encoding='ascii') as out:
        json.dump({'file_format_version': '1.2.0',
                   'layer': {'name': 'VK_LAYER_BF_overlay', 'type': 'GLOBAL', 'library_path': '.\\' + library if windows
                             else './' + library, 'api_version': '1.3.0', 'implementation_version': '1',
                             'description': 'An overlay of a test',
                             'functions': {'vkNegotiateLoaderLayerInterfaceVersion':
                                           'vkNegotiateLoaderLayerInterfaceVersion'},
                             'disable_environment': {'BF_OVERLAY_OFF': '1'}}}, out, indent=2)
    print(folder)


if __name__ == '__main__':
    main()
