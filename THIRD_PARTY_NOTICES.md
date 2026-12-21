# Third-party notices

EasyMrp is GPL-3.0-only. It builds on the following open-source projects. The packaged app includes the notices that matter for redistribution under `licenses/` and `assets/fonts/`.

## vmrp and vmrp-handheld

- **vmrp** — Mythroad/冒泡 MRP emulator by the vmrp contributors, <https://github.com/vmrp/vmrp>, GPL-3.0. The supplied `vmrp-master.zip` was used as the reference for the Mythroad layer, `cfunction.ext`, the MRP tables and the original resource set. Its `wasm/dist/fs/cfunction.ext` is shipped on disk unchanged as `runtime/cfunction.ext` and is executed by the ARM runtime (rdynarmic A32 JIT; the former Unicorn fallback was removed in v2.0.4). At launch EasyMrp patches two screen-size immediates in its private in-memory copy so the guest runtime receives the selected MRP panel dimensions (the packaged file itself remains unmodified). `dsm_gm.mrp` is no longer bundled in the base resource pack.
- **vmrp-handheld** — handheld adaptation by [aweigit](https://github.com/aweigit/vmrp-handheld), commit `952ddb8a3a037a5fcef78e4c84b24fbb7022628c`, GPL-3.0. `src/bridge.c`, `src/fileLib.c`, `src/network.c`, `src/vmrp.c`, `src/utils.c`, `src/rbtree.c`, `src/memory.c`, `src/cJSON.c`, the headers, the Mythroad include tree, `arm_runtime.c`, `guest_memory.c` originate there. `src/LICENSE` is its GPL-3.0 text; the combined work is distributed under GPL-3.0-only.
- **Rust core backend:** `rust/core` is EasyMrp's C ABI adapter over the pure-Rust `rdynarmic` A32 JIT. `rust/vendor/rdynarmic/` is the Dynarmic port from `vricosti/ruzu-emu` at commit `9c0d1f4c8893a738a8b3296eb37bfe0b062eaf19`, GPL-3.0-or-later (licence text at `licenses/rdynarmic-LICENSE.txt`). `rust/vendor/rhazel/` is the Rust AArch64 assembler from `vricosti/rhazel` at commit `5d2e49e0ac5f24da800b7ca54b4bd7d520816118`, GPL-2.0-or-later (GPL-2.0 text at `licenses/rhazel-LICENSE.txt`). The Rust backend is statically linked into `bin/easy-mrp`; the former Unicorn fallback and its library/headers were removed in v2.0.4. EasyMrp's vendored changes include local path dependencies, the Linux AArch64 instruction-cache flush in rhazel, and the Thumb16 `SUB SP` decoder fix. See `rust/README.md`.
- EasyMrp modifications to that engine: an SDL2 UI and input layer with SDL→Gizlet A/B normalization and mouse filtering; a recoverable VM lifecycle (`setjmp` guard, hash-table reset, non-exiting bridge); an explicit `EASYMRP_EXT_PATH` resource path; a relative Mythroad MRP argument and CWD=data-root layout; `mr_vfs_map()` in `fileLib.c`, which maps the guest's virtual `mythroad/` prefix to the current custom data directory without on-disk aliases; a 64-bit-safe `rb_node` pointer (`uintptr_t`); a self-contained `audio.c` + `midi_synth.c` WAV/PCM/MIDI mixer replacing SDL2_mixer; Windows-portability guards. The bundled resource pack and game-launch path still run the Mythroad guest as the reference does.

## SDL2

- **SDL2 2.32.10** — zlib licence, <https://github.com/libsdl-org/SDL/releases/tag/release-2.32.10>. EasyMrp builds against SDL's public headers and dynamically links Gizlet Runtime 1's `libSDL2-2.0.so.0`. SDL2 is **not** copied into the `.gzl`. The Windows preview executable links SDL2.dll for local capture/validation and is not published. Licence: `licenses/SDL2-LICENSE.txt`.

## miniz

- **miniz 3.0.2** by Rich Geldreich and contributors, <https://github.com/richgel999/miniz>, public domain (Unlicense) / MIT. Sources `src/miniz*.c`, `src/miniz*.h` are vendored to extract and CRC-check `runtime/mythroad.zip` without a zlib/libzip runtime dependency. Licence: `licenses/miniz-LICENSE.txt`. The manifest struct field is named `crc` because miniz defines a `crc32` macro.

## Offline Pinyin lexicon

- **Unicode Character Database 18.0.0 — Unihan_Readings.txt**, © 1991–2026 Unicode, Inc., <https://www.unicode.org/Public/18.0.0/ucd/Unihan.zip>. EasyMrp derives only a compact pinyin-to-Hanzi candidate table (`src/pinyin_data.h`) from the `kMandarin` and `kHanyuPinlu` readings, restricted to GB2312 common characters. It contains no Unihan database code or documentation. The data is redistributed under the **Unicode License V3**; the notice is in `licenses/Unicode-Data-LICENSE.txt`. `scripts/make_pinyin_data.py` is the reproducible generator. The table is an offline character-level input aid (406 syllables / 6,861 Hanzi readings); it is not a phrase-prediction engine.

## Fonts

- **Gizlet Sans** from Gizlet Runtime 1 (`GizletSans-Regular.ttf`) is the runtime UI font. `assets/fonts/EasyMrpSans.ttf` (~109 KB) is a subset containing printable ASCII, symbols and the UI/sample-name characters used by EasyMrp. The full runtime font is preferred when `GIZLET_FONT_DIR` is set; the subset is the bundled fallback. Its components are Atkinson Hyperlegible Next and Noto Sans CJK SC under the SIL Open Font License 1.1, plus Phosphor Icons under MIT. Notices are in `assets/fonts/Atkinson-OFL.txt`, `Noto-OFL.txt`, `Phosphor-MIT.txt` and `NOTICE.txt`.
- The `mythroad` `.uc2` files are Gizlet/VM RP bitmap font resources shipped inside the reference vmrp runtime tree and redistributed under the vmrp GPL-3.0 runtime as system data required by `cfunction.ext`. They are not user MRP programs.

## MrpEmu resolution database

- **MrpEmu** by AloysHF and contributors, <https://github.com/AloysHF/MrpEmu>, GPL-3.0-or-later. EasyMrp embeds only a converted copy of `crates/mrpemu-core/assets/resolution_db.txt` as `src/mrp_resolution_db.h` (exact MRP byte-size + CRC32 to intended screen size, including 320×480 and 240×400 builds whose MRP headers carry no resolution). No MrpEmu emulator code is linked; EasyMrp continues to run the vmrp `cfunction.ext` runtime with its own ARM JIT and SDL front end. The combined binary is distributed under GPL-3.0-only; the GPL-3.0 licence text is in `licenses/EasyMrp-GPL-3.0.txt`.

## stb_truetype

- **stb_truetype.h v1.28** by Sean Barrett / RAD Game Tools, public domain or MIT (dual licence), <https://github.com/nothings/stb>. Unmodified vendored single header used to rasterise the UI font.

## Resource/data policy

The updated base resource archive bundled since v1.7.0 contains `dsm_gm.mrp`, all 43 files under `system/` and the `plugins/` files from the user's refreshed Mythroad resources (the current local build has 22 plugin files: `ongame.mrp` removed); these are runtime components, not user-facing game entries. No other sample MRP (`mpc.mrp`, `ydqtwo.mrp`, the Chinese-named root sample games/installers), commercial game, console ROM or BIOS is included in the `.gzl`. User `.mrp` files live under `/home/mythroad` (and its four default app folders); `.capture/mrp` placeholders used for screenshots are ignored by Git and excluded from packaging.
