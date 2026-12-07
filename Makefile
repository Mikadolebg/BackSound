# PS4 build of BackSound: out/eboot.bin (the app), out/eboot2.bin (the
# service, the app's companion), the param.sfo, and the package. Run
# through build/build.sh, inside the Nix shell that provides
# OO_PS4_TOOLCHAIN, clang 8, ld.lld and PkgTool.Core.

TOOLCHAIN := $(OO_PS4_TOOLCHAIN)
OUT       := out
PKG       := IV0000-BKSN00001_00-BACKSOUND0000000.pkg

CC := clang
LD := ld.lld

# clang -cc1, as the OpenOrbis samples use it, with position-independent
# code for the PIE link, for the PS4's CPU (Jaguar). -cc1 gets none of the
# options the clang driver adds for -O2: the vectorisers are asked for here
# (the resampler's inner loop relies on them).
CFLAGS := -cc1 -triple x86_64-pc-freebsd-elf -target-cpu btver2 -munwind-tables -fuse-init-array -emit-obj \
          -mrelocation-model pic -pic-level 2 -pic-is-pie -O2 -vectorize-loops -vectorize-slp \
          -Wall -Wextra -DBS_PS4 -isystem $(TOOLCHAIN)/include -Icommon -Iapp -Idaemon
LFLAGS := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr -L$(TOOLCHAIN)/lib
# musl's allocator, made safe across libkernel's threads (common/heap_lock.c).
LFLAGS += --wrap=malloc --wrap=calloc --wrap=realloc --wrap=free

# The texts of every language (i18n/), turned into tables at build time.
I18N_DATA := $(OUT)/gen/i18n_data.c
COMMON := common/audio.c common/mp3.c common/tags.c common/wav.c common/flac.c common/ogg.c common/adts.c common/mp4.c common/trace.c common/conf.c common/library.c common/jailbreak.c common/crash.c \
          common/heap_lock.c common/libjbc/jailbreak.c common/libjbc/kernelrw.c common/i18n.c $(I18N_DATA)
APP    := app/main.c app/ui.c app/footer.c app/settings.c app/canvas.c app/font.c app/text.c app/client.c \
          app/service.c app/video.c app/pad.c app/refresh.c app/watch_ps4.c
# The remote control page is served from the service's memory: web/index.html
# turned into a C array at build time.
WEB_PAGE := $(OUT)/gen/web_page.c
DAEMON := daemon/main.c daemon/player.c daemon/source.c daemon/mic.c daemon/server.c daemon/web.c daemon/http.c \
          daemon/ws.c daemon/io.c daemon/json.c daemon/tls.c daemon/upload.c daemon/resample.c \
          daemon/decoder_ps4.c daemon/output_core.c daemon/core.c $(WEB_PAGE)

# Mbed TLS, unpacked by build/build.sh (MBEDTLS=...), for daemon/tls.c. Its
# objects are linked as a library: only those the service uses are kept.
MBEDTLS_SRC_DIRS := library tf-psa-crypto/core tf-psa-crypto/drivers/builtin/src tf-psa-crypto/platform \
                    tf-psa-crypto/utilities tf-psa-crypto/extras
MBEDTLS_INC_DIRS := include library tf-psa-crypto/include tf-psa-crypto/drivers/builtin/include \
                    tf-psa-crypto/drivers/builtin/src tf-psa-crypto/core tf-psa-crypto/platform \
                    tf-psa-crypto/utilities tf-psa-crypto/extras tf-psa-crypto/dispatch
MBEDTLS_FLAGS = $(addprefix -I$(MBEDTLS)/,$(MBEDTLS_INC_DIRS)) \
                -DMBEDTLS_CONFIG_FILE='"tls_config.h"' -DTF_PSA_CRYPTO_CONFIG_FILE='"tls_crypto_config.h"'
