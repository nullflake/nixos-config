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

    installTheme() {
      local mode="$1" theme="$2" parent="$3"
      local root="$out/share/icons/$theme"

      mkdir -p "$root/apps/scalable" "$root/places/scalable"
      find -L "${desktop-icons-src}/icons/applications" -maxdepth 1 \
        -type f -name '*.svg' -exec cp -t "$root/apps/scalable" -- {} +
      cp "${desktop-icons-src}/icons/places/ratio/$mode/"*.svg "$root/places/scalable/"
      # GIO asks for inode-directory before folder for ordinary directories.
      ln -s folder.svg "$root/places/scalable/inode-directory.svg"

      cat > "$root/index.theme" <<EOF
    [Icon Theme]
    Name=$theme
    Comment=Yaru with custom application and Ratio folder icons
    Inherits=$parent,Adwaita,hicolor
    Directories=apps/scalable,places/scalable

    [apps/scalable]
    Size=48
    MinSize=16
    MaxSize=256
    Type=Scalable
    Context=Applications

    [places/scalable]
    Size=48
    MinSize=16
    MaxSize=256
    Type=Scalable
    Context=Places
    EOF
    }

    installTheme light Yaru-Custom Yaru-blue
    installTheme dark Yaru-Custom-Dark Yaru-blue-dark
    install -Dm644 "${desktop-icons-src}/LICENSES/GPL-3.0-only.txt" \
      "$out/share/licenses/yaru-custom/GPL-3.0-only.txt"

    runHook postInstall
  '';

  propagatedBuildInputs = [ yaru-theme ];
}
