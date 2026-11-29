# 5b3ds

HTML5 *BFDIA 5b* running on a 3DS via QuickJS-ng, with a native Canvas-2D (plutovg + citro2d).
This repo was reconstructed from a compiled `5b3ds_2.3dsx` build.

## What was recovered, exactly
| path | status |
|---|---|
| `romfs/game/5b.js`, `romfs/game/data/levels.txt` | byte-identical to what was baked into the .3dsx |
| `romfs/shim/prelude.js`, `romfs/shim/patches3ds.js` | byte-identical (the JS side of the port) |
| `romfs/assets/*.tex`, `manifest.json`, `romfs/fonts/*.ttf` | byte-identical |
| `assets_src/atlas_*.png` | decoded from the `.tex` files; re-encoding reproduces them byte-for-byte |
| `icon.png` | the 48x48 icon from the .3dsx's SMDH (title "BFDIA 5b") |
| `docs/HOST_API.md` | native API contract, reconstructed from the shim + binary strings |
| `source/main.c`, `source/core/cv2d.c` | **not recoverable** -- compiled ARM only, no symbols (see `source/README.md`) |

## Build
```sh
export DEVKITPRO=/opt/devkitpro DEVKITARM=$DEVKITPRO/devkitARM
# dkp-pacman -S 3ds-dev 3ds-citro2d 3ds-citro3d   (if not installed)
make deps      # clones quickjs-ng v0.17.0 and plutovg v1.3.0 into third_party/
make           # -> 5b3ds.3dsx  (needs source/main.c, see above)
```
`make assets` rebuilds `romfs/assets/*.tex` from `assets_src/*.png`.
The Makefile has not been run against a real devkitPro install (it is a standard
devkitARM 3dsx Makefile; third-party sources and flags were checked against the pinned tags).

## Tools
* `tools/romfs_extract.py <file.3dsx> <outdir>` -- dump the RomFS of any 3DSX that has one.
* `tools/tex_tool.py decode|encode` -- PTX1 <-> PNG.

`5b.js` is the unmodified HTML5b game script by its original authors; Liberation Sans is SIL OFL;
QuickJS-ng is MIT; plutovg is MIT. Check upstream licences before publishing.
