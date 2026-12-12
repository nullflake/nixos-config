{
  config,
  flakeDir,
  lib,
  pkgs,
  ...
}:
let
  build = import ../../lib/contextMenuBuild.nix { inherit pkgs; };
  contextMenu = pkgs.stdenv.mkDerivation (
    build
    // {
      pname = "context-menu";
      version = "2";
      src = lib.cleanSourceWith {
        src = ../../scripts/services/contextMenu;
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
  );
  contextMenuActions = pkgs.writeShellApplication {
    name = "context-menu-actions";
    runtimeInputs = [
      pkgs.libnotify
      pkgs.proton-vpn-cli
      (lib.getBin pkgs.util-linux)
    ];
    text = builtins.readFile ../../scripts/services/contextMenuActions.sh;
  };
in
{
  home.packages = [
    contextMenu
    contextMenuActions
  ];
  xdg.configFile."contextMenu/menu.toml".source =
    config.lib.file.mkOutOfStoreSymlink "${flakeDir}/assets/contextMenu/menu.toml";
}
