{
  flakeDir,
  osConfig,
  pkgs,
  ...
}:
let
  pythonEnvironment = pkgs.python3.withPackages (python: [
    python.dbus-fast
    python.wcwidth
  ]);
  hostConfig =
    "(builtins.getFlake ${builtins.toJSON flakeDir})"
    + ".nixosConfigurations.${builtins.toJSON osConfig.networking.hostName}";
in
{
  programs.zed-editor = {
    enable = true;

    # FHS package so dynamically linked extension binaries work on NixOS
    package = pkgs.zed-editor-fhs;

    mutableUserSettings = true;
    mutableUserKeymaps = true;

    extensions = [
      "emmet"
      "git-firefly"
      "just"
      "lua"
      "luau"
      "make"
      "nix"
      "toml"
    ];

    extraPackages = with pkgs; [
      nixd
      nixfmt
    ];

    userSettings = {
      autosave = "on_focus_change";
      buffer_font_family = builtins.head osConfig.fonts.fontconfig.defaultFonts.monospace;
      languages.Nix = {
        format_on_save = "on";
        formatter.external = {
          command = "${pkgs.nixfmt}/bin/nixfmt";
        };
        language_servers = [ "nixd" ];
      };
      lsp = {
        # Make Nix Python packages visible inside Zed's FHS environment.
        basedpyright.settings.python.pythonPath = "${pythonEnvironment}/bin/python3";
        basedpyright.settings.basedpyright.analysis.extraPaths = [
          "${pythonEnvironment}/${pkgs.python3.sitePackages}"
        ];
        # Register Hyprland's 'hl' as a recognized global for Lua LSP
        lua-language-server.settings.Lua.diagnostics.globals = [ "hl" ];
        nixd.binary.path = "${pkgs.nixd}/bin/nixd";
        nixd.settings = {
          nixpkgs.expr = "${hostConfig}.pkgs";
          options = {
            home-manager.expr = "${hostConfig}.options.home-manager.users.type.getSubOptions []";
            nixos.expr = " ${hostConfig}.options";
          };
        };
      };
      soft_wrap = "editor_width";
      telemetry = {
        diagnostics = false;
        metrics = false;
      };
      terminal.font_family = builtins.head osConfig.fonts.fontconfig.defaultFonts.monospace;
      theme = {
        dark = "Noctalia Dark";
        light = "Noctalia Light";
        mode = "system";
      };
      title_bar.show_sign_in = false;
      ui_font_family = builtins.head osConfig.fonts.fontconfig.defaultFonts.sansSerif;
    };
  };
}
