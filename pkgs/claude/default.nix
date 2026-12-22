{
  lib,
  stdenvNoCC,
  fetchurl,
  autoPatchelfHook,
  makeShellWrapper,
  versionCheckHook,
  writableTmpDirAsHomeHook,
  alsa-lib,
  bubblewrap,
  procps,
  ripgrep,
  socat,
}:
let
  inherit (lib.importJSON ./source.json) version hash;
  runtimePath = lib.makeBinPath [
    bubblewrap
    procps
    ripgrep
    socat
  ];
in
stdenvNoCC.mkDerivation {
  pname = "claude-code";
  inherit version;

  src = fetchurl {
    url = "https://downloads.claude.ai/claude-code-releases/${version}/linux-x64/claude";
    inherit hash;
  };

  strictDeps = true;
  dontUnpack = true;
  dontBuild = true;
  # Stripping the native executable breaks its embedded Bun application.
  dontStrip = true;
  nativeBuildInputs = [
    autoPatchelfHook
    makeShellWrapper
  ];

  installPhase = ''
    runHook preInstall

    install -Dm755 "$src" "$out/bin/claude"
    wrapProgram "$out/bin/claude" \
      --set DISABLE_AUTOUPDATER 1 \
      --set-default FORCE_AUTOUPDATE_PLUGINS 1 \
      --set DISABLE_INSTALLATION_CHECKS 1 \
      --set USE_BUILTIN_RIPGREP 0 \
      --set-default CLAUDE_CODE_CERT_STORE system \
      --prefix LD_LIBRARY_PATH : ${lib.makeLibraryPath [ alsa-lib ]} \
      --prefix PATH : ${runtimePath}

    runHook postInstall
  '';

  doInstallCheck = true;
  nativeInstallCheckInputs = [
    writableTmpDirAsHomeHook
    versionCheckHook
  ];
  versionCheckKeepEnvironment = [ "HOME" ];
  versionCheckProgramArg = "--version";

  meta = {
    description = "Claude Code terminal coding assistant";
    homepage = "https://claude.com/product/claude-code";
    license = lib.licenses.unfree;
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
    platforms = [ "x86_64-linux" ];
    mainProgram = "claude";
  };
}
