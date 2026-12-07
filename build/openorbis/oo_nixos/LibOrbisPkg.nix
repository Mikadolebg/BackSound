{
  pkgs ? import<nixpkgs>{},
  mono ? pkgs.mono
}:

with pkgs;

stdenv.mkDerivation {
  name = "PkgTool";
  src = fetchFromGitHub {
    owner = "maxton";
    repo = "LibOrbisPkg";
    rev = "643477263b2644e0803e0f58b8726ea4e3f3b7d4";
    sha256 = "0mkdl32p5q5j3hq2ijdb5585z08ia3kv40lf879lncmrjv56s29w";
  };
  buildInputs = [ mono makeWrapper ];
  phases = [ "buildPhase" "installPhase" ];
  buildPhase = ''
    cp -r $src src
    chmod -R +w src
    xbuild src/PkgEditor/PkgEditor.csproj
    xbuild src/PkgTool/PkgTool.csproj
    mv src/PkgTool/bin/Debug/LibOrbisPkg.dll .
    mv src/PkgEditor/bin/Debug/PkgEditor.exe .
    mv src/PkgTool/bin/Debug/PkgTool.exe .
    rm -rf src
  '';
  installPhase = ''
    mkdir -p $out/share
    cp PkgEditor.exe PkgTool.exe LibOrbisPkg.dll $out/share
    makeWrapper ${mono}/bin/mono $out/bin/PkgEditor --add-flags $out/share/PkgEditor.exe
    makeWrapper ${mono}/bin/mono $out/bin/PkgTool --add-flags $out/share/PkgTool.exe
    ln -s PkgTool $out/bin/PkgTool.Core
  '';
}
