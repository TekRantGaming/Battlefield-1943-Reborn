# System requirements

What Battlefield 1943 Reborn needs, from what its programs ask of a PC (measured 15 November 2026). Only one PC
was used for the measurements (an AMD Ryzen 7 7800X3D with an NVIDIA RTX 4070 Ti); weaker processors were imitated by
holding the game to two or four of its cores. You also need your own copy of the Xbox 360 game's files.

> Measured with versions up to 0.4.8.14. Version 0.4.9 has a new base: it needs about half the memory and makes more frames, so
> these numbers are on the safe side for it. The part about macOS is about the old base.

## Processor

- **64-bit with SSE4.2 and POPCNT (x86-64-v2):** an Intel Core i3, i5 or i7 from 2008 on (Nehalem and newer), or an
  AMD processor from 2011 on (FX, Ryzen and newer). Most Intel Pentium, Celeron and Atom models of the last decade
  have it too.
- **AVX is not needed.** The game uses AVX only where it first checks that the processor has it.
- **Older processors (Intel Core 2, AMD Phenom II and Athlon II)** cannot run it: from version 0.4.7 the game says so
  when it starts, instead of closing without a word.
- **Cores:** the game plays on two cores (on two cores of a fast processor: 90 FPS held with a 90 FPS limit, about 200
  FPS without one). Four or more are better: the renderer then uses a thread of its own for the graphics driver.

## Graphics

- **Vulkan.** The one feature the renderer requires is independent blending, which every desktop graphics card with
  Vulkan has; everything else it uses is optional.
- **Graphics memory:** about 1 GB at the Potato and Low presets (the game drawn at 1600x900 for a 3200x1800 screen),
  about 1.5 to 1.7 GB with every setting up at 3200x1800.
- **Presets:** Potato and Low turn off ambient occlusion, global illumination and shadows, and draw fewer pixels
  (AMD FSR 1 brings the picture up to the screen's size).

## Memory

- About 3 GB in use during a match (2.9 GB working set; 4.5 GB committed, most of it the Xbox 360 game's own memory).
  **8 GB** of system memory is the sensible minimum. Memory stays flat over a long match (21 minutes measured).

## Operating system

- **Windows 10 (version 1607 or newer) or Windows 11, 64-bit.** The Visual C++ runtime the game needs comes with it
  (from version 0.4.7); nothing else to install.
- **Linux, 64-bit, glibc 2.35 or newer** (Ubuntu 22.04, Linux Mint 21, Pop!_OS 22.04, Zorin 17, Debian 12, Fedora,
  Arch, SteamOS and newer), from version 0.4.7: the AppImage asks for no newer glibc
  than that. Versions up to 0.4.6 need glibc 2.38
  (Ubuntu 24.04 and newer).

## macOS

Measured on one Mac (an M4 Max, macOS 26.7, 28 November 2026; a 240 Hz 5120x1440 display).

- **Apple silicon (M1 or newer), macOS 14.4 or newer.** The game is built for arm64 only; Intel Macs cannot run it.
  14.4 is the first macOS with the wait the frame limiter uses (`os_sync_wait_on_address`).
- **Graphics:** the Mac's own GPU, through Metal: the Vulkan loader and MoltenVK come with the game. MSAA is not offered
  (Apple's shader compiler runs out of memory on the game's largest shaders compiled for it); Apple MetalFX upscaling is.
- **Memory:** about 2.7 GB in use by the game during a match (resident; Wake Island, 16 bots), flat over 30 minutes
  (2.68 GB at 2 minutes, 2.71 GB at 30). **8 GB** of memory is the sensible minimum, as on a PC.
- **Frame rate:** the M4 Max held 120 FPS on all four maps with 16 bots (the highest a window or borderless fullscreen
  on that display reached: macOS shows each frame at one of the display's refreshes), no frame over 25 ms in 30
  minutes.

## Servers

For one dedicated server from the server package (TekRantGaming, 18 Dec 2026). No graphics card or screen is needed.

| | Minimum | Recommended |
| :--- | :--- | :--- |
| **Runs** | A Classic server, 24 players, no bots | A Reborn Operations server, 32 players, with bots |
| **System** | Windows 10, 11 or Windows Server, 64 bit, or 64 bit Linux with glibc 2.35 or newer | the same |
| **Processor** | 4 cores, 64 bit | 6 cores or more, 64 bit |
| **Memory** | 2 GB | 4 GB |
| **Upload** | 3 Mbit/s | 5 Mbit/s |
| **Network** | UDP ports you can open (18300 for the first server, 18301 for the next, and so on) | the same |

- **Processor:** a server's own tick is light (12% of one core of the 7800X3D at 24 players, 34 to 48% at 64 with
  bots on Guadalcanal: [SERVER-SIZES.md](SERVER-SIZES.md)), but on a 4 vCPU VPS servers full of bots ran badly, so the
  minimum is 4 cores and the recommendation 6 or more. Bots cost about what players do.
- **Memory:** 350 to 360 MB a server on Linux ([LINUX-SERVER.md](LINUX-SERVER.md)); plan on about 0.7 GB for each
  server beside the system's own.
- **Upload:** about 11 kB/s a player at 20 updates a second, so 64 players need about 6 Mbit/s and 32 about 3.
  `"update_rate": 10` in `server.json` halves it ([SERVER.md](SERVER.md)).
- More players, more bots and more servers on one PC all need more of each.

## Not tested

Weaker or older graphics cards, AMD and Intel graphics, Windows on ARM, Intel processors with performance and
efficiency cores, and Macs other than an M4 Max (an M1 with 8 GB above all) have not been measured; what is above follows from the programs themselves and the one PC.
