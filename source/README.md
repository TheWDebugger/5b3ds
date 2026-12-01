# source/ -- native host (rewritten)

The original host was only available as compiled ARM code, so these files are a fresh
implementation of the contract in `docs/HOST_API.md`; they are not the original source.

| file | role |
|---|---|
| `main.c` | libctru app: RomFS/SD init, QuickJS runtime, `__log/__nowMs/__readText/__storeLoad/__storeSave`, boot order, frame loop, input (buttons -> `__hostKey`, touch -> `__hostPointer`), presenting the canvas to both screens. Also builds on a desktop as a headless test harness. |
| `core/cv2d.c` | `__cvNew/__cvResize/__cv2dCreate/__cvLoadImage/__spriteNew/__shot`, the Canvas 2D context (plutovg), PTX1 atlas decoding, lazily allocated canvases |
| `platform.h` | `romfs:/`/`sdmc:/` paths (mapped to the repo / a temp dir on desktop) and the 400x225 frame size |

Rendering is entirely software (plutovg into ARGB32 surfaces, copied to the framebuffers),
so only libctru is needed -- no citro2d/citro3d.

Desktop smoke test (no devkitPro): `make deps && tools/host_test.sh 300 build/host/shot 5:c:480,270 150:s`.
