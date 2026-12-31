# The host of Reborn's layer (task T-0166)

`bf::reborn::create_host` on our loader (T-0099), kernel state (T-0165) and platform groups, the imports of the
title bound to the groups' native answers, our renderer (`docs/app-render.md`), and the link of Reborn 0.4.8.14 into
one program with no library of ReXGlue or NativeXRenderer. docs/app.md has what it does, docs/r2d/layer.md what
Reborn needed and what was checked. The first build on a PC needs parts of Reborn and of your game: "Build it from
source" in the [readme](../../README.md#build-it-from-source) makes them.

```
python -I port/runtime/build/runtime_build.py compile
python -I port/reborn/build/reborn_build.py compile --variant release
python -I port/app/build/app_build.py compile
python -I port/app/build/app_build.py test
python -I port/app/build/app_build.py link --variant release
```

`link` leaves the whole program in `build/app/<os>/<variant>/`: `bf1943.exe`, the libraries it needs and Reborn's
data files. `app_build.py folder` fills the data again without a link. To run it on a test seat of its own:

```
python -I scripts/r2d/game_test.py --menu --name NAME --seconds 75 --shots 45,65 --build <folder>
python -I scripts/r2d/game_test.py --name NAME --map wake --seconds 200 --shots 90,120 --build <folder>
```

A match needs the variant `dev`: Reborn joins by itself (`BF_AUTO_JOIN`) only with its developers' tools. The program
translates the shaders itself (docs/app-render.md, "The shaders and the pipelines").

## One file for a player

- **Windows:** `python -I scripts/r2d/make_zip.py build/app/windows/release --name NAME --out FOLDER --game <the installed game>`
- **Linux and the Steam Deck:** an AppImage, made on Linux (WSL is enough) from the folder that `link --variant release` leaves there:

```
python3 -I scripts/r2d/make_appimage.py build/app/linux/release --runtime runtime-x86_64 --out FOLDER --game <the installed game>
```

`runtime-x86_64` is a file of the AppImage project (the script's first lines say where it is), and any AppImage has one too. Both
scripts stop when a file of the game would go in, and when the program would not start on another PC. Keep the built folder as long
as the file is in use: the names for a crash report are only there. `scripts/r2d/test_appimage.py` tries the start script.

## The package for people who run servers

- **Windows:** `python -I scripts/r2d/make_server_zip.py build/app/windows/release --name NAME --out FOLDER --game <the installed game>`
- **Linux:** the same with `python3` and `build/app/linux/release`, on Linux or in WSL, makes a `.tar.gz`. With the name
  `BF1943-Reborn-Server-0.4.8.14-linux` Reborn's recipe for a Docker image (`tools/docker/build_image.sh`) takes it as it is

Both hold the program without what only a player needs, and Reborn's server manager with our patch: a new server is for the own
network, and the package looks for no updates. `scripts/r2d/try_server_zip.py` and `scripts/r2d/try_linux_package.py` try the
finished file as an owner would, with the game. `scripts/r2d/test_server_package.py` needs neither game nor seat: it tries the
packer for Linux with a made up program, and the manager in the package.

Output goes to `build/app/<os>/`, which is ignored. Nothing here starts the game.

## For Linux

Built in WSL's Ubuntu 24.04 with Python 3.12, `clang-20`, `lld-20` and binutils, and for SDL 3 with the headers of X11,
Wayland, ALSA, PulseAudio, PipeWire, D-Bus and udev (`port/reborn/build/sdl_build.py` names what is missing). First on
Windows, once for each version of Reborn, WeatherSphere's core (port/reborn/README.md). Then in the checkout on Linux:

```
export BF_LOCAL=<the main checkout's local> HOME="$PWD/build/linux-home" TMPDIR="$PWD/build/linux-tmp"
export BF_RUNTIME_LLVM_NM=nm BF_RUNTIME_LLVM_OBJDUMP=objdump BF_RUNTIME_LLVM_OBJCOPY=objcopy    # without LLVM's own tools
mkdir -p "$HOME" "$TMPDIR"; prlimit --pid $$ --core=1:1
python3 -I port/runtime/build/runtime_build.py compile --jobs 3
python3 -I port/reborn/build/reborn_build.py compile --variant release --jobs 3
python3 -I port/app/build/app_build.py compile --jobs 3
python3 -I port/app/build/app_build.py link --variant release
```

An hour for everything with three compilers, and two minutes for the link. `build/app/linux/release/` then holds `bf1943`,
`libSDL3.so.0`, `libbf1943_ffmpeg.so` and the data files. The program carries its debug information, which gives a crash
report its names: keep the folder, and strip the copy that players get.

The program starts on glibc 2.35 and newer: Ubuntu 22.04, Debian 12, openSUSE Leap 15.6, Fedora 36, SteamOS 3.5 and what
came after them, not on RHEL 9 and its kin (2.34). The C++ library is inside the program, X11 and Wayland are opened by SDL
when it runs, and the newer names of the C library are answered by `port/reborn/src/older_glibc.cpp`. The link stops when
the program or a library beside it asks for more than that (`linux_problem` in `build/app_build.py`).

On Linux the program gives freed memory back to the system by itself (`src/give_back.cpp`): when a loading screen ends, and in
the menu 15 seconds after the start's pipelines are made. The log has a line that begins with "memory:" for each time, and
`BF_GIVE_BACK=0` turns it off. glibc keeps such memory otherwise, up to 850 MB after a first start.

A test of our server on Linux, with a player on Windows or beside the original: `scripts/r2d/linux_server.py`.
