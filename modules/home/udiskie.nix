{
  services.udiskie.enable = true;

  systemd.user.services.udiskie.Service = {
    Restart = "on-failure";
    RestartSec = 2;
  };
}
