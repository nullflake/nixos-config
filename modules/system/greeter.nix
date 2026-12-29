{
  config,
  lib,
  inputs,
  username,
  ...
}:
let
  noctaliaSettings = fromTOML (builtins.readFile ../../assets/noctalia/settings.toml);
  wallpaper = {
    blur = noctaliaSettings.lockscreen.blur_intensity or 0.5;
  };
in
{
  imports = [
    inputs.noctalia-greeter.nixosModules.default
  ];

  config = {
    /*
      noctalia lists every installed session and lets you pick one
      interactively, so no --session is forced here.
    */
    services.displayManager.noctalia-greeter = {
      enable = true;

      /*
        Lets the noctalia shell sync wallpaper/colors/theme to the
        greeter without a pkexec password prompt.
      */
      passwordless-sync-users = [ username ];

      settings = {
        appearance = {
          hide_logo = true;
          scheme_selector_position = "hidden";
          inherit wallpaper;
          # Apply lock-screen blur without overriding synced wallpaper paths.
          wallpapers = lib.mapAttrs (_: _: wallpaper) (noctaliaSettings.wallpaper.monitors or { });
        };

        clock = {
          date_format = "";
          time_font_size = 112;
        };

        /*
          Single source of truth is internal.theme.cursor, matching the
          rest of the desktop environment.
        */
        cursor = {
          theme = config.internal.theme.cursor.name;
          size = config.internal.theme.cursor.size;
          path = "${config.internal.theme.cursor.package}/share/icons";
        };

        /*
          Single source of truth is locale.nix (services.xserver.xkb),
          so the login screen can't drift from the system layout.
          An empty variant is omitted instead of written as "".
        */
        keyboard =
          let
            xkb = config.services.xserver.xkb;
          in
          {
            inherit (xkb) layout;
          }
          // lib.optionalAttrs (xkb.variant != "") { inherit (xkb) variant; };
      };
    };
  };
}
