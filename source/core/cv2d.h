/* Native Canvas 2D for the 5b3ds QuickJS host: plutovg rasteriser + atlas sprites.
 * See docs/HOST_API.md for the JS-visible contract. */
#ifndef CV2D_H
#define CV2D_H

#include "quickjs.h"
#include "plutovg.h"

/* Registers __cvNew, __cvResize, __cv2dCreate, __cvLoadImage, __spriteNew and __shot on the
 * global object and creates the context class. Returns 0 on success. */
int cv2d_install(JSContext *ctx);

/* Pixel surface (premultiplied ARGB32) behind canvas `id`, or NULL if never drawn to. */
plutovg_surface_t *cv2d_surface(int id);

void cv2d_shutdown(void);

#endif
