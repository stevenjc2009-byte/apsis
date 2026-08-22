#---------------------------------------------------------------------------------
# APSIS — Nintendo 3DS 2D orbital flight simulator
#
# Based on the devkitPro 3ds GPU example Makefile (the standard homebrew build),
# with SOURCES extended to cover the per-subsystem source folders.
#
# BUILD ONLY FROM devkitPro's OWN MSYS2 BASH — Git Bash cannot run this toolchain.
#   C:/devkitPro/msys2/usr/bin/bash.exe -lc "cd /c/Users/steve/Documents/3ds-project-folder/sfs && make"
#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

#---------------------------------------------------------------------------------
# TARGET       output name
# BUILD        intermediate object dir
# SOURCES      dirs scanned for .c / .cpp / .s / .v.pica
# INCLUDES     dirs scanned for headers
# GRAPHICS     dirs scanned for .t3s (texture atlases — used from Phase 4)
#---------------------------------------------------------------------------------
TARGET		:=	apsis
BUILD		:=	build
SOURCES		:=	source source/gfx source/debug source/system source/scene source/shaders source/sim source/phys source/audio source/net
DATA		:=	data
INCLUDES	:=	source
GRAPHICS	:=	gfx
GFXBUILD	:=	$(BUILD)

# The RomFs exists for exactly one file: romfs/cacert.pem, the Mozilla CA bundle the
# updater hands to libcurl. The console's own root store predates every CA in use
# today, so without it every HTTPS request to github.com fails the handshake and no
# amount of retrying helps. Nothing else in APSIS reads from it — the game's assets
# (data/parts.txt, the atlas, the font, the six sound banks) are still linked into the
# executable by the DATA rule below, which is how they were measured.
#
# GFXBUILD is pinned to $(BUILD) above, so this does NOT move generated .t3x output
# into the RomFs; only cacert.pem ends up there. cia/apsis.rsf carries a matching
# RomFs block so the CIA and the .3dsx read the identical romfs:/cacert.pem path.
ROMFS		:=	romfs

APP_TITLE	:=	APSIS
APP_DESCRIPTION	:=	Build rockets. Reach orbit. Land on other worlds.
APP_AUTHOR	:=	steve

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft

# -O3 rather than devkitPro's default -O2. Carried over from the Blocksmith project,
# where it was MEASURED, not assumed: on a remesh stress run -O2 gave 5602 ms and -O3
# gave 5175 ms (8% win) for 4,576 more bytes of .3dsx. Re-measure for APSIS once there
# is a hot loop worth measuring — until then this is inherited, not proven here.
#
# -Wdouble-promotion is deliberate: VFPv2 has only 16 double registers and no NEON, so
# an accidental promotion in the local physics loop is a real cost. The orbital layer
# uses doubles ON PURPOSE and will suppress this locally where it does.
CFLAGS	:=	-g -Wall -Wextra -Wdouble-promotion -O3 -mword-relocations \
			-ffunction-sections \
			$(ARCH)

CFLAGS	+=	$(INCLUDE) -D__3DS__

# For one-off instrumented builds, e.g.
#   make EXTRA_CFLAGS=-DAPSIS_FORCE_BURN_MS=25
CFLAGS	+=	$(EXTRA_CFLAGS)

CXXFLAGS	:= $(CFLAGS) -fno-rtti -fno-exceptions -std=gnu++11

ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

# -lbox2d first: it depends on libm and libstdc++, not the other way round.
# Build it once with:
#   make -C external/box2d -f Makefile.3ds
# It is NOT rebuilt by this Makefile — it is a vendored third-party library that
# changes only when we deliberately update it.
#
# curl and its mbedtls backend come after box2d and before citro3d, and in THIS order
# among themselves. The linker resolves left to right, so putting them after -lctru
# leaves the TLS symbols undefined; -lz last of the four because curl is built with
# zlib support and pulls inflate out of it. These four are the only reason $(PORTLIBS)
# is on LIBDIRS below, and they exist only for source/net/updater.c. Copied verbatim
# from the model-kit project's Makefile, which is where this arrangement was proven.
LIBS	:= -lbox2d -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -lcitro3d -lctru -lm

#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS	:= $(CTRULIB) $(PORTLIBS) $(CURDIR)/external/box2d


