{
  nixpkgs ? import<nixpkgs>{},
  oosdk_source ? (throw "No OOSDK source provided"),
  clang_8 ? nixpkgs.clang_8,
  cmake ? nixpkgs.cmake,
  python3 ? nixpkgs.python3,
  cflags ? "-fPIC -DPS4 -D_LIBUNWIND_IS_BAREMETAL=1",
  name,
  subdir,
  flags,
  do_install ? false
}:

nixpkgs.stdenvNoCC.mkDerivation {
  name = name;
  src = nixpkgs.fetchFromGitHub {
    owner = "OpenOrbis";
    repo = "llvm-project";
    rev = "83e2569f0c062d980ae142d8dc583f6b8733be35";
    sha256 = "0y43b0453sqwc4s0dnzag4lxdyamy6bp6a5h5nnvg2pdaq7i1vjx";
  };
  CFLAGS = cflags;
  CXXFLAGS = cflags;
  buildInputs = [ clang_8 cmake python3 ];
  phases = [ "unpackPhase" "buildPhase" "installPhase" ];
  buildPhase = ''
    export CC=clang CXX=clang++
    export LLVM_PATH="$PWD"
    (
    cd ${subdir}
    mkdir build
    cd build
    cmake -DLLVM_PATH="$LLVM_PATH" ${flags} ..
    make -j $NIX_BUILD_CORES
    )
  '';
  installPhase = ''
    mkdir -p $out
    ${if do_install then ''
      (
      cd ${subdir}/build
      make install
      )
    ''else ''
      cp -rv ${subdir}/include $out/include
      cp -rv ${subdir}/build/lib $out/lib
    ''}
  '';
  enableParallelBuilding = true;
}
