{ pkgs }:
{
  nativeBuildInputs = with pkgs; [
    pkg-config
    wayland-scanner
  ];
  buildInputs = with pkgs; [
    cairo
    glib
    libsysprof-capture
    libxkbcommon
    nlohmann_json
    pango
    tomlplusplus
    wayland
  ];
  env = {
    WAYLAND_PROTOCOLS = "${pkgs.wayland-protocols}/share/wayland-protocols";
    LAYER_SHELL_XML = "${pkgs.wlr-protocols}/share/wlr-protocols/unstable/wlr-layer-shell-unstable-v1.xml";
  };
}
