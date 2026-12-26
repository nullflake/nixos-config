{ username, ... }:
{
  imports = [
    ../../modules/home/aliases.nix
    ../../modules/home/eza.nix
    ../../modules/home/fastfetch.nix
    ../../modules/home/fd.nix
    ../../modules/home/micro.nix
    ../../modules/home/starship.nix
    ../../modules/home/yazi.nix
    ../../modules/home/zoxide.nix
    ../../modules/home/zsh.nix
    ../../modules/home/bitig.nix
    ../../modules/home/desktopEntries.nix
    ../../modules/home/contextMenu
    ../../modules/home/environment.nix
    ../../modules/home/kitty.nix
    ../../modules/home/lamp.nix
    ../../modules/home/luciole.nix
    ../../modules/home/mangohud.nix
    ../../modules/home/mpv.nix
    ../../modules/home/noctalia
    ../../modules/home/packages.nix
    ../../modules/home/gtkBookmarks.nix
    ../../modules/home/nixTools.nix
    ../../modules/home/swayimg.nix
    ../../modules/home/theme.nix
    ../../modules/home/udiskie.nix
    ../../modules/home/umbriel.nix
    ../../modules/home/veracrypt.nix
    ../../modules/home/xdg.nix
    ../../modules/home/zed.nix
  ];

  # User identity
  home.username = username;

  # Home Manager settings
  programs.home-manager.enable = true;
  home.enableNixpkgsReleaseCheck = false;
  home.stateVersion = "26.05";
}
