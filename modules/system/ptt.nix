{
  config,
  lib,
  pkgs,
  username,
  ...
}:

let
  cfg = config.internal.ptt;

  /*
    Convert to string so that an unset (null) value does not cause a
    type error during evaluation; the assertions below report it instead.
  */
  device = toString cfg.device;
  button = toString cfg.button;

  wpctl = lib.getExe' pkgs.wireplumber "wpctl";

  pttScript = pkgs.writeShellApplication {
    name = "ptt";

    runtimeInputs = [
      pkgs.coreutils
      pkgs.evtest
      pkgs.util-linux
      pkgs.wireplumber
    ];

    runtimeEnv = {
      PTT_DEVICE = device;
      PTT_BUTTON = button;
    };

    # ShellCheck flags literal quotes safely escaped in the generated runtimeEnv export.
    excludeShellChecks = [
      "SC2089"
      "SC2090"
    ];

    text = builtins.readFile ../../scripts/services/ptt.sh;
  };
in
{
  options.internal.ptt = {
    device = lib.mkOption {
      type = lib.types.nullOr (lib.types.strMatching "/dev/input/by-id/.+");
      default = null;

      description = ''
        Stable /dev/input/by-id/... evdev device path used for PTT.
        Required when this module is imported.
      '';

      example = "/dev/input/by-id/usb-Vendor_Mouse_SERIAL-event-mouse";
    };

    button = lib.mkOption {
      type = lib.types.nullOr (lib.types.ints.between 0 767);
      default = null;

      description = ''
        Evdev EV_KEY code used for Push-to-Talk.
        Required when this module is imported.
        Example: 276 = BTN_EXTRA.
      '';
    };
  };

  config = {
    assertions = [
      {
        assertion = cfg.device != null;
        message = "internal.ptt.device must be set when the PTT module is imported.";
      }
      {
        assertion = cfg.button != null;
        message = "internal.ptt.button must be set when the PTT module is imported.";
      }
    ];

    users.groups.ptt = { };

    users.users.${username}.extraGroups = [
      "ptt"
    ];

    # Restrict access to the configured event device only.
    services.udev.extraRules = ''
      SUBSYSTEM=="input", KERNEL=="event*", \
      SYMLINK=="${lib.removePrefix "/dev/" device}", \
      GROUP="ptt", MODE="0660"
    '';

    systemd.user.services.ptt = {
      description = "Push-to-Talk";

      wantedBy = [
        "default.target"
      ];

      after = [
        "pipewire.service"
        "wireplumber.service"
      ];

      startLimitIntervalSec = 0;

      serviceConfig = {
        ExecStart = lib.getExe pttScript;

        /*
          Request mute after service exit, including failed starts.
          Use a one-second timeout because PipeWire may be unavailable.
        */
        ExecStopPost = "-${pkgs.coreutils}/bin/timeout 1 ${wpctl} set-mute @DEFAULT_AUDIO_SOURCE@ 1";

        TimeoutStopSec = "3s";

        Restart = "on-failure";
        RestartSec = "2s";

        RuntimeDirectory = "ptt";

        NoNewPrivileges = true;
        PrivateTmp = true;
        ProtectSystem = "strict";
        ProtectHome = "read-only";

        RestrictAddressFamilies = [
          "AF_UNIX"
        ];

        RestrictNamespaces = true;
        RestrictRealtime = true;
        RestrictSUIDSGID = true;
        LockPersonality = true;
      };
    };
  };
}
