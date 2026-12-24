# Launch Zsh, or open the history file in Micro with zsh history.
zsh() {
  if [[ "$1" == "history" ]]; then
    micro ~/.zsh_history
  else
    command zsh "$@"
  fi
}
