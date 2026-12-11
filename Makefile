# Attune for the Shanling Q2 (Q2 Pod card app). `make` builds dist/.attune/, the folder to copy to
# the card's root, and dist/attune.zip; it needs the Q2 sysroot (tools/sysroot.sh) and FFmpeg 4.2's
# headers (tools/ffmpeg.sh, run by make when they are missing). `make check`
# runs the host checks under ASan and UBSan.
SYSROOT ?= $(HOME)/.cache/q2/sysroot
VERSION := $(shell cat VERSION)
CC_Q2 = clang -D_GNU_SOURCE --target=mipsel-linux-gnu --sysroot=$(SYSROOT) -march=mips32r2 -mabi=32 -mfp64 -mnan=2008 -mabs=2008
CFLAGS = -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -fno-strict-aliasing -DVERSION='"$(VERSION)"'
LDFLAGS_Q2 = -m elf32ltsmip -e __start --dynamic-linker /lib/ld-linux-mipsn8.so.1 --image-base=0x400000 -z noexecstack \
             --hash-style=sysv --build-id=none -s
SRC = src/main.c src/common.c src/log.c src/eq.c src/serve.c src/dsp.c src/calib.c src/store.c src/handover.c
Q2_SRC = $(SRC) src/tuning.c src/calibrate.c src/ui.c src/theme.c src/screen.c src/sound.c
FFMPEG ?= $(HOME)/.cache/q2/ffmpeg-4.2
DIST = dist/.attune

all: dist/attune.zip

LIBS_Q2 = libc.so.6 libm.so.6 libpthread.so.0 libasound.so.2 libavformat.so.58 libavcodec.so.58 \
          libavutil.so.56 libswresample.so.3 libgcc_s.so.1 ld-linux-mipsn8.so.1

build/q2/%.o: src/%.c src/*.h VERSION $(FFMPEG)/include-q2/libavutil/avconfig.h
	@mkdir -p build/q2
	$(CC_Q2) $(CFLAGS) -I$(FFMPEG)/include-q2 -c $< -o $@
$(DIST)/q2-attune: $(Q2_SRC:src/%.c=build/q2/%.o) build/q2/crt-q2.o
	@mkdir -p $(DIST)
	ld.lld $(LDFLAGS_Q2) -o $@ $^ $(LIBS_Q2:%=$(SYSROOT)/lib/%)
$(FFMPEG)/include-q2/libavutil/avconfig.h:
	tools/ffmpeg.sh $(FFMPEG)
$(DIST)/q2app: card/q2app
	@mkdir -p $(DIST)
	cp $< $@
$(DIST)/run: card/run
	@mkdir -p $(DIST)
	cp $< $@ && chmod 755 $@
dist/attune.zip: $(DIST)/q2-attune $(DIST)/q2app $(DIST)/run
	cd dist && rm -f attune.zip && zip -qr attune.zip .attune
	@ls -l $@

check: build/host/check
	./build/host/check
build/host/check: tests/check.c $(SRC) src/theme.c src/*.h VERSION
	@mkdir -p build/host
	cc $(CFLAGS) -O1 -g -D_GNU_SOURCE -DHOST -fsanitize=address,undefined -Isrc -o $@ tests/check.c \
	    $(filter-out src/main.c,$(SRC)) src/theme.c -lm

# The preview engine built for the Q2 and run under qemu-mipsel against Q2 Pod 2.0.0's own
# libraries (the sysroot's rootfs/), on songs ffmpeg makes here: a 1 kHz tone after 3 s of
# silence, as FLAC, MP3 and 96 kHz 24-bit FLAC, each previewed from 3 s on, flat and with Tuning's sliders; then
# Calibrate's signals through the same output.
ROOTFS = $(SYSROOT)/rootfs
SONGS = build/songs/tone.flac build/songs/tone.mp3 build/songs/tone96.flac
check-q2: build/q2/q2_preview $(SONGS)
	@for s in $(SONGS); do \
	    for v in "" "presence=4 body=-2 tilt=1.5" "air=-4 sibilance=-6 warmth=3"; do \
	        QEMU_LD_PREFIX=$(ROOTFS) QEMU_CPU=P5600 ALSA_CONFIG_PATH=$(ROOTFS)/usr/share/alsa/alsa.conf \
	            qemu-mipsel build/q2/q2_preview build/songs/out.raw $$s 3 -12 $$v || exit 1; \
	    done; \
	done
	QEMU_LD_PREFIX=$(ROOTFS) QEMU_CPU=P5600 ALSA_CONFIG_PATH=$(ROOTFS)/usr/share/alsa/alsa.conf \
	    qemu-mipsel build/q2/q2_preview build/songs/out.raw tones
build/q2/q2_preview: build/q2/q2_preview.o $(filter-out build/q2/main.o,$(Q2_SRC:src/%.c=build/q2/%.o)) build/q2/crt-q2.o
	ld.lld $(filter-out -s,$(LDFLAGS_Q2)) -o $@ $^ $(LIBS_Q2:%=$(SYSROOT)/lib/%)
build/q2/q2_preview.o: tests/q2_preview.c src/*.h
	@mkdir -p build/q2
	$(CC_Q2) $(CFLAGS) -Isrc -I$(FFMPEG)/include-q2 -c $< -o $@
TONE = -f lavfi -i "anullsrc=r=44100:cl=stereo:d=3" -f lavfi -i "aevalsrc=0.2511886*sin(2*PI*1000*t):s=44100:d=6:c=stereo"
build/songs/tone.flac:
	@mkdir -p build/songs
	ffmpeg -v error -y $(TONE) -filter_complex "[0][1]concat=n=2:v=0:a=1" $@
build/songs/tone.mp3: build/songs/tone.flac
	ffmpeg -v error -y -i $< -b:a 320k $@
build/songs/tone96.flac: build/songs/tone.flac
	ffmpeg -v error -y -i $< -ar 96000 -sample_fmt s32 $@

clean:
	rm -rf build dist
.PHONY: all check check-q2 clean
