#!/usr/bin/env bash
# Builds this copy of BackSound. Linux or WSL; on Windows use build.bat.
#
#   build/build.sh                  the package, in out/
#   build/build.sh test             host tests (system gcc; AddressSanitizer,
#                                   UBSan, then ThreadSanitizer for the
#                                   threaded parts)
#   build/build.sh render           host renders of every screen, in
#                                   out/renders/ (needs build/fonts/, see
#                                   README.md)
#   build/build.sh save-toolchain   saves the toolchain's Nix store paths in
#                                   build/toolchain/ (about 5 GB), for builds
#                                   without network on another machine
#   build/build.sh fuzz [seconds]   libFuzzer on the audio file readers
#                                   (tests/fuzz_audio.c), 60 s by default
#
# What is missing (nix-portable, nixpkgs, the toolchain sources) is fetched
# once; after that, the Nix store of this machine keeps the toolchain.
set -euo pipefail

BUILD_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$BUILD_DIR")"
. "$BUILD_DIR/pins.env"
TOOLCHAIN="$BUILD_DIR/toolchain"
NP="$TOOLCHAIN/nix-portable-$NIX_PORTABLE_VERSION"
STORE_EXPORT="$TOOLCHAIN/nix-store.export"
STORE_PATHS="$TOOLCHAIN/nix-store.paths"
# Derived, safe to delete: unpacked nixpkgs and Mbed TLS, the compiled copy
# of ROOT, the host test binaries.
CACHE="${BACKSOUND_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/backsound}"
NIXPKGS="$CACHE/nixpkgs-$NIXPKGS_REV"
MBEDTLS="$CACHE/mbedtls-$MBEDTLS_VERSION"
# Mbed TLS's sources and headers, relative to MBEDTLS (as the Makefile).
MBEDTLS_SRC_DIRS="library tf-psa-crypto/core tf-psa-crypto/drivers/builtin/src tf-psa-crypto/platform
                  tf-psa-crypto/utilities tf-psa-crypto/extras"
MBEDTLS_INC_DIRS="include library tf-psa-crypto/include tf-psa-crypto/drivers/builtin/include
                  tf-psa-crypto/drivers/builtin/src tf-psa-crypto/core tf-psa-crypto/platform
                  tf-psa-crypto/utilities tf-psa-crypto/extras tf-psa-crypto/dispatch"
WORK="$CACHE/work/$(printf '%s' "$ROOT" | sha256sum | cut -c1-12)"
PKG=IV0000-BKSN00001_00-BACKSOUND0000000.pkg

die()
{
    echo "build: $*" >&2
    exit 1
}

need_tools()
{
    local tool
    for tool in "$@"; do
        command -v "$tool" >/dev/null 2>&1 || die "missing tool '$tool' (install it in this Linux/WSL system)"
    done
}

# local_or_fetch URL FILE SHA256: keeps FILE if it is there with the right
# checksum, otherwise downloads it. Never keeps a file with a wrong checksum.
local_or_fetch()
{
    local url=$1 file=$2 sum=$3
    if [ -f "$file" ]; then
        echo "$sum  $file" | sha256sum -c --status && return 0
        echo "== $file does not match build/pins.env: downloading it again"
    fi
    need_tools curl
    echo "== download $url"
    mkdir -p "$(dirname "$file")"
    curl -fL --retry 3 -o "$file.part" "$url" || die "download failed: $url"
    if ! echo "$sum  $file.part" | sha256sum -c --status; then
        rm -f "$file.part"
        die "checksum mismatch for $url (expected $sum)"
    fi
    mv -f "$file.part" "$file"
}

# nix-portable and nixpkgs come from build/toolchain/. nixpkgs is unpacked
# once and passed as a local path: given as a URL, Nix would check it again
# online whenever its tarball cache expires.
prepare_nix()
{
    local_or_fetch \
        "https://github.com/DavHau/nix-portable/releases/download/$NIX_PORTABLE_VERSION/nix-portable-x86_64" \
        "$NP" "$NIX_PORTABLE_SHA256"
    chmod +x "$NP"
    local archive="$TOOLCHAIN/nixpkgs-$NIXPKGS_REV.tar.gz"
    local_or_fetch "https://github.com/NixOS/nixpkgs/archive/$NIXPKGS_REV.tar.gz" \
        "$archive" "$NIXPKGS_SHA256"
    if [ ! -f "$NIXPKGS/default.nix" ]; then
        echo "== unpack nixpkgs"
        rm -rf "$NIXPKGS.part"
        mkdir -p "$NIXPKGS.part"
        tar -xzf "$archive" -C "$NIXPKGS.part" --strip-components=1 || die "cannot unpack $archive"
        mv "$NIXPKGS.part" "$NIXPKGS"
    fi
    # A saved toolchain is imported when the Nix store lacks part of it.
    if [ -f "$STORE_EXPORT" ] && [ -f "$STORE_PATHS" ] \
       && ! xargs "$NP" nix-store --check-validity < "$STORE_PATHS" 2>/dev/null; then
        echo "== import the saved toolchain"
        "$NP" nix-store --import < "$STORE_EXPORT" >/dev/null || die "cannot import $STORE_EXPORT"
    fi
}

