{
  nixpkgs ? import<nixpkgs>{},
  stdenv ? nixpkgs.stdenv,
}:

stdenv.mkDerivation {
  name = "ps4-musl";
  src = nixpkgs.fetchFromGitHub {
    owner = "OpenOrbis";
    repo = "musl";
    rev = "fc00ecfcaa350524199d927d0276c1e0718f6b7a";
    sha256 = "0zj918b1bp5h3lmps9g5vs9gxlc18cqjlx74ii4rzwpk4dizbadp";
  };
  patches = [ ./Makefile.patch ];
  CFLAGS = [ "-DPS4" ];
  configureFlags = [ "--target=x86_64-scei-ps4" "--disable-shared" "--enable-static" ];
  enableParallelBuilding = true;
  fixupPhase = "";
}
