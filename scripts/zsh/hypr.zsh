hypr() {
  local hypr_dir="$HOME/.config/hypr"
  case "$1" in
    edit)
      yazi "$hypr_dir"
      ;;
    tree)
      if command -v eza >/dev/null 2>&1; then
        eza --tree --icons=always "$hypr_dir"
      else
        find -L "$hypr_dir" -not -path '*/.*' | sort
      fi
      ;;
    copy)
      copy hypr "${@:2}"
      ;;
    reload)
      hyprctl reload
      ;;
    clients)
      hyprctl clients
      ;;
    *)
      echo "Usage: hypr <command> [arguments]"
      echo ""
      echo "Commands:"
      echo "  edit"
      echo "  tree"
      echo "  copy [raw]"
      echo "  reload"
      echo "  clients"
      ;;
  esac
}

# Autocompletion for hypr
_hypr_completion() {
  local -a subcommands
  subcommands=(edit tree copy reload clients)
  if (( CURRENT == 2 )); then
    compadd -- $subcommands
  elif (( CURRENT == 3 )) && [[ "$words[2]" == "copy" ]]; then
    compadd -- raw
  fi
}
compdef _hypr_completion hypr
