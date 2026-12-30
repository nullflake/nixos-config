{
  python3,
  runCommand,
  writeShellApplication,
  brotli,
  systemd,
  util-linux,
  git,
  gh,
  nix,
  libnotify,
  imagemagick,
  lib,
  homeManagerOptions ? null,
}:
let
  python = python3.withPackages (ps: [ ps.wcwidth ]);
  notificationIcon =
    runCommand "nix-livecheck-icon.png"
      {
        nativeBuildInputs = [ imagemagick ];
      }
      ''
        magick -background none ${../../assets/images/nixosLogo.svg} -resize 128x128 \
          -gravity center -extent 128x128 PNG:$out
      '';
  scripts = lib.fileset.toSource {
    root = ./src;
    fileset = lib.fileset.fileFilter (file: file.hasExt "py") ./src;
  };
  command =
    name: entryPoint: dependencies: arguments: environment:
    writeShellApplication {
      inherit name;
      runtimeInputs = [ python ] ++ dependencies;
      text = ''
        ${environment}
        exec python3 ${entryPoint} ${arguments} "$@"
      '';
    };
in
{
  packageIndex = command "package-index" "-P -m search.cli" [ brotli systemd util-linux ] "" (
    ''
      export PYTHONPATH=${scripts}
    ''
    + lib.optionalString (homeManagerOptions != null) ''
      export NIXCTL_HOME_MANAGER_OPTIONS=${lib.escapeShellArg homeManagerOptions.catalog}
      export NIXCTL_HOME_MANAGER_REVISIONS=${lib.escapeShellArg (builtins.toJSON homeManagerOptions.revisions)}
    ''
  );
  livecheck = command "nix-livecheck" "${scripts}/livecheck.py" [
    gh
    git
    libnotify
  ] "--notify-icon ${notificationIcon}" "";
  upstream = command "nix-upstream" "${scripts}/upstream.py" [ ] "" "";
  claudePin = command "claude-pin" "${scripts}/claude_pin.py" [ nix ] "" "";
  obsidianPin = command "obsidian-pin" "${scripts}/obsidian_pin.py" [ nix ] "" "";
  protonPin = command "proton-pin" "${scripts}/proton_pin.py" [ nix ] "" "";
}
