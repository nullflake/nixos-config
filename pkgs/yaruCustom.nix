{
  stdenvNoCC,
  desktop-icons-src,
  yaru-theme,
}:

stdenvNoCC.mkDerivation {
  pname = "yaru-custom";
  version = "1.0.0";

  dontUnpack = true;

  installPhase = ''
    runHook preInstall

    appIcons="$out/share/icons/Yaru-Custom/apps/scalable"
    mkdir -p "$appIcons"

    find -L "${desktop-icons-src}/icons/applications" -maxdepth 1 \
      -type f -name '*.svg' -exec cp -t "$appIcons" -- {} +

    cat > $out/share/icons/Yaru-Custom/index.theme <<EOF
    [Icon Theme]
    Name=Yaru-Custom
    Comment=Yaru with custom application icons
    Inherits=Yaru-red,Adwaita,hicolor
    Directories=apps/scalable

    [apps/scalable]
    Size=48
    MinSize=16
    MaxSize=256
    Type=Scalable
    Context=Applications
    EOF

    runHook postInstall
  '';

  propagatedBuildInputs = [ yaru-theme ];
}
