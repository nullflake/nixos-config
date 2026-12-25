runAndNotify() {
  local title="$1" success="$2" output
  shift 2
  if output=$(NO_COLOR=1 "$@" </dev/null 2>&1); then
    output="${output:-$success}"
    notify-send --app-name="$title" -- "$title" "${output:0:600}" || :
  else
    notify-send --app-name="$title" --urgency=critical -- "$title request failed" "${output:0:600}"
    return 1
  fi
}

writeVpnState() {
  local file="$1" state="$2" temporary
  if temporary=$(mktemp "$file.XXXXXX"); then
    if ! printf '%s %s\n' "$state" "$EPOCHSECONDS" > "$temporary" || ! mv -fT -- "$temporary" "$file"; then
      rm -f -- "$temporary"
    fi
  fi
}

changeVpn() (
  local action="$1" success="$2" stateFile="${XDG_RUNTIME_DIR:-}/context-menu-vpn.state" output
  shift 2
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
  writeVpnState "$stateFile" "$action"
  # Proton reports disconnection before waiting for its follow-up tasks.
  if output=$(NO_COLOR=1 "$@" </dev/null 2>&1) ||
    [[ "$action" == disconnect && $'\n'"$output"$'\n' == *$'\nDisconnected.\n'* ]]; then
    rm -f -- "$stateFile"
    if [[ "$action" == disconnect ]]; then output="$success"; fi
    output="${output:-$success}"
    notify-send --app-name="Proton VPN" -- "Proton VPN" "${output:0:600}" || :
  else
    writeVpnState "$stateFile" "$action-failed"
    notify-send --app-name="Proton VPN" --urgency=critical -- "Proton VPN request failed" "${output:0:600}" || :
    exit 1
  fi
)

networkStatus() {
  local connection="Unavailable" proton="Unavailable" zapret="Unavailable"
  local connections units type state device name
  local wired=false wireless=false other=false vpnActive=false protonConnected=false
  if connections=$(LC_ALL=C timeout 1s nmcli --terse --escape no --fields TYPE,STATE,DEVICE,NAME connection show --active 2>/dev/null); then
    connection="Disconnected"
    proton="Disconnected"
    while IFS=: read -r type state device name; do
      case "$type" in
        vpn|wireguard|tun)
          if [[ "$state" != deactivated ]]; then vpnActive=true; fi
          if [[ "$device" == proton0 || "$name" == 'ProtonVPN '* ]]; then
            case "$state" in
              activated) proton="Connected"; protonConnected=true ;;
              activating) if [[ "$proton" != Connected ]]; then proton="Connecting…"; fi ;;
              deactivating) if [[ "$proton" == Disconnected ]]; then proton="Disconnecting…"; fi ;;
              unknown) if [[ "$proton" == Disconnected ]]; then proton="Unavailable"; fi ;;
            esac
          fi
          ;;
        *)
          if [[ "$state" == activated && -n "$device" && "$device" != -- ]]; then
            case "$type" in
              ethernet|802-3-ethernet) wired=true ;;
              wifi|802-11-wireless) wireless=true ;;
              bridge|bond|vlan|gsm|cdma|pppoe) other=true ;;
            esac
          fi
          ;;
      esac
    done <<< "$connections"
    case "$wired:$wireless:$other" in
      true:true:*) connection="Connected: Ethernet + Wi-Fi" ;;
      true:false:*) connection="Connected: Ethernet" ;;
      false:true:*) connection="Connected: Wi-Fi" ;;
      false:false:true) connection="Connected" ;;
    esac
  fi

  local runtime="${XDG_RUNTIME_DIR:-}" action timestamp
  if [[ -n "$runtime" && -r "$runtime/context-menu-vpn.state" ]] &&
    read -r action timestamp 2>/dev/null < "$runtime/context-menu-vpn.state"; then
    case "$action" in
      connect|disconnect)
        # A terminated action may leave a marker. Only report it while the lock is held.
        if [[ -r "$runtime/context-menu-vpn.lock" ]] &&
          ! flock --shared --nonblock 9 9< "$runtime/context-menu-vpn.lock"; then
          if [[ "$action" == connect ]]; then proton="Connecting…"; else proton="Disconnecting…"; fi
        fi
        ;;
      connect-failed|disconnect-failed)
        if [[ "$timestamp" =~ ^[1-9][0-9]{0,11}$ ]] && (( EPOCHSECONDS >= timestamp && EPOCHSECONDS - timestamp < 120 )); then
          case "$action:$proton" in
            *:'Connecting…'|*:'Disconnecting…'|connect-failed:Connected|disconnect-failed:Disconnected) ;;
            connect-failed:*) proton="Connect failed" ;;
            disconnect-failed:*) proton="Disconnect failed" ;;
          esac
        fi
        ;;
    esac
  fi

  if units=$(LC_ALL=C timeout 1s systemctl show --property=Id,LoadState,ActiveState,Result,ExecCondition -- zapret-vpn-monitor.service zapret.service 2>/dev/null); then
    local unit="" load="" active="" result="" condition="" monitorState="" serviceState="" key value
    local conditionTerm='code=killed[[:space:]]*;[[:space:]]*status=15(/TERM)?([[:space:];}]|$)'
    while IFS='=' read -r key value; do
      case "$key" in
        Id) unit="$value" ;;
        LoadState) load="$value" ;;
        ActiveState) active="$value" ;;
        Result) result="$value" ;;
        ExecCondition) condition="$value" ;;
        '')
          if [[ "$load" == loaded ]]; then
            case "$unit" in
              zapret-vpn-monitor.service) monitorState="$active" ;;
              zapret.service)
                serviceState="$active"
                # The VPN guard can stop a start job while its preflight is still running.
                if [[ "$active" == failed && "$result" == signal && "$condition" =~ $conditionTerm ]]; then
                  serviceState="interrupted"
                fi
                ;;
            esac
          fi
          unit="" load="" active="" result="" condition=""
          ;;
      esac
    done <<< "$units"$'\n'
    case "$monitorState:$serviceState:$vpnActive" in
      *:active:*) zapret="Running" ;;
      failed:*:*|*:failed:*) zapret="Failed" ;;
      *:activating:*|activating:*:*) zapret="Starting…" ;;
      *:deactivating:*|deactivating:*:*) zapret="Stopping…" ;;
      active:inactive:true|active:interrupted:true) zapret="Paused by VPN" ;;
      *:interrupted:*) zapret="Failed" ;;
      active:inactive:false) zapret="Waiting" ;;
      inactive:inactive:*) zapret="Stopped" ;;
    esac
  fi

  # Every value is a fixed label selected above, never command output.
  printf '{"connection":"%s","proton":"%s","zapret":"%s","proton_connected":"%s"}\n' \
    "$connection" "$proton" "$zapret" "$protonConnected"
}

