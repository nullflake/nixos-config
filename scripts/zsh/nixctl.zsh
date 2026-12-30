typeset -gA _nixctl_shortcuts=(
  b boot
  c clean
  d diff
  f find
  l list
  lc livecheck
  rb rollback
  s search
  sw switch
  u update
  v verify
)

_nixctl_usage() {
  print -r -- 'Usage: nixctl <command> [arguments]
n is an alias for nixctl.

Commands:
  boot, b                     Build and set the next boot entry
  clean, c                    Remove old generations, keeping 1
  clean keep <N>              Remove old generations, keeping N
  diff, d                     Compare packages with the previous generation
  diff <gen>-<gen>            Compare packages between two generations
  find, f <query> [--fzf]     Search store paths; --fzf picks one and opens it in Yazi
  list, l                     List system generations
  livecheck, lc [--details]   Check flake inputs and independent pins without updating
  livecheck <input> [--details]
                              List new upstream commits; --details adds dates and messages
  livecheck <input> <commit>  Show the message and changed files of one commit
  rollback, rb                Switch back to the previous generation
  search, s <query>           Search packages (see nixctl search --help)
  search --options <query>    Search NixOS and Home Manager options
  search <--status | --logs> [--stable]
                              Show the index refresh service status or recent logs
  switch, sw                  Build and activate the current configuration
  update, u                   Update flake inputs and pins, validate, build and switch
  verify, v                   Verify and repair the Nix store'
}

# Manage the NixOS system, generations and package search (short: n).
nixctl() {
  local subcommand="${1-}"
  subcommand="${_nixctl_shortcuts[$subcommand]:-$subcommand}"

  case "$subcommand" in
    boot)
      nh os boot
      ;;
    clean)
      local keep_count=1

      case "$2" in
        "")
          keep_count=1
          ;;
        keep)
          if [[ -z "$3" || ! "$3" =~ ^[0-9]+$ ]]; then
            echo "Usage: nixctl clean keep <N>"
            return 1
          fi
          keep_count="$3"
          ;;
        *)
          echo "Usage: nixctl clean | nixctl clean keep <N>"
          return 1
          ;;
      esac

      nh clean all --keep "$keep_count"
      ;;
    diff)
      local profile="/nix/var/nix/profiles/system"
      local current_gen
      local previous_gen
      local range="$2"

      if [[ -n "$range" ]]; then
        if [[ ! "$range" =~ ^[0-9]+-[0-9]+$ ]]; then
          echo "Usage: nixctl diff [<generation>-<generation>]"
          return 1
        fi

        previous_gen="${range%%-*}"
        current_gen="${range##*-}"
      else
        current_gen="$(
          sudo nix-env --list-generations --profile "$profile" |
            awk '$NF == "(current)" { print $1 }'
        )"

        previous_gen="$(
          sudo nix-env --list-generations --profile "$profile" |
            awk -v current="$current_gen" '$1 < current { gen = $1 } END { print gen }'
        )"

        if [[ -z "$current_gen" || -z "$previous_gen" ]]; then
          echo "Error: could not find current and previous system generations." >&2
          return 1
        fi
      fi

      if [[ ! -e "$profile-${previous_gen}-link" ]]; then
        echo "Error: generation $previous_gen does not exist." >&2
        return 1
      fi

      if [[ ! -e "$profile-${current_gen}-link" ]]; then
        echo "Error: generation $current_gen does not exist." >&2
        return 1
      fi

      sudo nvd diff \
        "$profile-${previous_gen}-link" \
        "$profile-${current_gen}-link"
      ;;
    find)
      if [[ -z "$2" ]]; then
        echo "Usage: nixctl find <query> [--fzf]"
        return 1
      fi
      if [[ "$3" == --fzf || "$2" == --fzf ]]; then
        local query="$2"
        [[ "$query" == --fzf ]] && query="$3"
        local target=$(find /nix/store -maxdepth 1 -name "*$query*" | fzf)
        [[ -n "$target" ]] && yazi "$target"
      else
        find /nix/store -maxdepth 1 -name "*$2*"
      fi
      ;;
    list)
      sudo nix-env --list-generations --profile /nix/var/nix/profiles/system
      ;;
    livecheck)
      if [[ -n "$FLAKE" ]]; then
        nix-livecheck --flake "$FLAKE" "${@:2}"
      else
        nix-livecheck "${@:2}"
      fi
      ;;
    rollback)
      sudo nixos-rebuild switch --rollback && rehash
      ;;
    search)
      if [[ "$2" == "--options" ]]; then
        package-index options "${@:3}"
        return $?
      fi

      local search_action="$2"
      [[ "$search_action" == "--stable" ]] && search_action="$3"
      if [[ "$search_action" == "--status" || "$search_action" == "--logs" ]]; then
        local search_service='package-search-refresh@*.service'
        if (( $# == 3 )) && [[ "$2" == "--stable" || "$3" == "--stable" ]]; then
          search_service='package-search-refresh-stable@*.service'
        elif (( $# != 2 )) || [[ "$2" != "$search_action" ]]; then
          echo "Usage: nixctl search <--status | --logs> [--stable]" >&2
          return 1
        fi
        case "$search_action" in
          --status)
            systemctl --user list-units --all --no-pager "$search_service"
            ;;
          --logs)
            journalctl --user --user-unit "$search_service" -n 20 --no-pager
            ;;
        esac
      else
        package-index search "${@:2}"
      fi
      ;;
    switch)
      nh os switch && rehash
      ;;
    update)
      if [[ -z "$FLAKE" ]]; then
        echo "Error: \$FLAKE is unset." >&2
        return 1
      fi

      local rc=0
      local -a failed_pins=()

      echo "Updating flake inputs..."
      if ! nix flake update --flake "$FLAKE"; then
        echo "Error: flake update failed." >&2
        return 1
      fi

      # Refresh independent pins even if one upstream is unavailable.
      echo "Updating Helium pin..."
      if ! helium update; then
        echo "Warning: Helium update failed; continuing with the current pin." >&2
        failed_pins+=("Helium")
      fi
      echo "Updating Claude Code pin..."
      if ! claude-pin; then
        echo "Warning: Claude Code update failed; continuing with the current pin." >&2
        failed_pins+=("Claude Code")
      fi
      echo "Updating Obsidian pin..."
      if ! obsidian-pin; then
        echo "Warning: Obsidian update failed; continuing with the current pin." >&2
        failed_pins+=("Obsidian")
      fi
      echo "Updating Proton Mail and Proton Pass pins..."
      if ! proton-pin; then
        echo "Warning: Proton update incomplete; continuing with the current pins." >&2
        failed_pins+=("Proton")
      fi

      echo "Validating configuration (nix flake check)..."
      if ! nix flake check "$FLAKE" --no-build; then
        rc=1
        echo "Error: flake check failed. Not switching." >&2
        echo "Run 'cfg diff' to review the flake.lock and package pin changes." >&2
      else
        echo "Building and switching..."
        if nh os switch "$FLAKE"; then
          rehash
        else
          rc=$?
          echo "Error: switch failed (exit $rc). Run 'cfg diff' to review the flake.lock and package pin changes." >&2
        fi
      fi

      # Repeat pin failures here; the build output buries the earlier warnings.
      if (( $#failed_pins )); then
        echo "Warning: pins not fully updated: ${(j:, :)failed_pins}" >&2
      fi
      return $rc
      ;;
    verify)
      echo "Verifying and repairing nix store..."
      sudo nix-store --verify --check-contents --repair
      ;;
    -h|--help)
      _nixctl_usage
      ;;
    *)
      _nixctl_usage
      return 1
      ;;
  esac
}