# Mbed TLS from build/toolchain/, unpacked once into the cache.
prepare_mbedtls()
{
    need_tools bzip2
    local archive="$TOOLCHAIN/mbedtls-$MBEDTLS_VERSION.tar.bz2"
    local_or_fetch "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$MBEDTLS_VERSION/mbedtls-$MBEDTLS_VERSION.tar.bz2" \
        "$archive" "$MBEDTLS_SHA256"
    if [ ! -f "$MBEDTLS/include/mbedtls/ssl.h" ]; then
        echo "== unpack Mbed TLS $MBEDTLS_VERSION"
        rm -rf "$MBEDTLS.part"
        mkdir -p "$MBEDTLS.part"
        tar -xjf "$archive" -C "$MBEDTLS.part" --strip-components=1 || die "cannot unpack $archive"
        mv "$MBEDTLS.part" "$MBEDTLS"
    fi
}

# Copies ROOT to WORK on the Linux filesystem (building on a Windows drive
# is slow, and PkgTool fails there). out/ stays in WORK between runs, so
# builds are incremental.
sync_work()
{
    mkdir -p "$WORK"
    local local_excludes=()
    if [ -f "$ROOT/.git/info/exclude" ]; then
        local_excludes=(--exclude-from="$ROOT/.git/info/exclude")
    fi
    rsync -a --delete \
        "${local_excludes[@]}" \
        --exclude '.git' \
        --exclude '/build/toolchain' \
        --exclude '/build/fonts' \
        --exclude '/out' \
        "$ROOT/" "$WORK/"
    # Nix hashes the files it imports from build/ with their execute bit,
    # and a Windows drive shows every file as executable: without this, a
    # copy on a Windows drive and a Linux clone would evaluate to different
    # toolchains.
    find "$WORK/build" -type f -exec chmod 644 {} +
}

# nix_shell COMMAND: runs COMMAND in WORK with the tools of shell.nix.
# (nix-portable ignores an exported NIX_PATH: nixpkgs is passed with -I.)
nix_shell()
{
    (cd "$WORK" && "$NP" nix-shell -I "nixpkgs=$NIXPKGS" build/shell.nix --run "$1")
}

prepare()
{
    need_tools rsync sha256sum tar xargs
    echo "== project: $ROOT"
    echo "== build copy: $WORK"
    prepare_nix
    prepare_mbedtls
    sync_work
}

build()
{
    prepare
    nix_shell "make -j$(nproc) MBEDTLS=$MBEDTLS"
    mkdir -p "$ROOT/out"
    # The ELF files (with symbols) place the addresses of a crash report.
    cp -f "$WORK/out/eboot.bin" "$WORK/out/eboot2.bin" "$WORK/out/app.elf" "$WORK/out/daemon.elf" \
        "$WORK/out/$PKG" "$ROOT/out/"
    sha256sum "$ROOT/out/$PKG"
    echo "== OK: $ROOT/out/$PKG"
}

