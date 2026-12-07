{ nixpkgs ? import<nixpkgs>{} }:

# Build environment: the OpenOrbis PS4 toolchain built from pinned sources
# (openorbis/), clang 8, ld.lld and PkgTool. Use it through build/build.sh,
# which pins nixpkgs (build/pins.env): a plain `nix-shell` would take
# whatever nixpkgs the machine has.

(import ./openorbis/oosdk_use_github.nix { inherit nixpkgs; }).overrideAttrs (o: {
  # clang 8's own headers (cpuid.h, wmmintrin.h), for Mbed TLS's AES-NI
  # code: clang -cc1 does not add them, and Nix keeps them in clang's lib
  # output.
  CLANG_HEADERS = "${nixpkgs.clang_8.cc.lib}/lib/clang/${nixpkgs.clang_8.cc.version}/include";
})
