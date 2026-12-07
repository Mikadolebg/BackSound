{ nixpkgs ? import<nixpkgs>{} }:

# OpenOrbis SDK built from GitHub-pinned sources (oo_nixos/). The author's
# own oosdk_use.nix fetches from local checkouts that are not distributed.
#
# The toolchain is pinned to 6bdc88a, the revision ps4-hamachi builds
# with, so that a machine building both keeps one toolchain.

let
  oosdk = (import ./oo_nixos/default.nix {}).overrideAttrs (o: {
    src = nixpkgs.fetchFromGitHub {
      owner = "OpenOrbis";
      repo = "OpenOrbis-PS4-Toolchain";
      rev = "6bdc88abeef3cec4808ff0ddcdeeb8d367bb10b3";
      sha256 = "0hpr8wdlx605qz1j475f15rmm8gp6f0s6cvgg9mkn5qanclfy3db";
    };
  });
in

nixpkgs.stdenvNoCC.mkDerivation {
  name = "oo_toolchain_use";
  buildInputs = [
    oosdk
    (import ./oo_nixos/LibOrbisPkg.nix {})
    nixpkgs.clang_8.cc
    nixpkgs.lld
    nixpkgs.gdb
  ];
}