findSpeedTestServers() {
  local code="$1" name servers ids
  if ! name=$(jq -er --arg code "$code" '."3166-1"[] | select(.alpha_2 == $code) | .common_name // .name' \
    "${CONTEXT_MENU_COUNTRIES:?Speed test country data is missing}"); then
    printf 'Unknown country code: %s.\n' "$code" >&2
    return 1
  fi
  # Ookla lists Türkiye under its older English name.
  if [[ "$code" == TR ]]; then name="Turkey"; fi
  if ! servers=$(curl --disable --fail --silent --show-error --max-time 12 --get \
    --data-urlencode "search=$name" --data 'limit=100' --data 'engine=js' \
    https://www.speedtest.net/api/js/servers); then
    printf 'Could not load the Ookla server list for %s.\n' "$code" >&2
    return 1
  fi
  if ! ids=$(jq -er --arg code "$code" --arg name "$name" '
    [.[] | objects
      | select(if (.cc // "") != "" then (.cc | ascii_upcase) == $code else (.country // "" | ascii_downcase) == ($name | ascii_downcase) end)
      | .id | tostring | select(test("^[0-9]+$"))]
    | reduce .[] as $id ([]; if index($id) == null then . + [$id] else . end)
    | .[:3][]
  ' <<< "$servers"); then
    printf 'No Ookla test server found for %s.\n' "$code" >&2
    return 1
  fi
  printf '%s\n' "$ids"
}

measureSpeed() {
  local country="${1:-}" output summary ids server attempt exitCode
  local -a servers=("") arguments
  if [[ -n "$country" ]]; then
    if [[ ! "$country" =~ ^[a-zA-Z]{2}$ ]]; then
      printf '%s\n' "Enter a two-letter country code, for example DE." >&2
      return 1
    fi
    country="${country^^}"
    ids=$(findSpeedTestServers "$country") || return 1
    mapfile -t servers <<< "$ids"
  fi

  for attempt in "${!servers[@]}"; do
    server="${servers[attempt]}"
    arguments=(--format=jsonl)
    if [[ -n "$server" ]]; then arguments+=("--server-id=$server"); fi
    exitCode=0
    output=$(LC_ALL=C timeout 90s speedtest "${arguments[@]}" 2>&1) || exitCode=$?
    # Retry another server only when the latency check failed before measuring speeds.
    if (( exitCode == 0 || exitCode == 124 || attempt + 1 == ${#servers[@]} )) || ! jq -eRs '
      split("\n") | map(fromjson? | objects)
      | any(.[]; (.error // "" | ascii_downcase) == "latency test failed")
        and all(.[]; .type != "download" and .type != "upload" and .type != "result")
    ' <<< "$output" >/dev/null; then
      break
    fi
  done
  if (( exitCode == 124 )); then
    printf '%s\n' "The speed test timed out." >&2
    return 1
  fi
  if (( exitCode != 0 )); then
    jq -Rrs '
      split("\n") | map(fromjson? | objects) as $events
      | [$events[] | (.error // (select(.level == "error") | .message)) | strings | select(length > 0)] as $errors
      | if any($errors[]; test("network (is )?unreachable"; "i")) then
          if any($errors[]; test("latency test failed"; "i")) then
            "Could not reach the test server during the latency check."
          else "Could not reach the test server." end
        elif ($errors | length) > 0 then $errors | unique | join("\n") | @html
        else map(select(length > 0 and ((try fromjson catch null) | type != "object" and type != "array"))) | join("\n")
          | if length == 0 then "Speedtest did not complete." else @html end
        end
    ' <<< "$output" >&2
    return 1
  fi
  if ! summary=$(jq -eRrs '
    def twoDecimals: (. * 100 | round) / 100;
    def mbps: . / 125000 | twoDecimals;
    split("\n") | map(fromjson? | objects | select(.type == "result")) | last
    | select([.download.bandwidth, .upload.bandwidth, .ping.latency] | all(type == "number" and . >= 0))
    | "Download: \(.download.bandwidth | mbps) Mbps\nUpload: \(.upload.bandwidth | mbps) Mbps\nPing: \(.ping.latency | twoDecimals) ms"
      + (if .server.name then "\nServer: " + ([.server.name, .server.location, .server.country] | map(strings | select(length > 0)) | join(", ") | @html) else "" end)
  ' <<< "$output"); then
    printf '%s\n' "Speedtest ended without a complete result." >&2
    return 1
  fi
  printf '%s\n' "$summary"
}

runSpeedTest() (
  umask 077
  if [[ -z "${XDG_RUNTIME_DIR:-}" ]] ||
    ! { exec {speedLock}>>"$XDG_RUNTIME_DIR/context-menu-speed-test.lock"; }; then
    notify-send --app-name="Speed Test" --urgency=critical -- "Speed Test unavailable" "Could not open the speed test lock."
    exit 1
  fi
  if ! flock --exclusive --nonblock "$speedLock"; then
    notify-send --app-name="Speed Test" -- "Speed Test" "A speed test is already running."
    exit 1
  fi
  notify-send --app-name="Speed Test" -- "Speed Test" "Measuring your internet connection…" || :
  runAndNotify "Speed Test" "Test completed." measureSpeed "${1:-}"
)

noctaliaAction() {
  local title="$1" output
  shift
  if ! output=$(noctalia msg "$@" </dev/null 2>&1); then
    output="${output#error: }"
    notify-send --app-name="Context Menu" --urgency=critical -- "$title unavailable" "${output:-Noctalia could not complete the request.}" || :
    return 1
  fi
}

lampAction() {
  local output
  if ! output=$(lamp "$@" </dev/null 2>&1); then
    notify-send --app-name="Lamp" --urgency=critical -- "Lamp request failed" "${output:0:600}" || :
    return 1
  fi
}

case "${1:-}:${2:-}" in
  lamp:?*)
    shift
    lampAction "$@"
    ;;
  network:status)
    networkStatus
    ;;
  network:speedtest)
    runSpeedTest "${3:-}"
    ;;
  noctalia:action)
    shift 2
    noctaliaAction "$@"
    ;;
  vpn:connect)
    country="${3:-}"
    if [[ ! "$country" =~ ^[a-zA-Z]{2}$ ]]; then
      notify-send --app-name="Proton VPN" -- "Invalid country code" "Enter two letters, for example DE."
      exit 2
    fi
    changeVpn connect "Connection request completed." protonvpn connect --country "${country^^}"
    ;;
  vpn:disconnect)
    changeVpn disconnect "Disconnected." protonvpn disconnect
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
