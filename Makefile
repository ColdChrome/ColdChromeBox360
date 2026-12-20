# ColdChromeBox360 - build entry point (sys_arch).
#
#   make            console build: build/xbox/coldchromebox360.xex (needs xsdk + its GCC 15 toolchain)
#   make test       host unit tests (any Linux/macOS C compiler)
#   make xsdk       builds xsdk's libxsdk.a and shader compiler in $(XSDK)
#   make clean
#
# XSDK is the xenosworks/xsdk checkout; XSDK_TOOLCHAIN is the PREFIX tools/toolchain/build.sh used.
XSDK ?= $(HOME)/xsdk
XSDK_TOOLCHAIN ?= $(HOME)/xsdk-gcc
BUILD ?= build
JOBS ?= $(shell nproc 2>/dev/null || echo 4)

HOST_CC ?= cc
HOST_CFLAGS := -std=gnu17 -O2 -g -Wall -Wextra -Werror -pthread -Isrc
# Trap the allocator so tests can prove the audio render path never touches the heap.
HOST_LDFLAGS := -pthread -lm -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free
# Every source builds on the host (xsdk-only code sits behind CC_TARGET_XBOX360), plus every test file.
APP_SRCS := $(sort $(shell find src -name '*.c'))
HOST_SRCS := $(filter-out src/main.c,$(APP_SRCS)) $(sort $(wildcard tests/host/*.c))

.PHONY: all xex xsdk test preview perf clean

all: xex

xex:
	@test -x "$(XSDK_TOOLCHAIN)/bin/powerpc-xsdk-elf-gcc" || \
		{ echo "xsdk toolchain not found in $(XSDK_TOOLCHAIN) - see README.md, Building"; exit 1; }
	@test -f "$(XSDK)/build/libxsdk.a" || { echo "libxsdk.a not built - run: make xsdk"; exit 1; }
	cmake -S . -B $(BUILD)/xbox -G Ninja -DCMAKE_TOOLCHAIN_FILE=$(XSDK)/cmake/xsdk.cmake \
		-DXSDK_TOOLCHAIN=$(XSDK_TOOLCHAIN) -DCMAKE_BUILD_TYPE=RelWithDebInfo
	cmake --build $(BUILD)/xbox
	@echo "==> $(BUILD)/xbox/coldchromebox360.xex"

xsdk:
	$(MAKE) -C $(XSDK) -j$(JOBS) TOOLCHAIN=$(XSDK_TOOLCHAIN)/bin/powerpc-xsdk-elf-

$(BUILD)/host/cc_tests: $(HOST_SRCS) $(shell find src tests -name '*.h')
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_SRCS) -o $@ $(HOST_LDFLAGS)

test: $(BUILD)/host/cc_tests
	./$(BUILD)/host/cc_tests

PREVIEW_SRCS := $(filter-out src/main.c,$(APP_SRCS)) tools/preview/preview_dump.c tools/preview/raster.c

# PNG previews of every blade in both themes (plus overlays and mid-transition frames), rasterised on
# the PC from the exact triangles the console draws (needs python3 with Pillow). PREVIEW_ARGS=--docs
# refreshes docs/preview/.
preview:
	@mkdir -p $(BUILD)/preview
	$(HOST_CC) $(HOST_CFLAGS) -Itools/preview $(PREVIEW_SRCS) -o $(BUILD)/preview/preview_dump -pthread -lm
	./$(BUILD)/preview/preview_dump $(BUILD)/preview $(PREVIEW_ONLY)
	python3 tools/preview/render_preview.py $(BUILD)/preview $(PREVIEW_ARGS)

# CPU cost of a frame for the heaviest screens and transitions, with a Xenon estimate.
perf:
	@mkdir -p $(BUILD)/perf
	$(HOST_CC) $(HOST_CFLAGS) $(filter-out src/main.c,$(APP_SRCS)) tools/perf/perf_frame.c -o $(BUILD)/perf/perf_frame -pthread -lm
	./$(BUILD)/perf/perf_frame $(PERF_FRAMES)

clean:
	rm -rf $(BUILD)
