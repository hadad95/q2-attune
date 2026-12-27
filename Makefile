# Attune for the Shanling Q2 (Q2 Pod card app). `make` builds dist/.attune/, the folder to copy to
# the card's root, and dist/attune.zip; it needs the Q2 sysroot (tools/sysroot.sh). `make check`
# runs the host checks under ASan and UBSan.
SYSROOT ?= $(HOME)/.cache/q2/sysroot
CC_Q2 = clang -D_GNU_SOURCE --target=mipsel-linux-gnu --sysroot=$(SYSROOT) -march=mips32r2 -mabi=32 -mfp64 -mnan=2008 -mabs=2008
CFLAGS = -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -fno-strict-aliasing
LDFLAGS_Q2 = -m elf32ltsmip -e __start --dynamic-linker /lib/ld-linux-mipsn8.so.1 --image-base=0x400000 -z noexecstack \
             --hash-style=sysv --build-id=none -s
LIBS_Q2 = libc.so.6 libgcc_s.so.1 ld-linux-mipsn8.so.1
DIST = dist/.attune

all: dist/attune.zip

build/q2/%.o: src/%.c src/attune.h Makefile
	@mkdir -p build/q2
	$(CC_Q2) $(CFLAGS) -c $< -o $@
$(DIST)/q2-attune: build/q2/main.o build/q2/serve.o build/q2/crt-q2.o
	@mkdir -p $(DIST)
	ld.lld $(LDFLAGS_Q2) -o $@ $^ $(LIBS_Q2:%=$(SYSROOT)/lib/%)
$(DIST)/q2app: card/q2app
	@mkdir -p $(DIST)
	cp $< $@
$(DIST)/run: card/run
	@mkdir -p $(DIST)
	cp $< $@ && chmod 755 $@
# only these files: an update must bring none that a profile's could be replaced by
dist/attune.zip: $(DIST)/q2-attune $(DIST)/q2app $(DIST)/run
	cd dist && rm -f attune.zip && zip -q attune.zip .attune/ $(^:dist/%=%)
	@ls -l $@

check: build/host/check
	./build/host/check
build/host/check: tests/check.c src/serve.c src/attune.h Makefile
	@mkdir -p build/host
	cc $(CFLAGS) -O1 -g -D_GNU_SOURCE -DHOST -fsanitize=address,undefined -Isrc -o $@ tests/check.c src/serve.c

clean:
	rm -rf build dist
.PHONY: all check clean