alias n=nixctl

# Autocompletion for nixctl; Zsh expands the n alias before completing.
_nixctl_completion() {
  if (( CURRENT == 2 )); then
    local -a commands
    commands=("${(@ov)_nixctl_shortcuts}")
    local shortcut
    for shortcut in "${(@ok)_nixctl_shortcuts}"; do
      commands+=("$shortcut:${_nixctl_shortcuts[$shortcut]}")
    done
    _describe 'nixctl command' commands
    return $?
  fi

  local subcommand="$words[2]"
  subcommand="${_nixctl_shortcuts[$subcommand]:-$subcommand}"
  case "$subcommand" in
    clean)
      local -a clean_opts
      clean_opts=(keep)
      compadd $clean_opts
      ;;
    find)
      local -a find_opts
      find_opts=(--fzf)
      compadd -- $find_opts
      ;;
    livecheck)
      [[ "$words[CURRENT-1]" == --flake ]] && { _files -/; return; }
      if (( CURRENT == 3 )) || [[ CURRENT -eq 4 && "$words[3]" == --details ]]; then
        compadd -- ${(f)"$(nixctl livecheck --list-inputs 2>/dev/null)"}
      fi
      compadd -- --help --flake --details
      ;;
    search)
      if (( CURRENT == 3 )); then
        compadd -- --options --offline --status --logs --stable --details --limit --all --set --top-level
      elif [[ "$words[3]" == "--options" ]]; then
        [[ "$words[CURRENT-1]" == "--limit" ]] && return
        local -a scopes
        if (( ! ${words[(Ie)--nixos]} && ! ${words[(Ie)--home-manager]} )); then
          scopes=(--nixos --home-manager)
        fi
        compadd -- --help --limit --stable --offline --details --channel --json "${scopes[@]}"
      elif (( ${words[(Ie)--status]} || ${words[(Ie)--logs]} )); then
        compadd -- --stable
      else
        case "$words[CURRENT-1]" in
          --set|--limit) return ;;
        esac
        if [[ "$words[3]" == "--stable" && CURRENT -eq 4 ]]; then
          compadd -- --offline --status --logs --details --limit --all --set --top-level
        else
          compadd -- --offline --stable --details --limit --all --set --top-level
        fi
      fi
      ;;
  esac
}
compdef _nixctl_completion nixctl