# The host tests: each one, the sources it needs (paths from ROOT).
TESTS=(
    "test_mp3:tests/test_mp3.c common/mp3.c common/tags.c"
    "test_audio:tests/test_audio.c common/audio.c common/mp3.c common/tags.c common/wav.c common/flac.c common/ogg.c common/adts.c common/mp4.c"
    "test_resample:tests/test_resample.c daemon/resample.c"
    "test_output:tests/test_output.c daemon/output_core.c common/trace.c tests/fake_custom_music_core.c"
    "test_library:tests/test_library.c common/library.c common/audio.c common/mp3.c common/tags.c common/wav.c common/flac.c common/ogg.c common/adts.c common/mp4.c common/conf.c"
    "test_refresh:tests/test_refresh.c app/refresh.c"
    "test_ui:tests/test_ui.c app/ui.c app/footer.c app/settings.c app/canvas.c common/library.c common/audio.c common/mp3.c common/tags.c common/wav.c common/flac.c common/ogg.c common/adts.c common/mp4.c common/conf.c common/i18n.c @i18n_data.c tests/fake_font.c"
    "test_player:tests/test_player.c daemon/player.c daemon/source.c daemon/mic.c daemon/resample.c common/library.c common/audio.c common/mp3.c common/tags.c common/wav.c common/flac.c common/ogg.c common/adts.c common/mp4.c common/trace.c tests/fake_decoder.c tests/fake_output.c"
    "test_server:tests/test_server.c daemon/server.c daemon/player.c daemon/source.c daemon/mic.c daemon/resample.c common/library.c common/audio.c common/mp3.c common/tags.c common/wav.c common/flac.c common/ogg.c common/adts.c common/mp4.c common/trace.c app/client.c tests/fake_decoder.c tests/fake_output.c"
    "test_heap_lock:tests/test_heap_lock.c common/heap_lock.c"
    "test_web:tests/test_web.c tests/tls_client.c daemon/web.c daemon/http.c daemon/ws.c daemon/io.c daemon/json.c daemon/tls.c daemon/upload.c daemon/player.c daemon/source.c daemon/mic.c daemon/resample.c common/library.c common/audio.c common/mp3.c common/tags.c common/wav.c common/flac.c common/ogg.c common/adts.c common/mp4.c common/conf.c common/trace.c common/i18n.c tests/fake_decoder.c tests/fake_output.c @web_page.c @i18n_data.c +mbedtls"
    "test_tls:tests/test_tls.c tests/tls_client.c daemon/tls.c common/trace.c +mbedtls"
    "test_mic:tests/test_mic.c daemon/mic.c common/trace.c"
    "test_i18n:tests/test_i18n.c common/i18n.c tests/fake_i18n_data.c"
    "test_i18n_data:tests/test_i18n_data.c common/i18n.c @i18n_data.c"
    "test_text:tests/test_text.c app/text.c"
)
THREADED="test_player test_server test_heap_lock test_web test_tls"