MBEDTLS_OBJS = $(patsubst $(MBEDTLS)/%.c,$(OUT)/obj/mbedtls/%.o, \
                 $(foreach d,$(MBEDTLS_SRC_DIRS),$(wildcard $(MBEDTLS)/$(d)/*.c)))

APP_LIBS    := -lc -lkernel -lSceSysmodule -lSceSystemService -lSceUserService -lScePad \
               -lSceVideoOut -lSceFreeType -lSceMusicCoreServerClientJsEx
DAEMON_LIBS := -lc -lkernel -lSceSysmodule -lSceCustomMusicCore -lSceAudiodec -lSceAjm

# Link libraries for imports the toolchain's lack: functions known by their
# NID only, named __PS4_NID_<NID> (build/stubs/). create-fself looks a
# symbol up in the library of its name under $OO_PS4_TOOLCHAIN/lib first:
# it is given a copy of the toolchain, made of links, where ours replace
# the toolchain's.
STUBS   := $(wildcard build/stubs/*.c)
STUB_TC := $(OUT)/toolchain

objs = $(patsubst %.c,$(OUT)/obj/%.o,$(1))
# Every object is rebuilt when any header changes: a few seconds, and no
# object keeps a stale constant.
HEADERS := $(wildcard common/*.h common/libjbc/*.h app/*.h daemon/*.h)

.PHONY: all clean
all: $(OUT)/$(PKG)

$(OUT)/obj/%.o: %.c $(HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $<

# libjbc is kept as published: its two known warnings are not ours to fix.
$(OUT)/obj/common/libjbc/%.o: CFLAGS += -Wno-unused-parameter -Wno-sign-compare

$(OUT)/obj/daemon/tls.o: CFLAGS += $(MBEDTLS_FLAGS)

# Mbed TLS as published, its warnings left to its authors. Its AES-NI code
# needs the compiler's own headers (cpuid.h, wmmintrin.h), which clang -cc1
# does not add: build/shell.nix gives their folder in CLANG_HEADERS.
$(OUT)/obj/mbedtls/%.o: $(MBEDTLS)/%.c daemon/tls_config.h daemon/tls_crypto_config.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -w $(MBEDTLS_FLAGS) -isystem $(CLANG_HEADERS) -o $@ $<

$(WEB_PAGE): web/index.html tools/embed_web.py
	@mkdir -p $(dir $@)
	python3 tools/embed_web.py web/index.html $@

# Made again when a source may use a new key: the build stops on a key
# English lacks.
$(I18N_DATA): $(wildcard i18n/*.json) tools/i18n.py $(wildcard app/*.c) web/index.html
	@mkdir -p $(dir $@)
	python3 tools/i18n.py c $@

$(OUT)/eboot.bin: $(call objs,$(COMMON) $(APP))
	$(LD) -o $(OUT)/app.elf $^ $(LFLAGS) $(APP_LIBS) $(TOOLCHAIN)/lib/crt1.o
	$(TOOLCHAIN)/bin/linux/create-fself -in=$(OUT)/app.elf -out=$(OUT)/app.oelf -eboot=$@ --paid 0x3800000000000011

$(STUB_TC)/.stamp: $(STUBS)
	mkdir -p $(STUB_TC)/lib
	for e in $(TOOLCHAIN)/*; do [ "$${e##*/}" = lib ] || ln -sfn $$e $(STUB_TC)/; done
	for f in $(TOOLCHAIN)/lib/*; do ln -sfn $$f $(STUB_TC)/lib/; done
	for s in $(STUBS); do \
	    lib=$(STUB_TC)/lib/$$(basename $$s .c).so; \
	    unlink $$lib; \
	    $(CC) -target x86_64-pc-linux-gnu -fPIC -shared -nostdlib -o $$lib $$s || exit 1; \
	done
	touch $@

$(OUT)/eboot2.bin: $(call objs,$(COMMON) $(DAEMON)) $(MBEDTLS_OBJS) $(STUB_TC)/.stamp
	$(LD) -o $(OUT)/daemon.elf $(call objs,$(COMMON) $(DAEMON)) --start-lib $(MBEDTLS_OBJS) --end-lib \
	      -L$(STUB_TC)/lib $(LFLAGS) $(DAEMON_LIBS) $(TOOLCHAIN)/lib/crt1.o
	OO_PS4_TOOLCHAIN=$(abspath $(STUB_TC)) $(TOOLCHAIN)/bin/linux/create-fself -in=$(OUT)/daemon.elf \
	      -out=$(OUT)/daemon.oelf -eboot=$@ --paid 0x3800000000000011

$(OUT)/param.sfo: tools/make_sfo.py
	@mkdir -p $(OUT)
	python3 tools/make_sfo.py $@

# Modules every OpenOrbis package carries, taken from the toolchain.
$(OUT)/sce_module/%.prx:
	@mkdir -p $(dir $@)
	cp $(TOOLCHAIN)/src/modules/$*/$*.prx $@

$(OUT)/right.sprx:
	@mkdir -p $(OUT)
	cp $(TOOLCHAIN)/src/modules/right/right.sprx $@

# PkgTool refuses to overwrite a package.
$(OUT)/$(PKG): pkg/pkg.gp4 pkg/sce_sys/icon0.png $(OUT)/eboot.bin $(OUT)/eboot2.bin $(OUT)/param.sfo \
               $(OUT)/sce_module/libc.prx $(OUT)/sce_module/libSceFios2.prx $(OUT)/right.sprx
	rm -f $@
	PkgTool.Core pkg_build pkg/pkg.gp4 $(OUT)

clean:
	rm -rf $(OUT)
