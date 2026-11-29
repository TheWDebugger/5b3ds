#---------------------------------------------------------------------------------
# 5b3ds -- HTML5 BFDIA 5b on QuickJS-ng + plutovg + citro2d for Nintendo 3DS
#
#   make deps      fetch third_party/quickjs and third_party/plutovg (pinned)
#   make           build 5b3ds.3dsx   (needs devkitPro: devkitARM, libctru, citro2d, citro3d)
#   make assets    regenerate romfs/assets/*.tex from assets_src/*.png
#   make clean
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

#---------------------------------------------------------------------------------
# Pinned third-party versions (taken from the shipped binary: QuickJS-ng 0.17.0;
# plutovg 1.x -- the exact plutovg tag is not recorded in the binary, so v1.3.0 is a
# best guess; change PLUTOVG_TAG if the build complains about missing symbols).
#---------------------------------------------------------------------------------
QUICKJS_TAG := v0.17.0
PLUTOVG_TAG := v1.3.0

#---------------------------------------------------------------------------------
# TARGET       name of the output
# BUILD        directory for object files
# SOURCES      directories containing .c/.cpp/.s files (non-recursive each)
# INCLUDES     directories containing headers
# ROMFS        directory baked into the .3dsx as romfs:/
#---------------------------------------------------------------------------------
TARGET      := 5b3ds
BUILD       := build
SOURCES     := source source/core third_party/quickjs third_party/plutovg/source
DATA        :=
INCLUDES    := include source third_party/quickjs third_party/plutovg/include third_party/plutovg/source
ROMFS       := romfs

APP_TITLE       := BFDIA 5b
APP_DESCRIPTION := HTML5 port on QuickJS + citro2d
APP_AUTHOR      := 5b3ds
ICON            := icon.png

#---------------------------------------------------------------------------------
# Options for code generation
#---------------------------------------------------------------------------------
ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft

# QuickJS wants GNU extensions; plutovg is built as a static lib compiled in-tree.
COMMON  := -DPLUTOVG_BUILD_STATIC -D_GNU_SOURCE
CFLAGS  := -g -Wall -O2 -mword-relocations -ffunction-sections -fno-strict-aliasing \
           -std=gnu11 $(ARCH) $(COMMON) $(INCLUDE) -D__3DS__
# third-party code is noisy under -Wall; silence it rather than patch it
CFLAGS  += -Wno-unused-parameter -Wno-sign-compare -Wno-implicit-fallthrough \
           -Wno-unused-function -Wno-missing-field-initializers -Wno-unused-variable
CXXFLAGS := $(CFLAGS) -fno-rtti -fno-exceptions -std=gnu++17
ASFLAGS  := -g $(ARCH)
LDFLAGS   = -specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map) -Wl,--gc-sections

LIBS    := -lcitro2d -lcitro3d -lctru -lm
LIBDIRS := $(PORTLIBS) $(CTRULIB)

#---------------------------------------------------------------------------------
# no need to change anything below this line
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT  := $(CURDIR)/$(TARGET)
export TOPDIR  := $(CURDIR)
export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) $(foreach dir,$(DATA),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)

CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES := $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

# QuickJS-ng ships standalone programs next to the engine; they have their own main().
EXCLUDE_C := qjs.c qjsc.c run-test262.c unicode_gen.c quickjs-libc.c api-test.c ctest.c \
             fuzz.c lre-test.c qjs-wasi-reactor.c
CFILES    := $(filter-out $(EXCLUDE_C),$(CFILES))

ifeq ($(strip $(CPPFILES)),)
	export LD := $(CC)
else
	export LD := $(CXX)
endif

export OFILES_BIN := $(addsuffix .o,$(BINFILES))
export OFILES_SRC := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES     := $(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN := $(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                  $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                  -I$(CURDIR)/$(BUILD)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export _3DSXDEPS := $(if $(NO_SMDH),,$(OUTPUT).smdh)
ifneq ("$(wildcard $(CURDIR)/$(ICON))","")
	export APP_ICON := $(TOPDIR)/$(ICON)
endif
export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh
ifneq ($(ROMFS),)
	export _3DSXFLAGS += --romfs=$(CURDIR)/$(ROMFS)
endif

.PHONY: all clean deps assets check

all: check
	@mkdir -p $(BUILD)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

# Refuse to build with a confusing linker error when pieces are missing.
check:
	@test -f source/main.c -o -f source/main.cpp || { \
	  echo "error: source/main.c is missing. The native host (main loop, source/core/cv2d.c)"; \
	  echo "       could not be recovered from the .3dsx; see source/README.md and docs/HOST_API.md."; \
	  exit 1; }
	@test -f third_party/quickjs/quickjs.c || { echo "error: run 'make deps' first"; exit 1; }
	@test -f third_party/plutovg/source/plutovg-canvas.c || { echo "error: run 'make deps' first"; exit 1; }

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).3dsx $(OUTPUT).smdh $(TARGET).elf

deps:
	@mkdir -p third_party
	@test -d third_party/quickjs/.git || git clone --depth 1 --branch $(QUICKJS_TAG) https://github.com/quickjs-ng/quickjs third_party/quickjs
	@test -d third_party/plutovg/.git || git clone --depth 1 --branch $(PLUTOVG_TAG) https://github.com/sammycage/plutovg third_party/plutovg

assets:
	@for i in 00 01 02 03 04 05; do \
	  echo "atlas_$$i"; python3 tools/tex_tool.py encode assets_src/atlas_$$i.png romfs/assets/atlas_$$i.tex || exit 1; \
	done

$(OUTPUT).3dsx: $(OUTPUT).elf $(_3DSXDEPS)
$(OFILES_SRC): $(HFILES_BIN)
$(OUTPUT).elf: $(OFILES)

#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
DEPENDS := $(OFILES:.o=.d)

$(OUTPUT).3dsx: $(OUTPUT).elf $(OUTPUT).smdh
$(OUTPUT).elf : $(OFILES)

%.bin.o %_bin.h : %.bin
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------
