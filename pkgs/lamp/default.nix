{
  python3,
  writeShellApplication,
  address,
}:
writeShellApplication {
  name = "lamp";
  runtimeInputs = [ python3 ];
  runtimeEnv.LAMP_ADDRESS = address;
  text = ''
    exec python3 ${./lamp.py} "$@"
  '';
}
