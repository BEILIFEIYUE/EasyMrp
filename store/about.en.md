# EasyMrp

EasyMrp is a handheld emulator for Mythroad (冒泡) MRP games. Put `.mrp` game files in one of the folders below, then choose and play them from the library. Everything is controlled with the handheld's buttons.

## Features

- **Game library:** All, Favorites and History tabs; smooth D-pad selection, L1/R1 paging and L2/R2 tab switching. Press Y for favorites, sorting and delete actions.
- **Quick actions:** On All, X refreshes the game list. On Favorites, X immediately removes the selected favorite. On History, X clears the history after a confirmation prompt.
- **Display options:** Support for multiple MRP resolutions, with adjustable screen position, display mode, rotation and frame rate.
- **Remappable controls:** Customize how 22 inputs map to MRP keys and keep your preferred layout.
- **Text input:** Supports in-game text fields with an on-screen Chinese Pinyin keyboard and English, digit and symbol layers. Passwords are hidden while typing.
- **Media:** Game video, WAV/PCM audio and MIDI music are supported.
- **Compatibility:** The intended panel resolution of an MRP is detected automatically. A game that fails to start stays in the library and is never deleted.

## Where to put game files

Copy `.mrp` files into any of these folders (create the folder if it does not exist):

| Folder on the device | Library directory |
| --- | --- |
| `/home/EasyMrp` | `$GIZLET_SAVE_DIR/mythroad/app176220` |
| `/media/tf1/EasyMrp` | `$GIZLET_SAVE_DIR/mythroad/app240320` |
| `/media/tf2/EasyMrp` | `$GIZLET_SAVE_DIR/mythroad/app240400` |

You can also put games directly into the matching subfolder under `$GIZLET_SAVE_DIR/mythroad`:

- `$GIZLET_SAVE_DIR/mythroad/app176220`
- `$GIZLET_SAVE_DIR/mythroad/app240320`
- `$GIZLET_SAVE_DIR/mythroad/app240400`

Press **X** in the library to reload the list after adding games; no restart is needed. Your game files are not modified or moved.

## Basic controls

- **D-pad:** Move through the library; in a game it sends the arrow keys by default.
- **A:** Run the selected program or confirm; in a game it sends the right softkey by default.
- **B:** Back or cancel; in a game it sends the OK key by default.
- **X / Y:** Quick actions or the program menu in the library; customizable in games.
- **START:** In a game, asks whether to exit and return to the library.
- **SELECT:** Opens the program menu for display settings, key mapping or exiting EasyMrp.
- **While typing:** D-pad moves on the on-screen keyboard, A types, B deletes, L1/R1 cycles Pinyin candidates, X commits the selected Hanzi, Y switches Chinese/English, START finishes and SELECT cancels.