# Mbed TLS for the host tests, built once per sanitizer and configuration:
# prints the library's path.
host_mbedtls()
{
    local san=$1 out=$2 inc=$3
    local tag
    tag=$(cat "$ROOT/daemon/tls_config.h" "$ROOT/daemon/tls_crypto_config.h" "$ROOT/tests/tls_test_config.h" |
          sha256sum | cut -c1-12)
    local lib="$out/mbedtls-$MBEDTLS_VERSION-${san//,/-}-$tag.a"
    if [ ! -f "$lib" ]; then
        local obj="$lib.obj" dir
        rm -rf "$obj"
        mkdir -p "$obj"
        for dir in $MBEDTLS_SRC_DIRS; do
            printf '%s\n' "$MBEDTLS/$dir"/*.c
        done | MBEDTLS_CFLAGS="-std=gnu11 -g -O1 -fno-omit-frame-pointer -fsanitize=$san $inc" \
            xargs -P "$(nproc)" -I{} sh -c 'gcc $MBEDTLS_CFLAGS -c "$1" -o "$2/$(basename "$1" .c).o"' _ {} "$obj" ||
            die "Mbed TLS does not build"
        ar rcs "$lib" "$obj"/*.o
        rm -rf "$obj"
    fi
    echo "$lib"
}

host_tests()
{
    need_tools gcc python3 sha256sum tar xargs ar
    prepare_mbedtls
    local out="$CACHE/tests" failed=0 entry name srcs src flags dir
    mkdir -p "$out"
    # Words of an unquoted expansion: the quotes reach gcc as they are.
    local mbed_inc='-DMBEDTLS_CONFIG_FILE="tls_test_config.h" -DTF_PSA_CRYPTO_CONFIG_FILE="tls_crypto_config.h"'
    mbed_inc+=" -I$ROOT/daemon -I$ROOT/tests"
    for dir in $MBEDTLS_INC_DIRS; do mbed_inc+=" -I$MBEDTLS/$dir"; done
    # Sources marked @ are generated, in $out; +mbedtls is Mbed TLS.
    python3 "$ROOT/tools/embed_web.py" "$ROOT/web/index.html" "$out/web_page.c"
    python3 "$ROOT/tools/i18n.py" c "$out/i18n_data.c" || die "the texts do not build (i18n/)"
    # AddressSanitizer needs a fixed address layout under WSL.
    local run=()
    command -v setarch >/dev/null && run=(setarch "$(uname -m)" -R)
    local base="-std=gnu11 -g -O1 -Wall -Wextra -Werror -fno-omit-frame-pointer -I$ROOT/common -I$ROOT/daemon -I$ROOT/app -I$ROOT/tests"
    for san in address,undefined thread; do
        local mbed_lib
        mbed_lib=$(host_mbedtls "$san" "$out" "$mbed_inc")
        for entry in "${TESTS[@]}"; do
            name=${entry%%:*}
            [ "$san" = thread ] && [[ " $THREADED " != *" $name "* ]] && continue
            srcs=()
            for src in ${entry#*:}; do
                case $src in
                    @*) srcs+=("$out/${src#@}") ;;
                    +mbedtls) srcs+=("$mbed_lib") ;;
                    *) srcs+=("$ROOT/$src") ;;
                esac
            done
            flags="$base $mbed_inc -fsanitize=$san"
            echo "== $name ($san)"
            # shellcheck disable=SC2086
            if ! gcc $flags -o "$out/$name" "${srcs[@]}" -lm -lpthread; then
                failed=1
                continue
            fi
            "${run[@]}" "$out/$name" "$ROOT/tests/data" || failed=1
        done
    done
    [ "$failed" = 0 ] || die "host tests failed"
    echo "== host tests OK"
}

render()
{
    [ -f "$ROOT/build/fonts/SST-Roman.otf" ] || die "build/fonts/ lacks the console fonts (README.md)"
    need_tools python3
    prepare
    python3 "$ROOT/tools/i18n.py" c "$CACHE/render_i18n.c" || die "the texts do not build (i18n/)"
    mkdir -p "$ROOT/out/renders"
    rm -f "$ROOT/out/renders"/*.png
    local args=""
    [ "${1:-}" = "--full" ] && args="--full"
    (cd "$WORK" && "$NP" nix-shell -I "nixpkgs=$NIXPKGS" -p freetype.dev pkg-config gcc --run "
        set -e
        gcc -std=gnu11 -O2 -Wall -Wextra -Werror -Icommon -Iapp \$(pkg-config --cflags freetype2) \
            -o $CACHE/render tools/render/render.c app/ui.c app/footer.c app/settings.c app/canvas.c app/font.c \
            app/text.c common/library.c common/audio.c common/mp3.c common/tags.c common/wav.c common/flac.c common/ogg.c common/adts.c common/mp4.c common/i18n.c $CACHE/render_i18n.c \
            \$(pkg-config --libs freetype2) -lm
        $CACHE/render '$ROOT/build/fonts' '$ROOT/out/renders' $args")
    echo "== renders: $ROOT/out/renders ($(ls "$ROOT/out/renders" | wc -l) images)"
}

# The derivations the build environment is made of: build/shell.nix, plus
# nixpkgs' bashInteractive that nix-shell runs.
toolchain_drvs()
{
    { (cd "$WORK" && "$NP" nix-instantiate -I "nixpkgs=$NIXPKGS" build/shell.nix) \
        && "$NP" nix-instantiate -I "nixpkgs=$NIXPKGS" '<nixpkgs>' -A bashInteractive; } \
        2>/dev/null || die "cannot evaluate build/shell.nix"
}

# Saves into build/toolchain/ everything needed to recreate the build
# environment without network access: the derivations, their sources and
# every output present in the Nix store.
save_toolchain()
{
    prepare
    local drvs
    drvs=$(toolchain_drvs)
    # shellcheck disable=SC2086
    "$NP" nix-store -qR --include-outputs $drvs > "$STORE_PATHS.part" || die "cannot list the toolchain"
    echo "== save $(wc -l < "$STORE_PATHS.part") Nix store paths (several GB)"
    # shellcheck disable=SC2046
    "$NP" nix-store --export $(cat "$STORE_PATHS.part") > "$STORE_EXPORT.part" || die "export failed"
    mv -f "$STORE_EXPORT.part" "$STORE_EXPORT"
    mv -f "$STORE_PATHS.part" "$STORE_PATHS"
    echo "== saved: $STORE_EXPORT ($(du -h "$STORE_EXPORT" | cut -f1))"
}

# libFuzzer on the readers of every format and the converter to 48 kHz
# (tests/fuzz_audio.c), from the test files and what earlier runs found,
# for $1 seconds (60 by default).
fuzz()
{
    need_tools clang
    local out="$CACHE/fuzz" seconds=${1:-60}
    mkdir -p "$out/corpus"
    clang -std=gnu11 -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined \
        -I"$ROOT/common" -I"$ROOT/daemon" -o "$out/fuzz_audio" "$ROOT/tests/fuzz_audio.c" \
        "$ROOT"/common/{audio,mp3,tags,wav,flac,ogg,adts,mp4}.c "$ROOT/daemon/resample.c" -lm ||
        die "the fuzzer does not build"
    cp -n "$ROOT"/tests/data/*.{mp3,mp2,wav,flac,ogg,opus,aac,m4a} "$out/corpus/"
    local run=()
    command -v setarch >/dev/null && run=(setarch "$(uname -m)" -R)
    (cd "$out" && "${run[@]}" ./fuzz_audio -max_total_time="$seconds" -max_len=262144 -print_final_stats=1 corpus) ||
        die "the fuzzer found a fault (its input is in $out)"
}

case "$*" in
    "") build ;;
    test) host_tests ;;
    render) render ;;
    "render --full") render --full ;;
    save-toolchain) save_toolchain ;;
    fuzz | "fuzz "*) fuzz "${2:-}" ;;
    *) die "usage: $0 [test | render [--full] | save-toolchain | fuzz [seconds]]" ;;
esac
