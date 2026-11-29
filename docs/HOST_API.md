# Native host contract (recovered from `romfs/shim/prelude.js` and the binary's strings)

The host embeds QuickJS-ng 0.17.0, evaluates, in order, `romfs:/shim/prelude.js`,
`romfs:/game/5b.js` and `romfs:/shim/patches3ds.js`, then calls `__fireOnload()` and drives the
game by calling `__tick()` once per frame.

Log line seen in the binary: `5b3ds start (New 3DS|Old 3DS)`, later `booted in %.0f ms`,
`%u frames, %.1f fps avg over last 600`. Log file: `sdmc:/5b3ds/log.txt`. Save file:
`sdmc:/5b3ds/save.json`. Render size is 400x225 (see `patches3ds.js`).

## Globals the host must define before the prelude runs
| name | meaning |
|---|---|
| `__dpr` | device pixel ratio (number) |
| `__log(str)` | append to log |
| `__nowMs()` | monotonic milliseconds |
| `__readText(kind, name)` | `kind 0`: read `romfs:/<name>` (used by `fetch`, e.g. `data/levels.txt` under `romfs:/game/`), `kind 1`: `romfs:/assets/<name>`. Returns string, or `undefined` if missing |
| `__storeLoad()` / `__storeSave(json)` | load/save `sdmc:/5b3ds/save.json` (localStorage backing) |
| `__shot(canvasId, path)` | debug screenshot |
| `__cvLoadImage(file)` | load an atlas (`atlas_NN.tex`, PTX1 format, see `tools/tex_tool.py`) -> id. The manifest names `.png` files; the host maps them to the `.tex` baked in RomFS |
| `__spriteNew(atlasId, x, y, w, h, ox, oy, fw, fh, dw, dh)` | create a sprite handle (atlas rect, trim offsets, original frame size, logical draw size) |
| `__cvNew(w, h)` / `__cvResize(id, w, h)` | offscreen/main canvas surfaces (VRAM render targets) |
| `__cv2dCreate(id, canvasEl)` -> ctx | native 2D context; must also provide `ctx.__reset()` |

## Functions the host calls into JS
`__tick()` (every frame), `__hostPointer(type, x, y)` with type `pointerdown|pointermove|pointerup`,
`__hostKey(type, keyCode)` with type `keydown|keyup`, `__fireOnload()`.

## Canvas 2D surface actually used by 5b.js (counted by grep)
Methods: fillRect, drawImage, fillText, lineTo, restore, save, beginPath, translate, transform,
moveTo, fill, arc, stroke, measureText, setTransform, quadraticCurveTo, rotate, roundRect,
clearRect, closePath, strokeRect, scale, clip, rect.
Properties: fillStyle, font, textAlign, textBaseline, globalAlpha, strokeStyle, lineWidth,
globalCompositeOperation (`destination-out` is used by `patches3ds.js`; `clip` is limited on the GPU backend).
Fonts: `romfs:/fonts/LiberationSans-{Regular,Bold,Italic,BoldItalic}.ttf` (the binary's format string).
Binary diagnostics worth keeping: `surface too big`, `VRAM exhausted`, `render target creation failed`.

## Third-party code compiled into the binary
* QuickJS-ng 0.17.0: quickjs.c, dtoa.c, libregexp.c, libunicode.c
* plutovg 1.x: blend, font (stb_truetype), ft-stroker, path, ...
* devkitARM newlib, libctru, citro2d/citro3d
