# Doom for Paperbyte

doomgeneric (in `doomgeneric/`, GPLv2, see its LICENSE) built as a Paperbyte
WASM plugin. `paperbyte_doom.c` is the platform layer and the plugin ABI
described in Paperbyte's `src/core/plugins/plugin_runtime.hpp`. Licensed
GPL-2.0-or-later (see LICENSE).

- One game runs per module. Every view (annotation, Markdown embed, Ledger
  cell, entry) shows that game; the focused view gets the input.
- No WAD ships with it. Put an IWAD (for example Freedoom's `freedoom1.wad`,
  or your own `doom.wad`/`doom2.wad`) in the plugin's
  `AppDataLocation/plugins/doom/data/wads/`. The game starts within two
  seconds of one appearing. Config and saves go to `data/`.
- Keys: arrows move, Ctrl or left click fires, Space uses, Shift runs, Alt
  strafes, Escape opens the menu, Tab shows the map. No sound.

## Build

```sh
CC="zig cc" ./build.sh                       # or
CC=/opt/wasi-sdk/bin/clang ./build.sh
```

The result is `plugin.wasm`. A release is tagged with the manifest's version
(for example `0.1.0`) and holds `plugin.wasm` and `manifest.json`; Paperbyte's
catalog reads `manifest.json` from this repository's default branch.

## Changes to doomgeneric

Vendored from https://github.com/ozkl/doomgeneric at e257a09, without its
platform ports, SDL/Allegro sound and project files. With `PAPERBYTE`
defined, `d_main.c` skips the screen melt, which blocks for about a second.
