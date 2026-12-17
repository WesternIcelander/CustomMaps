# CustomMaps GoldHEN plugin. Build inside the Docker image: docker/build.sh [DEBUG=1]
# Output: bin/custommaps.prx

TARGET_NAME := custommaps
VERSION     := 0x00000001

# Shared code (IL2CPP bridge, detour): the goldhen-il2cpp-bridge submodule. See its README.md.
# To build against the working copy next to this repo: docker/build.sh SHARED=../Shared
SHARED      ?= external/goldhen-il2cpp-bridge

TOOLCHAIN   := $(OO_PS4_TOOLCHAIN)
GH_SDK      := $(GOLDHEN_SDK)
INTDIR      := build
BINDIR      := bin


CFILES      := $(wildcard src/*.c)
SHARED_C    := $(wildcard $(SHARED)/bridge/*.c)
OBJS        := $(patsubst %.c,$(INTDIR)/%.o,$(CFILES)) \
               $(patsubst $(SHARED)/%.c,$(INTDIR)/shared/%.o,$(SHARED_C))
DEPS        := $(OBJS:.o=.d)

GIT_REV     := $(shell git rev-parse --short HEAD 2>/dev/null || echo unknown)$(shell git diff --quiet 2>/dev/null || echo -dirty)
GIT_REV     := $(GIT_REV)+shared-$(shell git -C $(SHARED) rev-parse --short HEAD 2>/dev/null || echo unknown)$(shell git -C $(SHARED) diff --quiet 2>/dev/null || echo -dirty)

DEBUG ?= 0
PROBES ?= 0
CFLAGS := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c -O2 -Wall -Wextra -Wno-unused-parameter \
          -fcolor-diagnostics -MMD -MP \
          -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include -I$(GH_SDK)/include -Isrc -I$(SHARED) \
          -DCM_DEBUG=$(DEBUG) -DCM_PROBES=$(PROBES) -DCM_VERSION=$(VERSION) -DCM_GIT_REV=\"$(GIT_REV)\"
LIBS    := -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule -lm
LDFLAGS := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x -e _init --eh-frame-hdr \
           -L$(TOOLCHAIN)/lib -L$(GH_SDK) $(LIBS)

.PHONY: all clean
.DEFAULT_GOAL := all

all: $(BINDIR)/$(TARGET_NAME).prx

ifeq ($(SHARED_C),)
$(error $(SHARED)/bridge not found: run git submodule update --init)
endif

$(BINDIR)/$(TARGET_NAME).prx: $(OBJS) | $(BINDIR)
	ld.lld $(GH_SDK)/build/crtprx.o $(OBJS) -o $(INTDIR)/$(TARGET_NAME).elf $(LDFLAGS)
	$(TOOLCHAIN)/bin/linux/create-fself -in=$(INTDIR)/$(TARGET_NAME).elf -out=$(INTDIR)/$(TARGET_NAME).oelf \
	    --lib=$@ --paid 0x3800000000000011

$(INTDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	clang $(CFLAGS) -o $@ $<

$(INTDIR)/shared/%.o: $(SHARED)/%.c
	@mkdir -p $(dir $@)
	clang $(CFLAGS) -o $@ $<

$(BINDIR):
	@mkdir -p $@

clean:
	rm -rf $(INTDIR) $(BINDIR)

-include $(DEPS)
