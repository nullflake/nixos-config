{
  lib,
  stdenvNoCC,
  fetchurl,
  asar,
  dpkg,
  electron,
  makeWrapper,
}:
let
  inherit (lib.importJSON ./source.json) version hash;
in
stdenvNoCC.mkDerivation {
  pname = "proton-pass";
  inherit version;

  src = fetchurl {
    url = "https://proton.me/download/pass/linux/proton-pass_${version}_amd64.deb";
    inherit hash;
  };

  __structuredAttrs = true;
  strictDeps = true;

  dontConfigure = true;
  dontBuild = true;

  nativeBuildInputs = [
    asar
    dpkg
    makeWrapper
  ];

  # Electron runs from its own store path, so process.resourcesPath would not
  # point to the application's resources. Hardcode the installed location.
  preInstall = ''
    asar extract usr/lib/proton-pass/resources/app.asar tmp
    rm usr/lib/proton-pass/resources/app.asar
    substituteInPlace tmp/.webpack/main/index.cjs \
      --replace-fail "process.resourcesPath" "'$out/share/proton-pass'"
    asar pack tmp/ usr/lib/proton-pass/resources/app.asar
    rm -r tmp
  '';

  installPhase = ''
    runHook preInstall

    mkdir -p "$out/share/proton-pass"
    cp -r usr/share/ "$out/"
    cp -r usr/lib/proton-pass/resources/{app.asar,assets} "$out/share/proton-pass/"

    runHook postInstall
  '';

  preFixup = ''
    makeWrapper ${lib.getExe electron} "$out/bin/proton-pass" \
      --add-flags "$out/share/proton-pass/app.asar" \
      --add-flags "\''${NIXOS_OZONE_WL:+\''${WAYLAND_DISPLAY:+--ozone-platform-hint=auto --enable-features=WaylandWindowDecorations --enable-wayland-ime=true}}" \
      --set-default ELECTRON_FORCE_IS_PACKAGED 1 \
      --set-default ELECTRON_IS_DEV 0 \
      --inherit-argv0
  '';

  meta = {
    description = "Desktop application for Proton Pass";
    homepage = "https://proton.me/pass";
    license = lib.licenses.gpl3Plus;
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
    platforms = [ "x86_64-linux" ];
    mainProgram = "proton-pass";
  };
}
