{
  lib,
  writeShellApplication,
  python3,
  util-linux,
  libnotify,
  coreutils,
  tzdata,
  veracrypt,
  settings,
  withVeraCrypt,
}:
writeShellApplication {
  name = "usb-backup";
  runtimeInputs = [
    python3
    util-linux
    libnotify
    coreutils
  ]
  ++ lib.optionals withVeraCrypt [ veracrypt ];
  text = ''
    export PYTHONTZPATH=${tzdata}/share/zoneinfo
    exec python3 ${./backup.py} --config ${settings} "$@"
  '';
}
