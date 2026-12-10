umb() {
  local cfg_dir="$HOME/.config/umbriel"

  case "$1" in
    copy)
      copy umb "${@:2}"
      ;;

    edit)
      yazi "$cfg_dir"
      ;;

    keybinds)
      umbriel msg cheatsheet-open
      ;;

    reload)
      umbriel msg config-reload
      ;;

    tree)
      if command -v eza >/dev/null 2>&1; then
        eza --tree --icons=always "$cfg_dir"
      else
        find -L "$cfg_dir" -type f | sort
      fi
      ;;

    windows)
      umbriel windows
      ;;

    *)
      echo "Usage: umb <command> [arguments]"
      echo ""
      echo "Commands:"
      echo "  copy"
      echo "  copy raw"
      echo "  edit"
      echo "  keybinds"
      echo "  reload"
      echo "  tree"
      echo "  windows"
      ;;
  esac
}

# Autocompletion for umb
_umb_completion() {
  local -a subcommands
  subcommands=(
    copy
    edit
    keybinds
    reload
    tree
    windows
  )

  if (( CURRENT == 2 )); then
    compadd -- $subcommands
  elif (( CURRENT == 3 )) && [[ "${words[2]}" == copy ]]; then
    compadd -- raw
  fi
}

compdef _umb_completion umb
