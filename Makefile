CC = cc
BUN = bun
PYTHON = python3
VERSION := $(shell cat VERSION)
VERSION_CPPFLAGS = -DQUECTOP_VERSION='"$(VERSION)"'
CFLAGS = -Os -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fstack-protector-strong -mstack-protector-guard=global -fno-unwind-tables -fno-asynchronous-unwind-tables -fpie -ffunction-sections -fdata-sections
LDFLAGS = -nostdlib -static-pie -Wl,-z,text,-z,relro,--gc-sections,--build-id=none,-z,noexecstack,-s
TRIPLE := $(shell $(CC) -dumpmachine)
COMPILER_ARCH := $(firstword $(subst -, ,$(TRIPLE)))
ifneq (,$(findstring -apple-,$(TRIPLE)))
TARGET ?= darwin-$(patsubst x86_64,amd64,$(patsubst aarch64,arm64,$(COMPILER_ARCH)))
else ifneq (,$(findstring -mingw32,$(TRIPLE)))
TARGET ?= windows-$(patsubst x86_64,amd64,$(COMPILER_ARCH))
else
TARGET ?= linux-$(if $(filter arm armv% thumb%,$(COMPILER_ARCH)),armv6,$(patsubst x86_64,amd64,$(patsubst aarch64,arm64,$(COMPILER_ARCH))))
endif
ifneq (,$(filter darwin-%,$(TARGET)))
# Only Linux calls some shared helpers.
CFLAGS = -Os -std=c11 -D_DARWIN_C_SOURCE -Wall -Wextra -Wno-unused-function -Werror -fstack-protector-strong -mmacosx-version-min=11.0
ARCHFLAGS = -arch $(patsubst darwin-amd64,x86_64,$(patsubst darwin-arm64,arm64,$(TARGET)))
LDFLAGS = -Wl,-dead_strip,-x,-adhoc_codesign
PROBE_LIBS = -framework IOKit -framework CoreFoundation
PLATFORM_HEADERS = $(wildcard darwin/*.h)
ARCHIVE = quectop_$(VERSION)_$(TARGET).tar.gz
else ifneq (,$(filter windows-%,$(TARGET)))
EXE = .exe
# Only Linux calls some shared helpers.
# Without -fdata-sections, which makes ld store zeroed buffers in the file.
# From subsystem 6.3 on, Windows refuses programs without a load configuration,
# which ld does not write (0xC000007B). Wine starts them.
CFLAGS := -Oz -Wno-unused-function $(filter-out -Os -fpie -fdata-sections,$(CFLAGS))
LDFLAGS = -nostdlib -nostartfiles -Wl,-e,entry,--gc-sections,-s,--dynamicbase,--high-entropy-va,--nxcompat,--no-insert-timestamp,--subsystem,console,--major-os-version=10,--minor-os-version=0,--major-subsystem-version=6,--minor-subsystem-version=2
PROBE_LIBS = -lntdll -lkernel32 -lws2_32 -liphlpapi -lbcryptprimitives -lgcc
HUB_LIBS = $(PROBE_LIBS)
PLATFORM_HEADERS = $(wildcard windows/*.h)
ARCHIVE = quectop_$(VERSION)_$(TARGET).zip
else
ARCHIVE = quectop-$(TARGET).tar.gz
STARTUP = linux/boot.c linux/arm.c linux/start.S
PLATFORM_HEADERS = $(wildcard linux/*.h)
ifeq ($(TARGET),linux-armv6)
ARCHFLAGS = -march=armv6 -marm -mfloat-abi=soft
endif
ifeq ($(COMPILER_ARCH),aarch64)
# Keep RELRO and writable data on separate pages even on 64 KiB kernels.
ARCHLDFLAGS = -Wl,-z,max-page-size=65536,-z,common-page-size=65536
endif
endif

CRYPTO_SOURCES = vendor/monocypher/monocypher.c vendor/monocypher/monocypher-ed25519.c
HUB_SOURCES = hub/main.c hub/assets.S $(STARTUP) $(CRYPTO_SOURCES)
# Shared runtime helpers the hub does not call are dropped by --gc-sections.
HUB_CFLAGS = $(CFLAGS) -Wno-unused-function

.PHONY: all clean release release-binaries release-packages
all: quectop$(EXE) quectop-hub$(EXE)

.build/assets.h: Makefile scripts/assets.py $(wildcard web/*) $(wildcard web/icons/*)
	mkdir -p .build
	$(BUN) build web/app.js --target browser --minify --banner '"use strict";' --outfile .build/app.js
	$(BUN) build web/style.css --minify --outfile .build/style.css
	$(PYTHON) scripts/assets.py prepare .build

quectop$(EXE): Makefile VERSION main.c $(wildcard *.h) $(PLATFORM_HEADERS) $(STARTUP) $(CRYPTO_SOURCES) $(wildcard vendor/monocypher/*.h)
	$(CC) $(VERSION_CPPFLAGS) $(CFLAGS) $(ARCHFLAGS) main.c $(STARTUP) $(CRYPTO_SOURCES) $(LDFLAGS) $(ARCHLDFLAGS) $(PROBE_LIBS) -o $@

quectop-hub$(EXE): VERSION $(HUB_SOURCES) $(wildcard hub/*.h) $(wildcard *.h) $(PLATFORM_HEADERS) $(wildcard vendor/monocypher/*.h) .build/assets.h
	$(CC) $(VERSION_CPPFLAGS) $(HUB_CFLAGS) $(ARCHFLAGS) $(HUB_SOURCES) $(LDFLAGS) $(ARCHLDFLAGS) $(HUB_LIBS) -o $@

clean:
	rm -f quectop quectop-hub quectop.exe quectop-hub.exe
	rm -rf .build

release: quectop$(EXE) quectop-hub$(EXE)
	mkdir -p dist/quectop-$(TARGET)
	for binary in quectop$(EXE) quectop-hub$(EXE); do \
	  cp $$binary dist/quectop-$(TARGET)/.$$binary.new && \
	  mv -f dist/quectop-$(TARGET)/.$$binary.new dist/quectop-$(TARGET)/$$binary || exit 1; \
	done
ifeq ($(EXE),.exe)
	rm -f dist/$(ARCHIVE)
	cd dist && $(PYTHON) -m zipfile -c $(ARCHIVE) quectop-$(TARGET)/
else
	tar -czf dist/$(ARCHIVE) -C dist quectop-$(TARGET)/quectop quectop-$(TARGET)/quectop-hub
endif

release-binaries:
	docker buildx build --target downloads --platform linux/amd64,linux/arm64 \
		--build-arg VERSION="$(VERSION)" --output type=local,dest=artifacts,platform-split=true .

release-packages: release-binaries
	uvx yesb@0.3.3 build
