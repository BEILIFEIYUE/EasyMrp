# Assets and provenance

## Listing art and screenshots

All Store art is original to EasyMrp and generated from the project's own UI and source art. Nothing was sourced from a commercial game or ROM.

| File | Origin | Licence |
| --- | --- | --- |
| `store/icon.png` | Composition rendered by `scripts/make_art.py`; v1.3.0 carries the EasyMrp wordmark below the emblem, and v1.8.0 redraws that graphic as the supplied Mythroad speech-bubble **m** mark (blue glossy oval, white m, orange swoosh/arrow, lower-right tail) on an icy tile; wordmark unchanged | GPL-3.0-only |
| `store/cover.jpg` | Original key art rendered by `scripts/make_art.py` (title “EasyMrp”) | GPL-3.0-only |
| `assets/icon-reference.png` | User-supplied 40×40 Mythroad logo reference used only to redraw the icon graphic; the icon itself is newly drawn at 2× and does not embed this small bitmap | user-supplied reference |
| `store/screenshot-1-library.png` … `screenshot-5-home.png` | Five listed real 1024×768 captures of the v0.2.4 Windows preview build (`scripts/capture_screenshots.py`): 24 px-minimum UI, tabbed library (全部/收藏页/历史 with L2/R2), one-line hints, sequence numbers and scrollbar, three-item program menu | GPL-3.0-only |
| `store/screenshot-6-picker.png` | Extra mapping-target capture from the same build; not among the five listed Store screenshots | GPL-3.0-only |
| `store/screenshot-7-program-menu.png` | Extra program-action-menu capture (1024×768) from the same build; replaces the removed directory-picker screenshot and is not among the five listed Store screenshots | GPL-3.0-only |
| `store/screenshot-8-text-input.png` | Listed sixth Store screenshot: real 1024×768 Chinese preview capture of the v0.2.4 MRP text editor with `zhong` pinyin candidates and selected `种`; uses the full Gizlet runtime font via `GIZLET_FONT_DIR` for candidate glyphs | GPL-3.0-only |
| `assets/fonts/EasyMrpSans.ttf` | Subset of Gizlet Runtime 1's GizletSans-Regular, built with `scripts/subset_font.py` | SIL OFL 1.1 / MIT components, notices alongside |

The v0.2.4 library capture shows five staged filenames (2048, 像素时钟, 电子书, 贪吃蛇, 迷你计算器) inside `.capture/mrp/app240320`; they are zero-filled placeholders only to drive the real library listing, are not valid MRP programs, and are excluded from the package. Screenshots were captured at 1024×768 in Simplified Chinese.

`store/about.en.md` and `store/about.zh-CN.md` are original prose.

## Bundled Mythroad runtime resources

`runtime/mythroad.zip` (4,694,267 bytes, **60 stored entries materializing 65 files**) is built by `scripts/make_resource_pack.py` from `resources/mythroad_source/`. The generator whitelists exactly every file under `plugins/` (22 files) and every file under `system/` (43 files):

| File in archive | SHA-256 source note |
| --- | --- |
| `plugins/` (22 files, 911,187 bytes; `ongame.mrp` removed for the slim netpay build) | Complete plugin set from the updated base (`advbar.mrp`, `brwcore.mrp`, `brwmain.mrp`, `player.mrp`, `wbrw*`, `wembrw.mrp`, etc.). These are runtime components; discovery does not list `plugins/` as user programs. |
| `system/` (43 files, 16,099,613 bytes) | Complete system tree from the updated base: bitmap fonts such as `system/gb12.uc2` and `system/gb16.uc2`, config/theme/script/sys files and subfolders. These are runtime resources and are not listed as user programs. |

All plugin and system files are runtime data from the updated Mythroad base supplied by the user; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Neither `dsm_gm.mrp` nor any sample game/installer is bundled. No commercial game/ROM/BIOS is added. The resource archive is not a Store asset slot; it is part of the Schema 3 `.gzl` and is extracted to the app-save `mythroad` root at runtime.

The resource manifest (`src/resource_manifest.h`) records each member's size and CRC32 for the automatic integrity check and overwrite/repair.

## Fonts

`assets/fonts/EasyMrpSans.ttf` is a ~110 KB subset of Gizlet Sans for the fallback UI font. On Gizlet OS the full `GIZLET_FONT_DIR/GizletSans-Regular.ttf` is preferred. Notices: `assets/fonts/Atkinson-OFL.txt`, `Noto-OFL.txt`, `Phosphor-MIT.txt`, `NOTICE.txt`.

## Code

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). EasyMrp's own front end, tests, scripts and docs are GPL-3.0-only. The combined work uses the GPL-3.0 vmrp/vmrp-handheld engine, the vendored pure-Rust rdynarmic/rhazel A32 JIT (the sole CPU backend since v2.0.4; Unicorn is not linked or shipped), zlib-licensed SDL2, and public-domain/MIT miniz.

The v0.2.4 editor screenshot was captured with the real preview keyboard and full runtime font, not a mockup. Candidate glyph coverage comes from GizletSans on a handheld; the bundled fallback subset supplies UI labels only.
