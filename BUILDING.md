# Building Battlefield 1943 Reborn from source

**No game files are in this repository, and none of the game's code.** Our generator translates the game's program on your
own PC, from your own copy. You need Battlefield 1943 for Xbox 360 (Xbox Live Arcade, title ID `5841097E`): its package file
from your console's storage, the single file in `5841097E\000D0000`. Please do not share game files, and never commit
anything made from them. Git ignores the folders `local` and `build`, where all of it goes.

## What is where

| Folder | What it holds |
|---|---|
| `bf/src` | Our menus and launcher, online services, the server mode, bots, modes, fixes and hooks into the game's code. `bf/sources.txt` lists what is compiled |
| `bf/data`, `bf/fonts`, `bf/glyphs`, `bf/lang` | What lies beside the program, the fonts, the drawings of controllers, the menus' texts in six languages |
| `bf/third_party` | WeatherSphere (weather, sky and clouds), Recast and Detour, miniz, WebView2 |
| `port/generator` | Translates the game's program to C++ |
| `port/runtime`, `port/loader`, `port/platform` | What the game asked of the console: threads, memory, files, sound, controllers, windows, network |
| `port/renderer` | Our Vulkan renderer |
| `port/reborn` | The layer under `bf/src`, our newer menus, the pictures of buttons, and the pages of the server packages |
| `port/app` | The program: it joins all of these. Its build is [port/app/README.md](port/app/README.md) |
| `port/third_party` | The libraries of others, as source |
| `server` | The backend (`plasma.py`: login, server list, stats) and the dedicated server's host (`gmhost.py`), Python 3.12 |
| `tools` | The server package's scripts and the helpers used to study the game |
| `docs` | The players' guides and the technical notes |

Many comments in `port` name a page under `docs/r2d` or a task number such as T-0243. Those are working notes from the time
before the code came here, and they are not public.

## Windows

You need:

- Windows 10 or 11 (64 bit), a graphics card with a current driver (Vulkan 1.1 or newer), 4 GB of free space beside the tools, and
  the internet for the first build.
- Your own Battlefield 1943 package.
- The tools. A command prompt can install them:

```bat
winget install -e --id Git.Git
winget install -e --id Python.Python.3.12
winget install -e --id Rustlang.Rustup
winget install -e --id Microsoft.VisualStudio.2022.BuildTools --override "--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.Llvm.Clang --includeRecommended"
```

The last one is Visual Studio 2022 Build Tools with **Desktop development with C++** and **C++ Clang Compiler for
Windows**. Open a new command prompt after the tools are installed, so that it finds them.

Open a **Command Prompt** and run everything in it. Start in a folder with a short path, such as `C:\src`. `--jobs 2`
behind the compile lines of step 4 runs no more than two compilers at once, for a PC with little memory.

1. Get the code:

   ```bat
   git clone https://github.com/TekRantGaming/Battlefield-1943-Reborn.git
   cd Battlefield-1943-Reborn
   ```

2. Unpack your game:

   ```bat
   python -I tools\stfs_extract.py "<your package file>" local\game-pkg
   mkdir local\pkg
   copy local\game-pkg\default.xex local\pkg
   ```

3. Translate the game's code from your `default.xex` to C++:

   ```bat
   python -I port\generator\generate.py --take
   ```

   It must say `frozen` twice: the C++ is the one that our program was tested with.

4. Build the program:

   ```bat
   python -I port\runtime\build\runtime_build.py compile
   python -I port\reborn\build\reborn_build.py compile --variant release
   python -I port\app\build\app_build.py compile
   python -I port\app\build\app_build.py link --variant release
   ```

   The last line must say `link release: ok, no library of ReXGlue`. After a `git pull` run steps 3 and 4 again. They
   compile only what changed.

5. Start it:

   ```bat
   build\app\windows\release\bf1943.exe
   ```

   The first start asks for your package and installs the game in `game` beside the program. Your own settings are in
   `user`, beside it too. A build from source looks for the main backend at `127.0.0.1`: run your own with
   `python -I server\plasma.py` ([docs/SERVER.md](docs/SERVER.md)), or copy `bf1943.toml` from a release download next to
   `bf1943.exe` to play on the public servers.

`--variant dev` in place of `release` makes the program with the developer tools.

**The upscalers.** NVIDIA DLSS and AMD FSR 3.1 and 4 on Windows are libraries of their makers, which are not in this
repository. A build without them works, and its menu leaves them out.
[port/third_party/upscaler-libraries/README.md](port/third_party/upscaler-libraries/README.md) says where they go.

## Linux

[port/app/README.md](port/app/README.md), "For Linux", has the steps. The program is built with clang 20 and starts on every
Linux with glibc 2.35 or newer. Windows can make the generated code and WeatherSphere's library for it.

## macOS

0.4.9 has no build for macOS. The one for Apple silicon belongs to the old base: it is at the tag `v0.4.8.14`.

## Checks

```bat
python -I port\reborn\tests\run_tests.py
python tools\lang_tool.py check
```

The first runs the tests of the layer after step 4. The second says whether every text of the menus has its translations.

## The code up to 0.4.8.14

It stood on the ReXGlue SDK and was drawn by NativeXRenderer. Both are at the tag `v0.4.8.14`, with their
own BUILDING page.
