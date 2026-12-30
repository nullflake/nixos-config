# Run one yt-dlp command; if the post has photos, save them with a second run.
_ig_fetch() {
  emulate -L zsh
  setopt pipe_fail no_multios

  local link=$1 messages
  local -i rc
  shift
  {
    messages=$("$@" --ignore-errors --ignore-no-formats-error -- "$link" \
      2>&1 >&3 3>&- | tee >(cat >&2))
    rc=$?
  } 3>&1

  # yt-dlp reports a photo as an error; any other error is a real failure.
  local -a errors=(${(M)${(f)messages}:#*ERROR:*})
  errors=(${errors:#*No video formats found*})
  (( rc != 0 && ( rc != 1 || $#errors ) )) && return rc

  if [[ "$messages" == *'No video formats found'* ]]; then
    print -r -- 'ig: saving photos'
    # The filter skips videos, which the first run has already downloaded.
    "$@" --ignore-no-formats-error --no-warnings --skip-download \
      --match-filters '!vcodec' --write-thumbnail --convert-thumbnails jpg -- "$link"
    return
  fi
  return rc
}

# Download Instagram videos and photos from links or the clipboard.
ig() {
  emulate -L zsh
  setopt extended_glob

  local usage='Usage: ig [link...]'
  if [[ "$1" == -h || "$1" == --help ]]; then
    print -r -- "$usage"
    print -r -- 'Download Instagram videos and photos to the downloads directory. Without a link, use the clipboard.'
    return 0
  fi

  local -a links=("$@")
  if (( $# == 0 )); then
    links=("$(wl-paste --no-newline --type text 2>/dev/null)")
  fi

  local link
  local -i i
  for (( i = 1; i <= $#links; i++ )); do
    link=${${links[i]##[[:space:]]#}%%[[:space:]]#}
    [[ "$link" == (www.|)instagram.com/* ]] && link="https://$link"
    if [[ "$link" != http(s|)://(www.|)instagram.com/[^[:space:]]## ]]; then
      print -ru2 -- 'ig: expected an Instagram link as an argument or in the clipboard'
      print -ru2 -- "$usage"
      return 2
    fi
    links[i]=$link
  done

  local -a options=(
    --ignore-config
    --paths "${XDG_DOWNLOAD_DIR:-$HOME/Downloads}"
    --output '%(uploader,channel,id).60B [%(id)s].%(ext)s'
  )
  # Helium encrypts its cookies with a key kept in the GNOME keyring.
  local -a session=(
    --cookies-from-browser "chromium+gnomekeyring:$HOME/.config/net.imput.helium"
  )

  local -i failed=0 rc
  for link in "${links[@]}"; do
    # Use the login session only when the post is not available without it.
    _ig_fetch "$link" yt-dlp "${options[@]}"
    rc=$?
    (( rc == 130 )) && return 130
    (( rc == 0 )) && continue

    print -ru2 -- 'ig: retrying with the Helium login session'
    _ig_fetch "$link" yt-dlp "${options[@]}" "${session[@]}"
    rc=$?
    (( rc == 130 )) && return 130
    (( rc == 0 )) && continue

    # Instagram changes often; the installed version may be too old for it.
    print -ru2 -- 'ig: retrying with the latest yt-dlp from nixpkgs-unstable'
    _ig_fetch "$link" nix run --refresh 'github:NixOS/nixpkgs/nixpkgs-unstable#yt-dlp' -- \
      "${options[@]}" "${session[@]}"
    rc=$?
    (( rc == 130 )) && return 130
    (( rc == 0 )) && continue

    print -ru2 -- "ig: could not download -> $link"
    failed=1
  done
  return failed
}
