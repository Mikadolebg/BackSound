{
  nixpkgs ? import<nixpkgs>{},
  stdenvNoCC ? nixpkgs.stdenvNoCC,
  python3 ? nixpkgs.python3
}:

stdenvNoCC.mkDerivation {
  name = "ps4-library-stubs";
  src = nixpkgs.fetchFromGitHub {
    owner = "OpenOrbis";
    repo = "orbis-lib-gen";
    rev = "310dcba1f99b180a9361cc88e6352eeeca482a76";
    sha256 = "143qwdk7pfbjj9y1nxr7cdhsl62a2sakzrjwy4by5p00baddrsaw";
  };
  doc = nixpkgs.fetchFromGitHub {
    owner = "idc";
    repo = "ps4libdoc";
    rev = "62d172c83a819234a8bf61a89c10ae781669a67b";
    sha256 = "12lg62c6cwbh30jii0arh42f2vl2qnrfbfkn1kv57n3mfbm5k3ka";
  };
  buildInputs = [ python3 ];
  buildPhase = ''
    python3 generate.py $doc/system/common/lib
  '';
  installPhase = ''
    mv build $out
  '';
}
