{
  nixpkgs ? import<nixpkgs>{},
  oosdk_source ? (import ../default.nix { nixpkgs = nixpkgs; }).src,
  musl ? nixpkgs.callPackage ../musl/default.nix {},
  clang_8 ? nixpkgs.clang_8,
  cmake ? nixpkgs.cmake,
  python3 ? nixpkgs.python3
}:

let
  makeOne = args: (nixpkgs.callPackage ./make-one.nix ({ inherit nixpkgs clang_8 cmake python3; } // args));
in

rec {
  compiler-rt = makeOne {
    name = "ps4-compiler-rt";
    subdir = "compiler-rt";
    flags = "-DCOMPILER_RT_DEFAULT_TARGET_TRIPLE=x86_64-scei-ps4 -DCOMPILER_RT_BAREMETAL_BUILD=YES -DCOMPILER_RT_BUILD_BUILTINS=ON -DCOMPILER_RT_BUILD_CRT=OFF -DCOMPILER_RT_BUILD_SANITIZERS=OFF -DCOMPILER_RT_BUILD_XRAY=OFF -DCOMPILER_RT_BUILD_LIBFUZZER=OFF -DCOMPILER_RT_BUILD_PROFILE=OFF";
  };
  libunwind = makeOne {
    name = "ps4-libunwind";
    subdir = "libunwind";
    flags = "-DLIBUNWIND_USE_COMPILER_RT=YES -DLIBUNWIND_BUILD_32_BITS=NO -DLIBUNWIND_ENABLE_STATIC=ON -DLIBUNWIND_USE_COMPILER_RT=YES -DLIBUNWIND_ENABLE_SHARED=OFF";
    cflags = "-fPIC -DPS4 -D_LIBUNWIND_IS_BAREMETAL=1 -nostdlib -nostdinc -I${oosdk_source}/include -I${musl}/include";
  };
  libcxxabi = makeOne {
    name = "ps4-libcxxabi";
    subdir = "libcxxabi";
    flags = "-DLIBCXXABI_ENABLE_SHARED=NO -DLIBCXXABI_ENABLE_STATIC=YES -DLIBCXXABI_ENABLE_EXCEPTIONS=YES -DLIBCXXABI_USE_COMPILER_RT=YES -DLIBCXXABI_USE_LLVM_UNWINDER=YES -DLIBCXXABI_LIBUNWIND_PATH=${libunwind} -DLIBCXXABI_LIBCXX_INCLUDES='${libunwind.src}/libcxx/include' -DLIBCXXABI_ENABLE_PIC=YES";
    cflags = "-fPIC -DPS4 -D_LIBUNWIND_IS_BAREMETAL=1 -nostdlib -nostdinc -I${oosdk_source}/include -I${musl}/include";
  };
  libcxx = makeOne {
    name = "ps4-libcxx";
    subdir = "libcxx";
    flags = "-DLIBCXX_HAS_MUSL_LIBC=1 -DLIBCXX_HAS_GCC_S_LIB=0 -DLIBCXX_ENABLE_THREADS=1 -DLIBCXX_HAS_THREAD_API_PTHREAD=1 -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_CXX_ABI_INCLUDE_PATHS='${libcxxabi}/include' -DLIBCXX_CXX_ABI_LIBRARY_PATH='${libcxxabi}/lib' -DLIBCXX_ENABLE_STATIC_ABI_LIBRARY=ON -DLIBCXX_ENABLE_SHARED=OFF -DCMAKE_INSTALL_PREFIX=$out";
    #flags = "-DLIBCXX_ENABLE_RTTI=YES -DLIBCXX_HAS_MUSL_LIBC=YES -DLIBCXX_ENABLE_SHARED=NO -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_CXX_ABI_INCLUDE_PATHS=${libcxxabi}/include -DLIBCXX_CXX_ABI_LIBRARY_PATH=${libcxxabi}/lib";
    cflags = "-fPIC -DPS4 -D_LIBUNWIND_IS_BAREMETAL=1 -nostdlib -nostdinc -I${oosdk_source}/include -I${musl}/include";
    do_install = true;
    inherit oosdk_source;
  };
  mergeLibs = { name, libname, libs }: (nixpkgs.stdenv.mkDerivation {
    inherit name;
    phases = [ "installPhase" ];
    installPhase = let
      indices = n: i: if i > n then [] else [i] ++ (indices n (i+1));
      idxs = indices (builtins.length libs) 1;
    in ''
      mkdir -p $out/lib
      ln -s $out/lib/${libname} 0.a
      ${nixpkgs.lib.concatStringsSep "\n" (builtins.map (x: "ln -s ${x.fst.drv}/lib/${x.fst.name} ${builtins.toString x.snd}.a") (nixpkgs.lib.zipLists libs idxs))}
      cat > mri.txt << EOF
      CREATE 0.a
      ${nixpkgs.lib.concatStringsSep "\n" (builtins.map (x: "ADDLIB ${builtins.toString x}.a") idxs)}
      SAVE
      END
      EOF
      cat mri.txt
      ar -M < mri.txt
    '';
  });
}
