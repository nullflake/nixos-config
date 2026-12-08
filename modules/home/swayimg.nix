{ config, pkgs, ... }:
let
  swayimg = config.programs.swayimg.package;
  roundedIcon = pkgs.runCommand "swayimg-rounded.png" { nativeBuildInputs = [ pkgs.imagemagick ]; } ''
    magick "${swayimg}/share/icons/hicolor/256x256/apps/swayimg.png" \
      -resize 246x246 -background none -gravity center -extent 256x256 \
      \( -size 1024x1024 xc:none -fill white \
        -draw 'roundrectangle 20,20 1003,1003 256,256' -resize 256x256 \) \
      -compose DstIn -composite "PNG32:$out"
  '';
in
{
  xdg.dataFile."applications/swayimg.desktop".source = pkgs.runCommand "swayimg.desktop" { } ''
    substitute ${swayimg}/share/applications/swayimg.desktop "$out" \
      --replace-fail 'NoDisplay=true' 'NoDisplay=false' \
      --replace-fail 'Icon=swayimg' 'Icon=${roundedIcon}'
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
