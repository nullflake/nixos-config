{
  lib,
  pkgs,
  ...
}:
let
  contextMenu = pkgs.callPackage ../../../pkgs/contextMenu { };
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
      ${builtins.readFile ./actions.sh}
    '';
  };
in
{
  home.packages = [
    contextMenu
    contextMenuActions
  ];
  # Keep the menu definition and the commands it calls in the same Home Manager generation.
  xdg.configFile."contextMenu/menu.toml".source = ./menu.toml;
}
