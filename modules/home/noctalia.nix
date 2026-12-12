{
  config,
  inputs,
  lib,
  pkgs,
  ...
}:
let
  configDir = ../../assets/noctalia;
  inherit (import ../../lib/places.nix { inherit config lib; }) customFolderIcons;
  applyPlacesTheme = pkgs.writeShellScript "noctalia-places-theme" ''
    case "$1" in
      light) theme=Yaru-Custom ;;
      dark) theme=Yaru-Custom-Dark ;;
      *) exit 2 ;;
    esac

    retryWrite() {
      local context="$1" output delay
      shift
      for delay in 0 0.5 1; do
        ${pkgs.coreutils}/bin/sleep "$delay"
        if output=$(${pkgs.coreutils}/bin/timeout --kill-after=1s 2s "$@" 2>&1); then
          return 0
        fi
      done
      printf 'Warning: %s\n' "$context" >&2
      if [ -n "$output" ]; then
        printf '%s\n' "$output" >&2
      fi
      return 1
    }

    retryWrite "Could not apply the $1 Places icon theme." \
      ${pkgs.dconf}/bin/dconf write /org/gnome/desktop/interface/icon-theme "'$theme'" || exit 1

    failed=0
    setFolderIcon() {
      if [ -d "$1" ]; then
        retryWrite "Could not assign the Places icon for $1." \
          ${pkgs.glib}/bin/gio set -t string "$1" metadata::custom-icon-name "$2" || failed=1
      fi
    }

    ${lib.concatMapStringsSep "\n" (
      folder:
      "setFolderIcon ${
        lib.escapeShellArgs [
          folder.path
          folder.icon
        ]
      }"
    ) customFolderIcons}
    exit "$failed"
  '';
in
{
  home.packages = [ inputs.noctalia.packages.${pkgs.stdenv.hostPlatform.system}.default ];

  xdg.configFile =
    lib.listToAttrs (
      map (file: {
        name = "noctalia/${lib.removePrefix "${toString configDir}/" (toString file)}";
        value.source = file;
      }) (lib.filesystem.listFilesRecursive configDir)
    )
    // {
      "noctalia/templates/places-mode".text = "{{ mode }}\n";
      "noctalia/templates/contextMenu.toml.in".source = ../../assets/contextMenu/noctaliaTemplate.toml.in;
      "noctalia/settings.toml".source = pkgs.replaceVars (configDir + "/settings.toml") {
        wallpaper = ../../assets/images/wallpaper;
        inherit applyPlacesTheme;
      };
    };
}
