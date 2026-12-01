# 5b3ds

![platform](https://img.shields.io/badge/platform-Nintendo%203DS-red)
![engine](https://img.shields.io/badge/JS%20engine-QuickJS--ng%200.17.0-blue)

**BFDIA 5b** (the HTML5 version) running on a Nintendo 3DS as a homebrew `.3dsx`.
The game's unmodified JavaScript runs inside [QuickJS-ng](https://github.com/quickjs-ng/quickjs),
on top of a small browser-environment shim and a native Canvas 2D built on
[plutovg](https://github.com/sammycage/plutovg) (software rasteriser, no GPU).

> **Status:** the JavaScript side and assets were recovered byte-for-byte from a compiled build
> (`5b3ds_2.3dsx`). The native host (`source/main.c`, `source/core/cv2d.c`) is a **fresh rewrite**
> of that build's contract, because the original C is not recoverable from a `.3dsx`.
> It boots the real game and renders the title, main menu and level select correctly in a desktop test
> harness, but it has **not been built with devkitARM or run on a 3DS**, so performance and
> on-device behaviour are unverified. See [`docs/HOST_API.md`](docs/HOST_API.md).

## How it works

```
 3DS (libctru)
   └─ native host  (source/)            <- rewritten, see source/README.md
        ├─ QuickJS-ng runtime
        ├─ Canvas 2D: plutovg raster -> ARGB32 surfaces -> framebuffers
        └─ runs, in order:
             romfs:/shim/prelude.js     browser shim (window, document, canvas, Image, fetch, timers, localStorage)
             romfs:/game/5b.js          the game, unmodified
             romfs:/shim/patches3ds.js  small 3DS-specific overrides (400x225 render, cached level-map border)
           then calls __fireOnload() once and __tick() every frame
```

* Render size: 400x225, letterboxed on the top screen; the bottom screen shows it at 320x180 and is the touch surface.
* Controls: D-Pad/Circle Pad = arrows, A = Space (jump), B = Z (switch character), X = Up, Y = R (restart),
  START = Enter, SELECT or L = Shift, START+SELECT = quit.
* Sprites come from six pre-packed atlases (`romfs/assets/atlas_NN.tex`) described by `manifest.json`.
* Saves go to `sdmc:/5b3ds/save.json`, logs to `sdmc:/5b3ds/log.txt`.

## Repository layout

| path | contents |
|---|---|
| `romfs/` | baked into the `.3dsx`: `game/5b.js`, `game/data/levels.txt`, `shim/*.js`, `assets/*.tex` + `manifest.json`, `fonts/LiberationSans-*.ttf` |
| `assets_src/` | atlas PNGs (decoded from the `.tex` files; re-encoding is byte-exact) |
| `source/` | native host: `main.c`, `core/cv2d.c`, `platform.h` |
| `tools/` | `romfs_extract.py`, `tex_tool.py` |
| `docs/HOST_API.md` | native API contract recovered from the shim and binary strings |
| `icon.png` | 48x48 app icon from the original SMDH |
| `Makefile` | devkitARM 3DSX build |
| `.github/workflows/build.yml` | CI build in the devkitPro Docker image |

## Building

Requirements: [devkitPro](https://devkitpro.org/wiki/Getting_Started) with `3ds-dev`,
`git`; Python 3 with Pillow (only for `make assets`).

```sh
export DEVKITPRO=/opt/devkitpro
export DEVKITARM=$DEVKITPRO/devkitARM
dkp-pacman -S 3ds-dev   # if not already installed

make deps     # clone quickjs-ng v0.17.0 and plutovg v1.3.0 into third_party/
make          # -> 5b3ds.3dsx (+ 5b3ds.smdh)
make assets   # regenerate romfs/assets/*.tex from assets_src/*.png
make clean
```

Third-party versions come from the shipped binary: QuickJS-ng **0.17.0** is recorded in it;
plutovg is only identifiable as 1.x, so `PLUTOVG_TAG` (Makefile) is a best guess.
The Makefile has not been run against a real devkitPro install.

### Continuous integration
`.github/workflows/build.yml` builds in the `devkitpro/devkitarm` container on every push and
pull request, uploads `5b3ds.3dsx` as an artifact, and attaches it to a release when you push a
tag. It also runs the desktop smoke test first.

### Installing on a 3DS
Copy `5b3ds.3dsx` to `sdmc:/3ds/` and launch it from the Homebrew Launcher. Create
`sdmc:/5b3ds/` if the app doesn't (it holds the save and log).

## Tools

```sh
python3 tools/romfs_extract.py some.3dsx outdir/          # dump a 3DSX's RomFS
python3 tools/tex_tool.py decode romfs/assets/atlas_01.tex assets_src/atlas_01.png
python3 tools/tex_tool.py encode assets_src/atlas_01.png   romfs/assets/atlas_01.tex
```

The `.tex` format ("PTX1"): 16-byte header (`PTX1`, u16 width, u16 height, 8 zero bytes), then
8x8 Morton-ordered tiles of 32-bit pixels in A,B,G,R byte order.

## Credits and licences

* `5b.js` is the unmodified HTML5b game script by its original authors; all game art and
  design belong to them. Check their terms before redistributing.
* QuickJS-ng (MIT) and plutovg (MIT), fetched by `make deps`.
* Liberation Sans fonts: SIL Open Font License.
* devkitPro and libctru.

No licence has been chosen for the original port code; add a `LICENSE` file before publishing.
