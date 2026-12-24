let
  username = "nullflake";
  vcDirectory = "Private";
  vcBackupMountPoint = "~/${vcDirectory}/auth";
  vcBackupContainer = "${vcBackupMountPoint}.hc";

  /*
    LAN control must stay enabled on the bulb.
    Reserve its IP in the router's DHCP settings.
  */
  lampAddress = "192.168.1.100";
in
{
  system = "x86_64-linux";
  inherit username;

  modules = [
    ./hardware.nix

    ../../modules/system/audio.nix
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
    ../../modules/system/security.nix
    ../../modules/system/shell.nix
    ../../modules/system/steam.nix
    ../../modules/system/theme.nix
    ../../modules/system/unfree.nix
    ../../modules/system/user.nix
    ../../modules/system/wayland.nix
    ../../modules/system/windowManager.nix
    ../../modules/system/xdgPortal.nix
    ../../modules/system/zapret
  ];

  configuration =
    { inputs, pkgs, ... }:
    {
      imports = [
        inputs.koru.nixosModules.default
        inputs.susku.nixosModules.default
      ];

      internal = {
        greeter.backend = "noctalia";

        homeAssistant = {
          devices = {
            ${lampAddress} = {
              name = "Mi Led Bulb";
            };
          };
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
        internal.lamp.address = lampAddress;
      };

      services.koru = {
        enable = true;
        user = username;

        # The Helium bookmarks and Obsidian vault are intentionally backed up
        # as unencrypted files on the USB drive.
        sources = {
          auth = {
            path = vcBackupContainer;
            container = true;
            mountPoint = vcBackupMountPoint;
            targets = [ "usb" ];
          };
          helium = {
            path = "~/.config/net.imput.helium/Default/Bookmarks";
            targets = [ "usb" ];
          };
          obsidian = {
            path = "~/Documents/Obsidian";
            targets = [ "usb" ];
          };
        };

        targets = {
          usb = {
            type = "volume";
            label = "Backup";
            directory = "katana/nullflake";
            intervalHours = 24;
            warnAfterDays = 3;
          };
        };
      };

      services.susku = {
        enable = true;
        buttons = [
          {
            device = "/dev/input/by-id/usb-Logitech_Gaming_Mouse_G502_0D7C36763738-event-mouse";
            key = "BTN_EXTRA";
          }
        ];
      };

      system.stateVersion = "26.05";
    };
}
