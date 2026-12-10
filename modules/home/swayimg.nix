{ config, pkgs, ... }:
let
  swayimg = config.programs.swayimg.package;
in
{
  xdg.dataFile."applications/swayimg.desktop".source = pkgs.runCommand "swayimg.desktop" { } ''
    substitute ${swayimg}/share/applications/swayimg.desktop "$out" \
      --replace-fail 'NoDisplay=true' 'NoDisplay=false'
  '';

  programs.swayimg = {
    enable = true;
    initLua = ''
      swayimg.imagelist.adjacent = true

      swayimg.viewer.on_key("right", function()
          swayimg.viewer.open("next")
      end)

      swayimg.viewer.on_key("left", function()
          swayimg.viewer.open("prev")
      end)
    '';
  };
}
