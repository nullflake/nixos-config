{
  lib,
  stdenv,
  fetchurl,
  autoPatchelfHook,
  dpkg,
  imagemagick,
  makeShellWrapper,
  wrapGAppsHook3,

  # Linked libraries
  alsa-lib,
  at-spi2-core,
  cairo,
  cups,
  dbus,
  expat,
  fontconfig,
  glib,
  gtk3,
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
  libglvnd,
  libnotify,
  libpulseaudio,
  libsecret,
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
}:
let
  # Version and hash are maintained by obsidian-pin (pkgs/nixTools/src/obsidian_pin.py).
  inherit (lib.importJSON ./source.json) version hash;

  # The Debian package only has icons with a dark background.
  icon = fetchurl {
    url = "https://obsidian.md/images/obsidian-logo-gradient.svg";
    hash = "sha256-EZsBuWyZ9zYJh0LDKfRAMTtnY70q6iLK/ggXlplDEoA=";
  };

  # Opened with dlopen, so autoPatchelfHook cannot detect a missing entry.
  dlopenLibs = [
    gtk3
    libglvnd
    libnotify
    libpulseaudio
    libsecret
    libva
    libxcursor
    pciutils
    pipewire
    speechd-minimal
    vulkan-loader
    wayland
  ];
in
stdenv.mkDerivation {
  pname = "obsidian";
  inherit version;

  src = fetchurl {
    url = "https://github.com/obsidianmd/obsidian-releases/releases/download/v${version}/obsidian_${version}_amd64.deb";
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
    imagemagick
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
    fontconfig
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

  # The bundled Electron is kept: Obsidian fails to index vaults with some newer
  # Electron releases (NixOS/nixpkgs#594743), so it must match the version upstream ships.
  installPhase = ''
    runHook preInstall

    mkdir -p "$out/bin" "$out/share"
    cp -r opt "$out"
    cp -r usr/share/applications "$out/share"

    for size in 16 24 32 48 64 128 256 512; do
      mkdir -p "$out/share/icons/hicolor/''${size}x$size/apps"
      magick -background none ${icon} -resize "''${size}x$size" \
        "$out/share/icons/hicolor/''${size}x$size/apps/obsidian.png"
    done

    # The Nixpkgs loader also searches the NixOS driver directory.
    ln -sf "${lib.getLib vulkan-loader}/lib/libvulkan.so.1" "$out/opt/Obsidian/libvulkan.so.1"

    ln -s "$out/opt/Obsidian/obsidian-cli" "$out/bin/obsidian-cli"

    # Handle obsidian:// links only; upstream also claims PDF and Markdown files.
    substituteInPlace "$out/share/applications/md.obsidian.Obsidian.desktop" \
      --replace-fail 'Exec=/opt/Obsidian/obsidian' 'Exec=obsidian'
    sed -i 's|^MimeType=.*|MimeType=x-scheme-handler/obsidian;|' \
      "$out/share/applications/md.obsidian.Obsidian.desktop"

    runHook postInstall
  '';

  postFixup = ''
    makeShellWrapper "$out/opt/Obsidian/obsidian" "$out/bin/obsidian" \
      "''${gappsWrapperArgs[@]}" \
      --suffix PATH : "${lib.makeBinPath [ xdg-utils ]}" \
      --add-flags "\''${NIXOS_OZONE_WL:+\''${WAYLAND_DISPLAY:+--ozone-platform=wayland --enable-wayland-ime=true --wayland-text-input-version=3}}"
  '';

  meta = {
    description = "Knowledge base that works on top of a local folder of plain text Markdown files";
    homepage = "https://obsidian.md";
    license = lib.licenses.obsidian;
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
    platforms = [ "x86_64-linux" ];
    mainProgram = "obsidian";
  };
}
