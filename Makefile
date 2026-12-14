GITHASH ?= 2a6c31c
export GITHASH
export API_VERSION := 4
export WANT_FLAC := 1
export WANT_MP3 := 1
export WANT_WAV := 1

OVERLAY_OUT ?= $(CURDIR)/out/overlay

.PHONY: all nxExt module overlay
all: module overlay

nxExt:
	$(MAKE) -C sys-tune/nxExt

module: nxExt
	$(MAKE) -C sys-tune

overlay:
	$(MAKE) -C gpu-overlay OUT="$(OVERLAY_OUT)" all
