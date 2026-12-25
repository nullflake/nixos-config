# Create, mount and unmount VeraCrypt containers.
vc() {
  local usage='Usage: vc <mount|unmount> <name>
       vc create <name> <size>      FAT, AES, SHA-512; size such as 500M or 2G
       vc create <name> --custom    choose the options in VeraCrypt'

  if (( $# == 0 )) || [[ "$1" == -h || "$1" == --help ]]; then
    print -r -- "$usage"
    print -r -- "Create, mount or unmount ${VC_DIRECTORY:-the container directory}/<name>.hc."
    return 0
  fi

  if ! { [[ "$1" == (mount|unmount) ]] && (( $# == 2 )) } &&
     ! { [[ "$1" == create ]] && (( $# == 3 )) }; then
    print -ru2 -- "$usage"
    return 2
  fi

  if [[ -z "${VC_DIRECTORY:-}" ]]; then
    print -ru2 -- 'vc: container directory is not configured'
    return 1
  fi

  local name=$2
  if [[ -z "$name" || "$name" == . || "$name" == .. || "$name" == */* ]]; then
    print -ru2 -- 'vc: expected a container name without a directory'
    return 2
  fi

  local dst="$VC_DIRECTORY/$name"
  local src="$dst.hc"

  case "$1" in
    create)
      if [[ "$3" != --custom && ! "$3" =~ '^[1-9][0-9]*[MGT]$' ]]; then
        print -ru2 -- 'vc: expected a size such as 500M or 2G, or --custom'
        return 2
      fi
      if [[ -e "$src" || -L "$src" ]]; then
        print -ru2 -- "vc: already exists -> $src"
        return 1
      fi

      local -a options
      if [[ "$3" != --custom ]]; then
        options=(
          --size="$3" --volume-type=normal --encryption=AES --hash=SHA-512
          --filesystem=FAT --pim=0 --keyfiles= --random-source=/dev/urandom
        )
      fi
      veracrypt -t --create "$src" "${options[@]}" 2> >(sed -e '/Gtk-WARNING/d' -e '/^$/d' >&2)
      ;;
    mount)
      if [[ ! -f "$src" ]]; then
        echo "vc: container not found -> $src" >&2
        return 1
      fi
      mkdir -p -- "$dst" || return
      veracrypt -t "$src" "$dst" 2> >(sed -e '/Gtk-WARNING/d' -e '/^$/d' >&2)
      ;;
    unmount)
      veracrypt -t -d "$src" 2> >(sed -e '/Gtk-WARNING/d' -e '/^$/d' >&2) || {
        echo "vc: unmount failed" >&2
        return 1
      }
      ;;
  esac
}

_vc_completion() {
  if (( CURRENT == 2 )); then
    compadd -- create mount unmount
  elif (( CURRENT == 3 )) && [[ "$words[2]" == (mount|unmount) && -n "${VC_DIRECTORY:-}" ]]; then
    local -a names
    names=("$VC_DIRECTORY"/*.hc(N:t:r))
    compadd -- "${names[@]}"
  elif (( CURRENT == 4 )) && [[ "$words[2]" == create ]]; then
    compadd -- 100M 500M 1G 5G --custom
  fi
}
compdef _vc_completion vc
