# List the shell functions with the comment line above each definition.
fn() {
  local target_dir="${1:-$FLAKE/scripts/zsh}"
  if [[ ! -d "$target_dir" ]]; then
    echo "fn: directory not found -> $target_dir" >&2
    return 1
  fi
  awk '
    FNR == 1 { comment = "" }
    /^# / { comment = substr($0, 3); next }
    /^[a-zA-Z0-9-][a-zA-Z0-9_-]*[[:space:]]*\(\)/ {
      name = $0
      sub(/[[:space:]]*\(.*/, "", name)
      if (comment == "") print name
      else printf "%-8s  %s\n", name, comment
    }
    { comment = "" }
  ' "$target_dir"/*.zsh | LC_ALL=C sort -u -k1,1
}