#---------------------------------------------------------------------------------
# no real need to edit anything past this point unless you need to add additional
# rules for different file extensions
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(GRAPHICS),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
PICAFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.v.pica)))
SHLISTFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.shlist)))
GFXFILES	:=	$(foreach dir,$(GRAPHICS),$(notdir $(wildcard $(dir)/*.t3s)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

#---------------------------------------------------------------------------------
# use CXX for linking C++ projects, CC for standard C
#---------------------------------------------------------------------------------
ifeq ($(strip $(CPPFILES)),)
#---------------------------------------------------------------------------------
	export LD	:=	$(CC)
#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
	export LD	:=	$(CXX)
#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------

#---------------------------------------------------------------------------------
ifeq ($(GFXBUILD),$(BUILD))
#---------------------------------------------------------------------------------
export T3XFILES :=  $(GFXFILES:.t3s=.t3x)
#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
export ROMFS_T3XFILES	:=	$(patsubst %.t3s, $(GFXBUILD)/%.t3x, $(GFXFILES))
export T3XHFILES		:=	$(patsubst %.t3s, $(BUILD)/%.h, $(GFXFILES))
#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------

export OFILES_SOURCES 	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES)) \
			$(PICAFILES:.v.pica=.shbin.o) $(SHLISTFILES:.shlist=.shbin.o) \
			$(addsuffix .o,$(T3XFILES))

export OFILES := $(OFILES_BIN) $(OFILES_SOURCES)

export HFILES	:=	$(PICAFILES:.v.pica=_shbin.h) $(SHLISTFILES:.shlist=_shbin.h) \
			$(addsuffix .h,$(subst .,_,$(BINFILES))) \
			$(GFXFILES:.t3s=.h)

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export _3DSXDEPS	:=	$(if $(NO_SMDH),,$(OUTPUT).smdh)

ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.png)
	ifneq (,$(findstring $(TARGET).png,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).png
	else
		ifneq (,$(findstring icon.png,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.png
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_SMDH)),)
	export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh
endif

ifneq ($(ROMFS),)
	export _3DSXFLAGS += --romfs=$(CURDIR)/$(ROMFS)
endif

.PHONY: all clean cia

#---------------------------------------------------------------------------------
all: $(BUILD) $(GFXBUILD) $(DEPSDIR) $(ROMFS_T3XFILES) $(T3XHFILES)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

#---------------------------------------------------------------------------------
# Step 11.1. Depends on `all` rather than repeating its prerequisites: the two
# packaging inputs makerom needs ($(TARGET).elf and $(OUTPUT).smdh) are outputs of
# the normal build, and a `cia` target that could run against a stale or missing
# .elf would quietly produce a .cia that does not match the source it is named
# after.
#
# The work stays in tools/make_cia.sh rather than moving here: makerom and
# bannertool each take a dozen arguments and want real shell quoting, which make
# recipe syntax makes worse rather than better, and the script also runs
# standalone from a devkitPro MSYS2 prompt, which is how it actually gets
# debugged.
cia: all
	@tools/make_cia.sh

$(BUILD):
	@mkdir -p $@

ifneq ($(GFXBUILD),$(BUILD))
$(GFXBUILD):
	@mkdir -p $@
endif

ifneq ($(DEPSDIR),$(BUILD))
$(DEPSDIR):
	@mkdir -p $@
endif

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).3dsx $(OUTPUT).smdh $(TARGET).elf $(GFXBUILD)

#---------------------------------------------------------------------------------
$(GFXBUILD)/%.t3x	$(BUILD)/%.h	:	%.t3s
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@tex3ds -i $< -H $(BUILD)/$*.h -d $(DEPSDIR)/$*.d -o $(GFXBUILD)/$*.t3x

#---------------------------------------------------------------------------------
else

#---------------------------------------------------------------------------------
# main targets
#---------------------------------------------------------------------------------
$(OUTPUT).3dsx	:	$(OUTPUT).elf $(_3DSXDEPS)

$(OFILES_SOURCES) : $(HFILES)

$(OUTPUT).elf	:	$(OFILES)

#---------------------------------------------------------------------------------
# you need a rule like this for each extension you use as binary data
#---------------------------------------------------------------------------------
%.bin.o	%_bin.h :	%.bin
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@$(bin2o)

#---------------------------------------------------------------------------------
# data/parts.txt — the Phase 4.1 part definitions, embedded rather than mounted.
#
# The alternative was romfs, which is the conventional home for 3DS game data. It was
# rejected for this file: bin2s puts the bytes straight in .rodata as `parts_txt` /
# `parts_txt_size`, so the load path has no fs mount, no open and no read, and the
# host test suite parses the identical file off disk with the identical parser.
#
# The template's own comment above says a rule is needed per extension used as binary
# data — this is that rule for .txt, and nothing else about the build changes.
#---------------------------------------------------------------------------------
%.txt.o	%_txt.h :	%.txt
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@$(bin2o)

#---------------------------------------------------------------------------------
.PRECIOUS	:	%.t3x %.shbin
#---------------------------------------------------------------------------------
%.t3x.o	%_t3x.h :	%.t3x
#---------------------------------------------------------------------------------
	$(SILENTMSG) $(notdir $<)
	$(bin2o)

#---------------------------------------------------------------------------------
%.shbin.o %_shbin.h : %.shbin
#---------------------------------------------------------------------------------
	$(SILENTMSG) $(notdir $<)
	$(bin2o)

-include $(DEPSDIR)/*.d

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------
