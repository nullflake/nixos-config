{
  config,
  flakeDir,
  pkgs,
  ...
}:
let
  python = pkgs.python3.withPackages (ps: [ ps.pygobject3 ]);
  launcher = pkgs.writeScript "context-menu" (
    "#!${python}/bin/python3\n" + builtins.readFile ../../scripts/services/contextMenu.py
  );
  contextMenu = pkgs.stdenvNoCC.mkDerivation {
    pname = "context-menu";
    version = "1";
    dontUnpack = true;
    strictDeps = true;
    nativeBuildInputs = [
      pkgs.gobject-introspection
      pkgs.wrapGAppsHook3
    ];
    buildInputs = [
      pkgs.gtk3
      pkgs.gtk-layer-shell
    ];
    installPhase = ''
      runHook preInstall
      install -Dm755 ${launcher} "$out/bin/context-menu"
      runHook postInstall
    '';
  };
in
{
  home.packages = [ contextMenu ];
  xdg.configFile."contextMenu/menu.toml".source =
    config.lib.file.mkOutOfStoreSymlink "${flakeDir}/assets/contextMenu/menu.toml";
}
