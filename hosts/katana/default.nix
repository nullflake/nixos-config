let
  username = "nullflake";
  vcDirectory = "Private";
  vcBackupMountPoint = "${vcDirectory}/auth";
  vcBackupContainer = "${vcBackupMountPoint}.hc";
in
{
  system = "x86_64-linux";
  inherit username;

  modules = [
    ./hardware.nix

    ../../modules/system/audio.nix
    ../../modules/system/backup.nix
    ../../modules/system/bluetooth.nix
    ../../modules/system/boot.nix
    ../../modules/system/ddcutil.nix
    ../../modules/system/diskServices.nix
    ../../modules/system/fonts.nix
    ../../modules/system/greeter.nix
    ../../modules/system/homeAssistant.nix
    ../../modules/system/locale.nix
    ../../modules/system/localsend.nix
    ../../modules/system/luciole.nix
    ../../modules/system/memory.nix
    ../../modules/system/network.nix
    ../../modules/system/nh.nix
    ../../modules/system/nix.nix
    ../../modules/system/nvidia.nix
    ../../modules/system/ptt.nix
    ../../modules/system/security.nix
    ../../modules/system/shell.nix
    ../../modules/system/steam.nix
    ../../modules/system/theme.nix
    ../../modules/system/unfree.nix
    ../../modules/system/user.nix
    ../../modules/system/wayland.nix
    ../../modules/system/windowManager.nix
    ../../modules/system/xdgPortal.nix
    ../../modules/system/zapret.nix
  ];

  configuration =
    { pkgs, ... }:
    {
      internal = {
        backup = {
          label = "Backup";
          # The Helium bookmarks and Obsidian vault are intentionally backed up
          # as unencrypted files on the USB drive.
          paths = [
            ".config/net.imput.helium/Default/Bookmarks"
            vcBackupContainer
            "Documents/Obsidian"
          ];
          unmountedPaths = [ vcBackupMountPoint ];
          containerPaths = [ vcBackupContainer ];
        };

        greeter.backend = "noctalia";

        homeAssistant = {
          /*
            LAN control must stay enabled on the bulb.
            Reserve its IP in the router's DHCP settings.
          */
          devices = {
            "192.168.1.100" = {
              name = "Mi Led Bulb";
            };
          };
        };

        ptt = {
          device = "/dev/input/by-id/usb-Logitech_Gaming_Mouse_G502_0D7C36763738-event-mouse";
          button = 276;
        };

        theme.cursor = {
          name = "Bibata-Modern-Classic";
          package = pkgs.bibata-cursors;
          size = 24;
        };

        unfree.mode = "all";

        windowManager = [
          "umbriel"
          "hyprland"
        ];
      };

      home-manager.users.${username} = {
        imports = [ ./home.nix ];
        internal.veracrypt.directory = vcDirectory;
      };

      system.stateVersion = "26.05";
    };
}
