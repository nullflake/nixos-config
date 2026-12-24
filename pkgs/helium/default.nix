{
  lib,
  stdenv,
  fetchurl,
  autoPatchelfHook,
  dpkg,
  makeShellWrapper,
  versionCheckHook,
  wrapGAppsHook3,
  writableTmpDirAsHomeHook,

  # Linked libraries
  alsa-lib,
  at-spi2-core,
  cairo,
  cups,
  dbus,
  expat,
  glib,
  libgbm,
  libx11,
  libxcb,
  libxcomposite,
  libxdamage,
  libxext,
  libxfixes,
  libxkbcommon,
  libxrandr,
  nspr,
  nss,
  pango,
  systemdLibs,

  # Libraries loaded at runtime
  gtk3,
  gtk4,
  libglvnd,
  libpulseaudio,
  libva,
  libxcursor,
  pciutils,
  pipewire,
  speechd-minimal,
  vulkan-loader,
  wayland,

  # Desktop integration
  gsettings-desktop-schemas,
  xdg-utils,

  flags ? [ ],
}:
let
  # Version and hash are maintained by helium update (scripts/zsh/helium.zsh).
  inherit (lib.importJSON ./source.json) version hash;

  # Opened with dlopen, so autoPatchelfHook cannot detect a missing entry.
  dlopenLibs = [
    gtk3
    gtk4
    libglvnd
    libpulseaudio
    libva
    libxcb
    libxcursor
    pciutils
    pipewire
    speechd-minimal
    vulkan-loader
    wayland
  ];
in
stdenv.mkDerivation {
  pname = "helium";
  inherit version;

  # Only the amd64 Debian package is packaged; `helium update` maintains the hash.
  src = fetchurl {
    url = "https://github.com/imputnet/helium-linux/releases/download/${version}/helium-bin_${version}-1_amd64.deb";
    inherit hash;
  };

  __structuredAttrs = true;
  strictDeps = true;

  dontConfigure = true;
  dontBuild = true;
  dontStrip = true;
  # The launcher is wrapped by hand in postFixup.
  dontWrapGApps = true;

  nativeBuildInputs = [
    autoPatchelfHook
    dpkg
    makeShellWrapper
    wrapGAppsHook3
  ];

  buildInputs = [
    alsa-lib
    at-spi2-core
    cairo
    cups
    dbus
    expat
    glib
    gsettings-desktop-schemas
    gtk3
    libgbm
    libx11
    libxcb
    libxcomposite
    libxdamage
    libxext
    libxfixes
    libxkbcommon
    libxrandr
    nspr
    nss
    pango
    stdenv.cc.cc.lib
    systemdLibs
  ];

  appendRunpaths = [ (lib.makeLibraryPath dlopenLibs) ];

  installPhase = ''
    runHook preInstall

    mkdir -p "$out/bin"
    cp -r opt usr/share "$out"

    # Unused here: WebDriver, Qt theming, and files replaced by this package.
    rm -f "$out/opt/helium/"{chromedriver,libqt5_shim.so,libqt6_shim.so}
    rm -f "$out/opt/helium/"{apparmor.cfg,helium.desktop,helium-wrapper}

    # The Nixpkgs loader also searches the NixOS driver directory.
    ln -sf "${lib.getLib vulkan-loader}/lib/libvulkan.so.1" "$out/opt/helium/libvulkan.so.1"

    substituteInPlace "$out/share/applications/helium.desktop" \
      --replace-fail 'Exec=helium' "Exec=$out/bin/helium"

    runHook postInstall
  '';

  # Replaces the upstream helium-wrapper, which exports LD_LIBRARY_PATH to every
  # application opened from the browser. The libraries are found through RUNPATH.
  # CHROME_WRAPPER is a command name so that generated launchers survive updates.
  postFixup = ''
    makeShellWrapper "$out/opt/helium/helium" "$out/bin/helium" \
      "''${gappsWrapperArgs[@]}" \
      --set CHROME_WRAPPER helium \
      --set CHROME_VERSION_EXTRA NixOS \
      --suffix PATH : "${lib.makeBinPath [ xdg-utils ]}" \
      --add-flags ${lib.escapeShellArg (lib.escapeShellArgs flags)}
  '';

  # Run the patched browser and check that it reports the pinned version.
  doInstallCheck = true;
  nativeInstallCheckInputs = [
    versionCheckHook
    writableTmpDirAsHomeHook
  ];
  versionCheckKeepEnvironment = [ "HOME" ];
  versionCheckProgramArg = "--version";

  meta = {
    homepage = "https://helium.computer";
    description = "Private, fast, and honest web browser based on Chromium";
    license = lib.licenses.gpl3Only;
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
    platforms = [ "x86_64-linux" ];
    mainProgram = "helium";
  };
}
