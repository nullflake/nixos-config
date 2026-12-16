{
  pkgs,
  llvmPackages_23,
  mkShell,
}:
let
  build = import ./build.nix { inherit pkgs; };
in
mkShell (
  build
  // {
    nativeBuildInputs = build.nativeBuildInputs ++ [ llvmPackages_23.clang-tools ];
  }
)
