# shellcheck shell=bash
device="$PTT_DEVICE"
button="$PTT_BUTTON"

# Prints one "ID SERIAL DEFAULT KIND MUTED ROUTE" line per hardware microphone,
# plus the default source even if it is virtual. Other virtual sources
# (e.g. screen-share audio) are not microphones and are left alone.
#
# pw-dump is used because "wpctl list" hides nodes with a link group,
# including the loopback source WirePlumber creates for Bluetooth headsets.
#
# KIND is loopback, bluetooth or other. A Bluetooth loopback has a mute on
# the node itself and another on the headset route, which only exists in
# headset mode. MUTED is "mixed" when the two disagree and "unknown" when
# no mute state is reported. ROUTE is the active route index, or "-".
#
# Internal sources are skipped: applications cannot see them, and the one
# behind a Bluetooth loopback shares its route, so muting it separately
# could undo a change made through the loopback.
list_sources() {
  # shellcheck disable=SC2016
  timeout 0.5 pw-dump 2>/dev/null | jq -r '
    def mute_of: if . == null then null else .mute end;

    (map(select(.type == "PipeWire:Interface:Metadata"
        and .props["metadata.name"] == "default")
      | .metadata[]? | select(.key == "default.audio.source")
      | .value.name?) | first) as $default
    | (map(select(.type == "PipeWire:Interface:Device")
        | {key: (.id | tostring), value: (.info.params.Route? // [])})
      | from_entries) as $routes
    | .[]
    | select(.type == "PipeWire:Interface:Node")
    | (.info.props // {}) as $p
    | select(($p["media.class"] // "")
        | startswith("Audio/Source") and . != "Audio/Source/Internal")
    | ($p["node.name"] != null and $p["node.name"] == $default) as $is_default
    | select($is_default or $p["device.id"] != null)
    | (if $p["bluez5.loopback"] == true then "loopback"
       elif $p["device.api"] == "bluez5" then "bluetooth"
       else "other" end) as $kind
    | ([.info.params.Props[]? | select(has("mute"))] | first | mute_of) as $node
    | ([$routes[$p["device.id"] | tostring][]?
        | select((.device | tostring) == ($p["card.profile.device"] | tostring))
        | select(.props != null and (.props | has("mute")))] | first) as $active
    | ($active | if . == null then null else .props.mute end) as $route
    | (if $kind == "loopback" then [$node, $route]
       elif $route != null then [$route]
       else [$node] end
       | map(select(. != null)) | unique) as $mutes
    | [.id, $p["object.serial"], (if $is_default then 1 else 0 end), $kind,
       (if $mutes == [true] then "1"
        elif $mutes == [false] then "0"
        elif $mutes == [] then "unknown"
        else "mixed" end),
       ($active | if . == null then "-" else .index end)]
    | join(" ")
  '
}

# Usage: set_source_mute ID KIND 0|1
set_source_mute() {
  local id="$1" kind="$2" mute="$3" value=false

  if [ "$kind" = "loopback" ]; then
    # In headset mode wpctl only changes the route, so set the node too.
    if [ "$mute" = "1" ]; then
      value=true
    fi
    timeout 1 pw-cli set-param "$id" Props "{ mute: $value }" \
      </dev/null >/dev/null 2>&1 || true
  fi

  timeout 1 wpctl set-mute "$id" "$mute" </dev/null >/dev/null 2>&1
}

# Fallback for when the microphones cannot be listed.
mute_default() {
  timeout 1 wpctl set-mute @DEFAULT_AUDIO_SOURCE@ 1 \
    </dev/null >/dev/null 2>&1 || true
}

mute_all() {
  local sources id serial is_default kind muted route

  sources=$(list_sources) || sources=""
  while read -r id serial is_default kind muted route; do
    if [ -n "$id" ]; then
      set_source_mute "$id" "$kind" 1 || true
    fi
  done <<< "$sources"

  if [ -z "$sources" ]; then
    mute_default
  fi
}

if [ "${1:-}" = "--mute-all" ]; then
  mute_all
  exit 0
fi

state_file="$RUNTIME_DIRECTORY/held"
source_file="$RUNTIME_DIRECTORY/source"
applied_file="$RUNTIME_DIRECTORY/applied"
override_file="$RUNTIME_DIRECTORY/override"
pending_file="$RUNTIME_DIRECTORY/pending"
route_file="$RUNTIME_DIRECTORY/route"
settle_file="$RUNTIME_DIRECTORY/settle"
lock_file="$RUNTIME_DIRECTORY/lock"

# All microphones follow the button together, because an application can
# record from a non-default one. Manual changes are detected on the default
# microphone, which sound controls act on, and apply to the others too.
sync_state() {
  # Explicit calls (button events, startup, device
  # (re)connect) always force the state. Periodic watchdog
  # calls (no argument) instead check whether the default
  # microphone's mute state was changed manually (e.g. from
  # the sound control center) and, if so, keep that state
  # until the next button event or source change.
  local explicit=0
  local requested_state=""

  if [ $# -ge 1 ]; then
    explicit=1
    requested_state="$1"
  fi

  (
    flock -x 200

    if [ "$explicit" = "1" ]; then
      # A button event (or any other explicit call) always
      # wins: leave override mode and force the requested
      # state.
      printf '0\n' > "$override_file"
      printf '%s\n' "$requested_state" > "$state_file"
      rm -f "$pending_file"
    fi

    local held
    { read -r held < "$state_file"; } 2>/dev/null || held=0

    case "$held" in
      0|1)
        ;;
      *)
        held=0
        printf '0\n' > "$state_file"
        ;;
    esac

    local target_mute=$((1 - held))

    local sources="" id serial is_default kind muted route
    local source_id="" source_serial="" source_kind="" actual_mute=""
    local source_route="" now_ms="${EPOCHREALTIME//[!0-9]/}"
    now_ms=$((now_ms / 1000))
    sources=$(list_sources) || sources=""

    while read -r id serial is_default kind muted route; do
      if [ "$is_default" = "1" ]; then
        source_id="$id"
        source_serial="$serial"
        source_kind="$kind"
        actual_mute="$muted"
        source_route="$route"
      fi
    done <<< "$sources"

    if [ -z "$source_id" ]; then
      # Do not carry a manual override or mute baseline across an
      # observed outage, even if PipeWire later reuses the IDs.
      rm -f "$source_file" "$applied_file" "$pending_file" "$route_file"
      printf '0\n' > "$override_file"

      # Do not leave the microphone open if listing fails on release.
      if [ "$explicit" = "1" ] && [ "$target_mute" = "1" ]; then
        mute_default
      fi
    else
      # Include the serial because PipeWire can reuse a removed node's ID.
      local source="$source_id $source_serial" last_source last_route
      { read -r last_source < "$source_file"; } 2>/dev/null || last_source=""
      { read -r last_route < "$route_file"; } 2>/dev/null || last_route=""
      if [ "$source" != "$last_source" ]; then
        # A different/recreated source is not a manual mute change.
        # Apply the held-button state before establishing its baseline.
        printf '0\n' > "$override_file"
        rm -f "$applied_file" "$pending_file"
        printf '%s\n' "$source" > "$source_file"
      fi
      if [ "$source $source_route" != "$last_source $last_route" ]; then
        # WirePlumber restores the saved mute shortly after a route
        # becomes active, e.g. when a headset enters headset mode.
        rm -f "$pending_file"
        printf '%s\n' "$source_route" > "$route_file"
        printf '%s\n' "$now_ms" > "$settle_file"
      fi

      local override last_applied settle_ms pending_ms skip=0
      { read -r override < "$override_file"; } 2>/dev/null || override=0
      { read -r last_applied < "$applied_file"; } 2>/dev/null || last_applied=""
      { read -r settle_ms < "$settle_file"; } 2>/dev/null || settle_ms=0

      # A manual change replaces the button state until it is cleared.
      if [ "$override" = "1" ] && [ -n "$last_applied" ]; then
        target_mute="$last_applied"
      fi

      if [ "$explicit" != "1" ] && [ "$last_applied" = "$target_mute" ]; then
        if [ "$actual_mute" = "$target_mute" ] || [ "$actual_mute" = "unknown" ]; then
          rm -f "$pending_file"
          skip=1
        elif [ $((now_ms - settle_ms)) -ge 2000 ]; then
          # Changed manually. Wait before trusting it: right after a
          # button event the reported state can still be the previous one.
          if ! { read -r pending_ms < "$pending_file"; } 2>/dev/null; then
            printf '%s\n' "$now_ms" > "$pending_file"
            skip=1
          elif [ $((now_ms - pending_ms)) -lt 300 ]; then
            skip=1
          else
            # Apply it as well, since a sound control changes only one
            # of the two mutes of a Bluetooth loopback.
            target_mute=$((1 - last_applied))
            printf '1\n' > "$override_file"
            rm -f "$pending_file"
          fi
        fi
      fi

      if [ "$skip" != "1" ]; then
        # PipeWire/WirePlumber may be temporarily unavailable
        # while starting, restarting, or recreating an audio
        # source. Retry locally, then let the watchdog retry
        # later.
        for _ in 1 2 3 4 5; do
          if set_source_mute "$source_id" "$source_kind" "$target_mute"; then
            printf '%s\n' "$target_mute" > "$applied_file"
            break
          fi

          sleep 0.2
        done
      fi
    fi

    while read -r id serial is_default kind muted route; do
      if [ -n "$id" ] && [ "$is_default" != "1" ] \
        && [ "$muted" != "$target_mute" ]
      then
        set_source_mute "$id" "$kind" "$target_mute" || true
      fi
    done <<< "$sources"
  ) 200>"$lock_file"
}

# Start with the button released and request mute.
rm -f "$source_file" "$applied_file" "$pending_file" "$route_file" "$settle_file"
printf '0\n' > "$state_file"
printf '0\n' > "$override_file"
sync_state 0

# Print one line whenever a node or device is added or changed, or the
# default microphone changes, which pw-mon does not report. Client events
# are left out because every pass creates some.
watch_events() {
  {
    pw-mon --no-colors --hide-props --hide-params 2>/dev/null &
    pw-metadata --monitor --name default 2>/dev/null &
    wait
  } | grep --line-buffered \
    -e 'type: PipeWire:Interface:Node ' \
    -e 'type: PipeWire:Interface:Device ' \
    -e "key:'default.audio.source'"
}

# Re-apply the desired state after PipeWire events, and every
# three seconds in case one is missed, unless the mute state
# was changed manually in the meantime. This matters when a
# microphone appears, or when WirePlumber recreates or changes
# the default source after a device/profile transition.
(
  while true; do
    while true; do
      # Return soon to confirm a possible manual change.
      wait_time=3
      if [ -e "$pending_file" ]; then
        wait_time=0.3
      fi

      status=0
      read -r -t "$wait_time" _ || status=$?
      # Above 128 is a timeout; anything else means pw-mon ended.
      if [ "$status" -ne 0 ] && [ "$status" -le 128 ]; then
        break
      fi

      # A failed pass must not end the watchdog.
      sync_state || true

      # Collapse a burst of events into one more pass, so that a
      # change made during the pass above is not missed.
      if [ "$status" -eq 0 ]; then
        pending_events=0
        for _ in {1..500}; do
          read -r -t 0.05 _ || break
          pending_events=1
        done
        if [ "$pending_events" = "1" ]; then
          sync_state || true
        fi
      fi
    done < <(watch_events)

    # PipeWire is unavailable or restarting.
    sync_state || true
    sleep 1
  done
) &

watchdog_pid=$!

# Attempt mute on shell exit without waiting for the state lock.
# Limit the attempt to one second; ExecStopPost also attempts mute
# when the process exits unexpectedly or this trap cannot run.
cleanup() {
  trap - EXIT INT TERM
  kill "$watchdog_pid" 2>/dev/null || true
  timeout 1 "$0" --mute-all || true
}

# Exit on INT/TERM so the EXIT trap runs cleanup instead of
# returning to the event loop.
trap 'exit 0' INT TERM
trap cleanup EXIT

while true; do
  if [ -e "$device" ]; then
    # Treat a new/reconnected input device as released and request mute.
    sync_state 0

    # evtest terminates when the device disappears or fails.
    # Process substitution keeps the event loop independent
    # from pipeline/subshell semantics. grep drops mouse motion,
    # which is expensive to read line by line in bash.
    while read -r line; do
      case "$line" in
        *"SYN_DROPPED"*)
          # Queue overflow may lose a release event and leave the mic open.
          # Exit through mute cleanup; systemd restarts with a fresh reader
          # and released state. If still held, release and press again.
          printf '%s\n' 'PTT: input events lost; restarting muted' >&2
          exit 1
          ;;

        *"(EV_KEY)"*"code $button ("*"value 1")
          sync_state 1
          ;;

        *"(EV_KEY)"*"code $button ("*"value 0")
          sync_state 0
          ;;
      esac
    done < <(
      stdbuf -oL evtest "$device" 2>/dev/null \
        | grep --line-buffered -e SYN_DROPPED -e "(EV_KEY), code $button ("
    )

    # Request mute after input-device loss or an evtest failure.
    sync_state 0
  fi

  # Interruptible sleep: bash runs traps immediately during
  # the builtin wait, but not while a foreground sleep runs.
  sleep 2 &
  wait $! || true
done
