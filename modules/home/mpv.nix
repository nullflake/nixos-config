{ pkgs, ... }:
{
  programs.mpv = {
    enable = true;
    scripts = with pkgs.mpvScripts; [
      uosc
      mpris
    ];
    config = {
      keep-open = true;
    };
    bindings.MBTN_RIGHT = "script-binding uosc/menu";
    # Written by Noctalia's mpv template
    includes = [ "~~/noctalia.conf" ];
  };
}
