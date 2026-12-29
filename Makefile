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
else
ARCHIVE = quectop-$(TARGET).tar.gz
STARTUP = boot.c arm.c start.S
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
all: quectop quectop-hub

.build/assets.h: Makefile scripts/assets.py $(wildcard web/*) $(wildcard web/icons/*)
	mkdir -p .build
	$(BUN) build web/app.js --target browser --minify --banner '"use strict";' --outfile .build/app.js
	$(BUN) build web/style.css --minify --outfile .build/style.css
	$(PYTHON) scripts/assets.py prepare .build

quectop: Makefile VERSION main.c $(wildcard *.h) $(PLATFORM_HEADERS) $(STARTUP) $(CRYPTO_SOURCES) $(wildcard vendor/monocypher/*.h)
	$(CC) $(VERSION_CPPFLAGS) $(CFLAGS) $(ARCHFLAGS) main.c $(STARTUP) $(CRYPTO_SOURCES) $(LDFLAGS) $(ARCHLDFLAGS) $(PROBE_LIBS) -o $@

quectop-hub: VERSION $(HUB_SOURCES) $(wildcard hub/*.h) $(wildcard *.h) $(PLATFORM_HEADERS) $(wildcard vendor/monocypher/*.h) .build/assets.h
	$(CC) $(VERSION_CPPFLAGS) $(HUB_CFLAGS) $(ARCHFLAGS) $(HUB_SOURCES) $(LDFLAGS) $(ARCHLDFLAGS) -o $@

clean:
	rm -f quectop quectop-hub
	rm -rf .build

release: quectop quectop-hub
	mkdir -p dist/quectop-$(TARGET)
	for binary in quectop quectop-hub; do \
	  cp $$binary dist/quectop-$(TARGET)/.$$binary.new && \
	  mv -f dist/quectop-$(TARGET)/.$$binary.new dist/quectop-$(TARGET)/$$binary || exit 1; \
	done
	tar -czf dist/$(ARCHIVE) -C dist quectop-$(TARGET)/quectop quectop-$(TARGET)/quectop-hub

release-binaries:
	docker buildx build --target downloads --platform linux/amd64,linux/arm64 \
		--build-arg VERSION="$(VERSION)" --output type=local,dest=artifacts,platform-split=true .

release-packages: release-binaries
	uvx yesb@0.3.3 build
