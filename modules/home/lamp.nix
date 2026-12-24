{
  config,
  lib,
  pkgs,
  ...
}:
{
  options.internal.lamp.address = lib.mkOption {
    type = lib.types.str;
    description = "IP address of the Yeelight bulb controlled by the lamp command.";
  };

  config.home.packages = [
    (pkgs.callPackage ../../pkgs/lamp { inherit (config.internal.lamp) address; })
  ];
}
