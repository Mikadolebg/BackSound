{
  nixpkgs ? import<nixpkgs>{},
  makeWrapper ? nixpkgs.makeWrapper,
  stdenv ? nixpkgs.stdenv,
  stdenvNoCC ? nixpkgs.stdenvNoCC,
  go ? nixpkgs.go,
  python3 ? nixpkgs.python3,
  musl ? nixpkgs.callPackage ./musl/default.nix {},
  clang_8 ? nixpkgs.clang_8,
  llvm-libs ? null,
  ps4-tools ? import ./tools.nix { inherit nixpkgs stdenvNoCC go; },
  ps4-stubs ? import ./lib-doc.nix { inherit nixpkgs stdenvNoCC python3; },
  pkgtool ? nixpkgs.callPackage ./LibOrbisPkg.nix {},
  busybox ? nixpkgs.busybox,
  lld_10 ? nixpkgs.lld_10,
}:

let
  get-llvm-libs = src: if llvm-libs != null then llvm-libs else import ./llvm/default.nix { inherit nixpkgs clang_8 musl; oosdk_source = src; };
  ps4-libc-bin = src: (get-llvm-libs src).mergeLibs {
    name = "ps4-libc-bin";
    libname = "libc.a";
    libs = [
      { drv = musl; name = "libc.a"; }
      { drv = (get-llvm-libs src).compiler-rt; name = "linux/libclang_rt.builtins-x86_64.a"; }
    ];
  };
  ps4-libcxx-bin = src: (get-llvm-libs src).mergeLibs {
    name = "ps4-libcxx-bin";
    libname = "libc++.a";
    libs = [
      { drv = (get-llvm-libs src).libunwind; name = "libunwind.a"; }
      { drv = (get-llvm-libs src).libcxxabi; name = "libc++abi.a"; }
      { drv = (get-llvm-libs src).libcxx; name = "libc++.a"; }
    ];
  };
  # XXX: temporary hack until https://github.com/NixOS/nixpkgs/issues/148627 is resolved
  # should replace with proper wrapper once fixed
  wrapClang = clang-wrapper: clang: nixpkgs.stdenvNoCC.mkDerivation {
    name = "ps4-clang-wrapper";
    phases = [ "installPhase" ];
    installPhase = let
      wrap1 = which: ''
        mkdir -p $out/bin
        cat > $out/bin/${which} << EOF
        #!${busybox}/bin/ash
        if echo " \$@ " | ${busybox}/bin/grep -q " -cc1 "
        then exec ${clang}/bin/${which} -cc1 $(${busybox}/bin/cat ${clang-wrapper}/nix-support/cc-cflags | ${busybox}/bin/grep -o '\-resource-dir=\([^ ]*\)' | ${busybox}/bin/sed 's/-resource-dir=\([^ ]*\)/-internal-isystem \1\/include/') "\$@"
        else exec ${clang}/bin/${which} $(${busybox}/bin/cat ${clang-wrapper}/nix-support/cc-cflags) "\$@"
        fi
        EOF
        chmod +x $out/bin/${which}
      '';
    in (wrap1 "clang") + (wrap1 "clang++");
  };
in

stdenv.mkDerivation rec {
  name = "OpenOrbis-PS4-Toolchain";
  src = nixpkgs.fetchFromGitHub {
    owner = "OpenOrbis";
    repo = "OpenOrbis-PS4-Toolchain";
    rev = "8d15743d3c4deb5fb80ffc668ff2f8eced24b1a3";
    sha256 = "01cw284rpy8z7wkg8b67ks9d42bn4q4n2x6qg0m6xrmda99kmcgm";
  };
  buildInputs = [ makeWrapper ];
  phases = [ "buildPhase" "installPhase" ];
  buildPhase = ''
    echo 'building crtlib.o'
    as $src/src/crt/crtlib.S -o crtlib.o
    mkdir libs
    for i in ${ps4-stubs}/*.c
    do
      if [[ "$(basename "$i" .c)" != libc ]]
      then
        echo "building $(basename "$i" .c) stub"
        gcc -shared -nostdlib -ffreestanding "$i" -o libs/"$(basename "$i" .c).so"
      fi
    done
  '';
  installPhase = ''
    set +x
    mkdir -p $out/bin
    cp -r $src $out/toolchain
    chmod -R +w $out/toolchain
    cp libs/* $out/toolchain/lib
    ln -s ${musl}/lib/crt1.o $out/toolchain/lib
    ln -s ${musl}/lib/crt_dyn.o $out/toolchain/lib
    ln -s ${ps4-libc-bin src}/lib/libc.a $out/toolchain/lib
    ln -s ${ps4-libcxx-bin src}/lib/libc++.a $out/toolchain/lib
    cp crtlib.o $out/toolchain/lib
    ( cd ${musl}/include; tar -cf - *; ) | ( cd $out/toolchain/include; tar -xf -; )
    ( cd ${(get-llvm-libs src).libcxx}/include; tar -cf - *; ) | ( cd $out/toolchain/include; tar -xf -; )
    ln -s ${ps4-tools.create-fself}/bin/create-fself $out/toolchain/bin/linux
    ln -s ${ps4-tools.create-gp4}/bin/create-gp4 $out/toolchain/bin/linux
    ln -s ${ps4-tools.readoelf}/bin/readoelf $out/toolchain/bin/linux
    ln -s ${pkgtool}/bin/PkgTool.Core $out/toolchain/bin/linux
    makeWrapper $out/toolchain/bin/linux/create-fself $out/bin/create-fself --set-default OO_PS4_TOOLCHAIN $out/toolchain
    makeWrapper $out/toolchain/bin/linux/create-gp4 $out/bin/create-gp4 --set-default OO_PS4_TOOLCHAIN $out/toolchain
    makeWrapper $out/toolchain/bin/linux/readoelf $out/bin/readoelf --set-default OO_PS4_TOOLCHAIN $out/toolchain
    makeWrapper ${nixpkgs.gnumake}/bin/make $out/bin/oo-ps4-make --set-default OO_PS4_TOOLCHAIN $out/toolchain --suffix PATH : ${nixpkgs.lib.makeBinPath [ (wrapClang clang_8 clang_8.cc) clang_8 lld_10 ]}
    for i in $out/toolchain/src/modules/*/
    do ( cd "$i"; $out/bin/oo-ps4-make; )
    done
    for i in $out/toolchain/samples/*/; do (
      cd "$i"
      if [[ -d sce_module ]] && ! [[ -f sce_module/libc.prx ]]; then ln $out/toolchain/src/modules/libc/libc.prx sce_module/libc.prx; fi
      if [[ -d sce_module ]] && ! [[ -f sce_module/libSceFios2.prx ]]; then ln $out/toolchain/src/modules/libSceFios2/libSceFios2.prx sce_module/libSceFios2.prx; fi
      if [[ -d sce_sys/about ]] && ! [[ -f sce_sys/about/right.sprx ]]; then ln $out/toolchain/src/modules/right/right.sprx sce_sys/about/right.sprx; fi
    ); done
    cat > $out/bin/oo-ps4-toolchain << EOF
    #!${busybox}/bin/tail +2
    $out/toolchain
    EOF
    chmod +x $out/bin/oo-ps4-toolchain
    mkdir -p $out/nix-support
    echo "export OO_PS4_TOOLCHAIN=$out/toolchain" > $out/nix-support/setup-hook
  '';
}
