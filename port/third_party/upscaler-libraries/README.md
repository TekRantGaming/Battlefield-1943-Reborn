# The makers' libraries of the temporal upscalers

Only their licences and their sums are here. The libraries themselves are binaries of their makers and never go into git.
They lie in `local/r2d/vendor/upscalers`, or in the folder that `BF_UPSCALER_LIBRARIES` names. `port/app/build/program_folder.py`
lays them beside `bf1943.exe` when the menu offers the upscalers (`kTemporalUpscalers` in `game_menu.cpp`, patch 0150), and
only when the sums below are right. All four are for Windows.

| File | What it is | Sum (SHA 256) |
|---|---|---|
| `amd_fidelityfx_loader_vk.dll` | AMD's FSR SDK 2.4.0, signed by AMD | `38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9` |
| `amd_fidelityfx_upscaler_vk.dll` | the same: FSR 4, 3.1 and 2.3 | `4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7` |
| `libxess.dll` | Intel's XeSS | `251659dd84a3e84de67c886a4186e01f3eca49b00641906fe38bb6b807e5d5b7` |
| `nvngx_dlss.dll` | NVIDIA's DLSS 310.9.16 | `d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e` |

Where they come from: the build folder of Battlefield 1943 Reborn 0.4.8.14, which fetched them from their makers.

The licences: `LICENSE-FSR.txt` (MIT), `LICENSE-XeSS.txt` (Intel Simplified Software License: the binary may be passed on
unchanged with these words), `LICENSE-DLSS.txt` (NVIDIA RTX SDKs License: only inside a program, with NVIDIA's name and
marks in its credits, a word to NVIDIA before a commercial release, and not in a way that brings it under an open source licence).

TekRantGaming decided on 28 December 2026 that a player's build has NVIDIA's. Intel's is left out for now (`XESS` in
`port/app/build/render_build.py`, the reason in `docs/r2d/temporal.md`). What of NVIDIA's terms is still to do stands in
`docs/r2d/temporal.md`, "The licences of the libraries". A package for servers has none of them (`scripts/r2d/make_zip.py`).
