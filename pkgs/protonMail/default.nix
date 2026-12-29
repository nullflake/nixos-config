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
  pname = "protonmail-desktop";
  inherit version;

  src = fetchurl {
    url = "https://proton.me/download/mail/linux/${version}/ProtonMail-desktop-beta.deb";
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
    asar extract usr/lib/proton-mail/resources/app.asar tmp
    rm usr/lib/proton-mail/resources/app.asar
    substituteInPlace tmp/.webpack/main/index.cjs \
      --replace-fail "process.resourcesPath" "'$out/share/proton-mail'"
    asar pack tmp/ usr/lib/proton-mail/resources/app.asar
    rm -r tmp
  '';

  installPhase = ''
    runHook preInstall

    mkdir -p "$out/share/proton-mail"
    cp -r usr/share/ "$out/"
    cp -r usr/lib/proton-mail/resources/* "$out/share/proton-mail/"

    runHook postInstall
  '';

  preFixup = ''
    makeWrapper ${lib.getExe electron} "$out/bin/proton-mail" \
      --add-flags "$out/share/proton-mail/app.asar" \
      --add-flags "\''${NIXOS_OZONE_WL:+\''${WAYLAND_DISPLAY:+--ozone-platform-hint=auto --enable-features=WaylandWindowDecorations --enable-wayland-ime=true}}" \
      --set-default ELECTRON_FORCE_IS_PACKAGED 1 \
      --set-default ELECTRON_IS_DEV 0 \
      --inherit-argv0
  '';

  meta = {
    description = "Desktop application for Proton Mail and Calendar";
    homepage = "https://proton.me/mail";
    license = lib.licenses.gpl3Plus;
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
    platforms = [ "x86_64-linux" ];
    mainProgram = "proton-mail";
  };
}
