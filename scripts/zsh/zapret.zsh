# Control the Zapret DPI bypass service.
zapret() {
  case "$1" in
    up)
      sudo systemctl start zapret-vpn-monitor.service
      ;;
    down)
      sudo systemctl stop zapret-vpn-monitor.service
      ;;
    status)
      systemctl status zapret-vpn-monitor.service zapret.service
      ;;
    *)
      print -r -- 'Usage: zapret <command>

Commands:
  up       Start the VPN guard, which controls Zapret automatically
  down     Stop the guard and Zapret
  status   Show the status of both services'
      ;;
  esac
}

# Autocompletion for zapret
_zapret_completion() {
  local -a subcommands
  subcommands=(up down status)
  compadd $subcommands
}
compdef _zapret_completion zapret
