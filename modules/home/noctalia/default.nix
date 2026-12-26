{
  config,
  inputs,
  lib,
  pkgs,
  ...
}:
let
  configDir = ../../../assets/noctalia;
  inherit (import ../../../lib/places.nix { inherit config lib; }) customFolderIcons;
  retryWrite = ''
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
  '';
  # Reads the mode and primary color that Noctalia rendered from places-mode.
  applyFolderColors = pkgs.writeShellScript "noctalia-folder-colors" ''
    ${retryWrite}
    state=${lib.escapeShellArg "${config.xdg.stateHome}/noctalia/places-mode"}
    icons=${lib.escapeShellArg "${config.xdg.dataHome}/icons"}
    # Nothing to apply until Noctalia has rendered the template once.
    [ -r "$state" ] || exit 0

    # The rebuild step and the Noctalia hook can run at the same time.
    ${pkgs.coreutils}/bin/mkdir -p "$icons"
    exec 9> "$state.lock"
    ${pkgs.util-linux}/bin/flock -w 10 9 || exit 1

    mode= color=
    read -r mode color < "$state"
    case "$mode" in
      light) base=Yaru-Imge ;;
      dark) base=Yaru-Imge-Dark ;;
      *) exit 2 ;;
    esac

    # Applications reload icons when the theme name changes, so write to the
    # older of two themes and switch to it.
    theme=Yaru-Imge-Sync-A
    if [ "$icons/$theme/index.theme" -nt "$icons/Yaru-Imge-Sync-B/index.theme" ]; then
      theme=Yaru-Imge-Sync-B
    fi
    if ! ${pkgs.python3}/bin/python3 ${./folderColors.py} \
      "${pkgs.yaruImge}/share/icons/$base/places/scalable" \
      "$icons/$theme" "$base" "$mode" "$color"; then
      echo "Warning: Could not recolor the folder icons; using $base." >&2
      theme=$base
    fi

    retryWrite "Could not apply the $mode Places icon theme." \
      ${pkgs.dconf}/bin/dconf write /org/gnome/desktop/interface/icon-theme "'$theme'"
  '';
  applyPlacesTheme = pkgs.writeShellScript "noctalia-places-theme" ''
    ${retryWrite}
    ${applyFolderColors} || exit 1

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
      "noctalia/templates/places-mode".text = "{{ mode }} {{ colors.primary.default.hex }}\n";
      "noctalia/settings.toml".source = pkgs.replaceVars (configDir + "/settings.toml") {
        wallpaper = ../../../assets/images/wallpaper;
        inherit applyPlacesTheme;
      };
    };

  # Home Manager resets the icon theme to the one in theme.nix.
  home.activation.noctaliaFolderColors = lib.hm.dag.entryAfter [ "dconfSettings" "linkGeneration" ] ''
    if [[ -v DBUS_SESSION_BUS_ADDRESS ]]; then
      run ${applyFolderColors} || true
    else
      run ${pkgs.dbus}/bin/dbus-run-session --dbus-daemon=${pkgs.dbus}/bin/dbus-daemon ${applyFolderColors} || true
    fi
  '';
}
