{
  pkgs,
  lib,
  stdenv,
}:
let
  build = import ./build.nix { inherit pkgs; };
in
stdenv.mkDerivation (
  build
  // {
    pname = "context-menu";
    version = "2";
    src = lib.cleanSourceWith {
      src = ./src;
      filter = path: _: baseNameOf path != "build";
    };
    strictDeps = true;
    enableParallelBuilding = true;
    installPhase = ''
      runHook preInstall
      install -Dm755 build/context-menu "$out/bin/context-menu"
      runHook postInstall
    '';
  }
)
