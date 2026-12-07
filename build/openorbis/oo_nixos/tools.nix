{
  nixpkgs ? import<nixpkgs>{},
  stdenvNoCC ? nixpkgs.stdenvNoCC,
  go ? nixpkgs.go
}:

let
  makeTool = name: src: stdenvNoCC.mkDerivation {
    name = "ps4-"+name;
    src = src;
    buildInputs = [ go ];
    buildPhase = ''
      export GOCACHE="$PWD/cache"
      (
      cd cmd/${name}
      if [[ -f go-linux.mod ]]
      then go build -modfile go-linux.mod -o ${name}
      else go build -o ${name}
      fi
      )
    '';
    installPhase = ''
      mkdir -p $out/bin
      cp cmd/${name}/${name} $out/bin/${name}
    '';
  };
in

{
  create-fself = makeTool "create-fself" (nixpkgs.fetchFromGitHub {
    owner = "OpenOrbis";
    repo = "create-fself";
    rev = "30d2e10507f55124cf21e85e19825482e4f93c87";
    sha256 = "0dgkbnmgp2jawfxpvmhlsb5hqzbc8j4x1azajgw4a6a4hm3y45hl";
  });
  create-gp4 = makeTool "create-gp4" (nixpkgs.fetchFromGitHub {
    owner = "OpenOrbis";
    repo = "create-gp4";
    rev = "bf8e66e9e9bdd92e41e1697893bc8098a151fa24";
    sha256 = "1dpyj16q1ixw09sw1isjcssn2i626cm48bl6j4x8jwrlpgmyha2s";
  });
  readoelf = makeTool "readoelf" (nixpkgs.fetchFromGitHub {
    owner = "OpenOrbis";
    repo = "readoelf";
    rev = "9e45cd0c36b00e4468b59f386b9d594bb6617d23";
    sha256 = "1aa28h14zg3mc1g7h8c5sfdrfz129qnyiwf4751b3rqjzi17x0pz";
  });
}
