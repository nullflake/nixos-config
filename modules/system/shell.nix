{ pkgs, username, ... }:
{
  # Set the user's login shell to Zsh.
  users.users."${username}".shell = pkgs.zsh;

  programs.zsh = {
    enable = true;
    # Home Manager runs compinit in ~/.zshrc; avoid running it twice.
    enableGlobalCompInit = false;
  };
}
