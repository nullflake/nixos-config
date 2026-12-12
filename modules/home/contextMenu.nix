{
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
      pkgs.curl
      pkgs.jq
      pkgs.libnotify
      pkgs.networkmanager
      pkgs.ookla-speedtest
      pkgs.proton-vpn-cli
      pkgs.systemd
      (lib.getBin pkgs.util-linux)
    ];
    text = ''
      export CONTEXT_MENU_COUNTRIES="${pkgs.isocodes}/share/iso-codes/json/iso_3166-1.json"
      ${builtins.readFile ../../scripts/services/contextMenuActions.sh}
    '';
  };
in
{
  home.packages = [
    contextMenu
    contextMenuActions
  ];
  # Keep the menu definition and the commands it calls in the same Home Manager generation.
  xdg.configFile."contextMenu/menu.toml".source = ../../assets/contextMenu/menu.toml;
}
