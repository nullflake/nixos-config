# Control the Proton VPN connection.
vpn() {
  case "$1" in
    up)
      protonvpn connect --country "${2:-CH}"
      ;;
    down)
      protonvpn disconnect
      ;;
    status)
      protonvpn status
      ;;
    *)
      print -r -- 'Usage: vpn <command>

Commands:
  up [COUNTRY]   Connect to Proton VPN (default: CH)
  down           Disconnect
  status         Show the connection status'
      ;;
  esac
}
# Autocompletion for vpn
_vpn_completion() {
  local -a subcommands
  subcommands=(up down status)
  compadd $subcommands
}
compdef _vpn_completion vpn
