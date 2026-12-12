runAndNotify() {
  local title="$1" success="$2" output
  shift 2
  if output=$(NO_COLOR=1 "$@" </dev/null 2>&1); then
    output="${output:-$success}"
    notify-send --app-name="$title" -- "$title" "${output:0:600}"
  else
    notify-send --app-name="$title" --urgency=critical -- "$title request failed" "${output:0:600}"
    return 1
  fi
}

changeVpn() (
  umask 077
  # Connect and disconnect share one lock across all graphical sessions of the user.
  if [[ -z "${XDG_RUNTIME_DIR:-}" ]] ||
    ! { exec {vpnLock}>>"$XDG_RUNTIME_DIR/context-menu-vpn.lock"; }; then
    notify-send --app-name="Proton VPN" --urgency=critical -- "Proton VPN unavailable" "Could not open the VPN action lock."
    exit 1
  fi
  if ! flock --exclusive --wait 90 "$vpnLock"; then
    notify-send --app-name="Proton VPN" --urgency=critical -- "Proton VPN busy" "Another VPN action is still running."
    exit 1
  fi
  runAndNotify "Proton VPN" "$@"
)

case "${1:-}:${2:-}" in
  vpn:connect)
    country="${3:-}"
    if [[ ! "$country" =~ ^[a-zA-Z]{2}$ ]]; then
      notify-send --app-name="Proton VPN" -- "Invalid country code" "Enter two letters, for example DE."
      exit 2
    fi
    changeVpn "Connection request completed." protonvpn connect --country "${country^^}"
    ;;
  vpn:disconnect)
    changeVpn "Disconnection request completed." protonvpn disconnect
    ;;
  vpn:status)
    runAndNotify "Proton VPN" "No status returned." protonvpn status
    ;;
  zapret:start)
    runAndNotify "Zapret" "VPN monitor started." sudo -n /run/current-system/sw/bin/systemctl start zapret-vpn-monitor.service
    ;;
  zapret:stop)
    runAndNotify "Zapret" "VPN monitor stopped." sudo -n /run/current-system/sw/bin/systemctl stop zapret-vpn-monitor.service
    ;;
  zapret:status)
    if monitor=$(systemctl show --property=ActiveState --value zapret-vpn-monitor.service 2>&1) &&
      service=$(systemctl show --property=ActiveState --value zapret.service 2>&1); then
      notify-send --app-name="Zapret" -- "Zapret" "$(printf 'VPN monitor: %s\nZapret service: %s' "$monitor" "$service")"
    else
      notify-send --app-name="Zapret" --urgency=critical -- "Zapret status unavailable" "${service:-$monitor}"
      exit 1
    fi
    ;;
  *)
    exit 2
    ;;
esac
