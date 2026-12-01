/* Paths. On the 3DS these are the romfs:/ and sdmc:/ devices. For the desktop test build
 * (see tools/host_test.sh) they point into the repo / a temp dir so the same code runs unchanged. */
#ifndef PLATFORM_H
#define PLATFORM_H

#ifdef __3DS__
#  define ROMFS_DIR "romfs:/"
#  define SDMC_DIR  "sdmc:/"
#else
#  ifndef ROMFS_DIR
#    define ROMFS_DIR "romfs/"
#  endif
#  ifndef SDMC_DIR
#    define SDMC_DIR "/tmp/5b3ds_sdmc/"
#  endif
#endif

/* Game render size (see romfs/shim/patches3ds.js: 960*0.41667 x 540*0.41667). */
#define GAME_W 400
#define GAME_H 225

#endif
