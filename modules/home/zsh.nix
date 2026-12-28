{
  flakeDir,
  lib,
  pkgs,
  ...
}:
let
  zshDir = ../../scripts/zsh;

  /*
    Only regular *.zsh files (skips directories, .swp, .md, etc.).
    attrNames returns names sorted alphabetically, so load order is deterministic.
  */
  zshFiles = lib.attrNames (
    lib.filterAttrs (name: type: type == "regular" && lib.hasSuffix ".zsh" name) (
      builtins.readDir zshDir
    )
  );

  /*
    Path to one script. Interpolating this copies only that file into the store,
    unlike "${zshDir}/${file}", which would copy the entire directory.
  */
  scriptPath = file: zshDir + "/${file}";

  /*
    Syntax-check every script in one derivation (zsh -n).
    A parse error fails the system build, so syntactically invalid shell
    scripts are never deployed.
  */
  checkedScripts = pkgs.runCommand "zsh-scripts-checked" { nativeBuildInputs = [ pkgs.zsh ]; } ''
    mkdir -p $out
    ${lib.concatMapStringsSep "\n" (file: ''
      zsh -f -n ${scriptPath file}
      cp ${scriptPath file} $out/${file}
    '') zshFiles}
  '';

  /*
    Source the checked scripts from the store. Pass flakeDir separately so
    cfg can verify the checkout even if the shell overrides FLAKE.
  */
  sourceLines = lib.concatMapStringsSep "\n" (
    file:
    "source ${checkedScripts}/${file}"
    + lib.optionalString (file == "cfgCheckout.zsh") " --cfg-checkout ${lib.escapeShellArg flakeDir}"
  ) zshFiles;
in
{
  programs.zsh = {
    enable = true;
    autosuggestion.enable = true;
    syntaxHighlighting.enable = true;
    historySubstringSearch.enable = true;

    /*
      Completions only change with a rebuild, so key the dump to the system
      generation. The full scan runs once per generation; later shells load
      the dump directly (-C). Dumps from other generations are removed.
    */
    completionInit = ''
      autoload -U compinit
      () {
        local system=/run/current-system old
        local dump="$HOME/.zcompdump-''${system:A:t}"
        if [[ -s "$dump" ]]; then
          compinit -C -d "$dump"
        else
          compinit -d "$dump"
          for old in "$HOME"/.zcompdump*(N); do
            [[ "$old" == "$dump"* ]] || rm -f -- "$old"
          done
        fi
      }
    '';

    history = {
      size = 50000;
      save = 50000;
      ignoreDups = true;
      ignoreSpace = true;
      extended = true;
      share = true;
    };

    initContent = ''
      # Prevent paste errors with '#' comments
      setopt INTERACTIVE_COMMENTS

      # Checked modules from scripts/zsh (alphabetical order)
      ${sourceLines}
    '';
  };
}
