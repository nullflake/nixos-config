{ inputs, pkgs, ... }:
{
  home.packages = with pkgs; [
    # Browsers
    brave-origin
    (helium.override {
      # Chromium leaves VA-API off on NVIDIA; the driver is set up in nvidia.nix
      flags = [ "--enable-features=VaapiOnNvidiaGPUs" ];
    })
    tor-browser

    # Communication
    protonmail-desktop
    vesktop

    # Security & privacy
    ente-auth
    proton-pass

    # Media & games
    heroic
    photocraft
    spotify
    stremio-linux-shell
    yt-dlp

    # Productivity
    gnome-calculator
    libreoffice
    obsidian
    papers

    # Development
    android-studio
    android-tools
    claude
    codex
    gh
    git
    just
    python3

    # Files & storage
    ente-cli
    file
    trash-cli

    # Text & search
    bat
    fzf
    jq
    ripgrep
    (tesseract.override {
      enableLanguages = [
        "tur"
        "eng"
      ];
    })

    # System & hardware
    ddcutil
    evtest
    glib
    nvd
    inputs.bitig.packages.${pkgs.stdenv.hostPlatform.system}.default
    inputs.eksen.packages.${pkgs.stdenv.hostPlatform.system}.default
    inputs.soluk.packages.${pkgs.stdenv.hostPlatform.system}.default

    # Network
    ookla-speedtest
    proton-vpn-cli
    trippy

    # Screen capture
    gpu-screen-recorder
    grim
    hyprpicker
    hyprshot
    slurp

    # Desktop integration
    libnotify
    wl-clipboard

    # Theming
    adwaita-icon-theme
    yaru-theme
  ];
}
