# Copy text files from the current directory or a config preset.
copy() (
  emulate -L zsh
  setopt pipe_fail

  local preset usage='Usage: copy [cfg|hypr|umb] [raw]'
  case "$1" in
    cfg|hypr|umb) preset=$1; shift ;;
  esac

  if (( $# == 1 )) && [[ "$1" == --help || "$1" == -h ]]; then
    print -r -- "$usage"
    print -r -- 'Copy visible UTF-8 text files from the current directory, or select a config preset.'
    print -r -- 'Use raw to copy plain text instead of a file.'
    return 0
  fi
  if (( $# > 1 )) || [[ $# == 1 && "$1" != raw ]]; then
    print -ru2 -- "$usage"
    return 1
  fi

  local directory='' heading=. filename=directory.txt follow=-P mode="$1"
  local -a selection=(-name '.*' -prune -o -type f)
  case "$preset" in
    cfg)
      # Validate here so both 'copy cfg' and 'cfg copy' use the same checkout.
      _cfg_enter_checkout || return
      heading='~/Nixos'
      filename=nixos-config.txt
      follow=-L
      selection=(-path './assets/images' -prune -o -type f -not -path '*/.*')
      ;;
    hypr)
      directory="$HOME/.config/hypr"
      heading='~/.config/hypr'
      filename=hyprland-config.txt
      follow=-L
      selection=(-type f -name '*.lua')
      ;;
    umb)
      directory="$HOME/.config/umbriel"
      heading='~/.config/umbriel'
      filename=umbriel-config.txt
      follow=-L
      selection=(-type f -name '*.toml')
      ;;
  esac

  local headers=1
  if [[ "$mode" == raw && ( -z "$preset" || "$preset" == cfg ) ]]; then
    headers=0
  fi

  local temp_root=${TMPDIR:-${XDG_RUNTIME_DIR:-/tmp}}
  local output_dir output_file
  umask 077
  output_dir=$(mktemp -d -- "${temp_root:a}/.config-copy.XXXXXXXXXX") || return 1
  output_file="$output_dir/$filename"
  trap 'rm -f -- "$output_file"; rmdir -- "$output_dir"' EXIT
  trap 'exit 130' INT
  trap 'exit 143' TERM
  trap 'exit 129' HUP

  local label="copy${preset:+ $preset}"
  # Finish collecting every file before changing the clipboard.
  if ! (
    if [[ -n "$directory" ]]; then
      cd -q -- "${directory:a}" || exit 1
    fi
    find "$follow" . -mindepth 1 -samefile "$output_dir" -prune -o "${selection[@]}" -print0 |
      sort -z |
      python3 -I -c '
import codecs
import re
import shutil
import sys

heading, headers, preset = sys.argv[1:]
output = sys.stdout.buffer
control_bytes = re.compile(rb"[\x00-\x08\x0e-\x1f\x7f]")

def copy_utf8(source):
    decoder = codecs.getincrementaldecoder("utf-8")()
    try:
        while block := source.read(65536):
            if control_bytes.search(block):
                return False
            decoder.decode(block)
            output.write(block)
        decoder.decode(b"", final=True)
    except UnicodeDecodeError:
        return False
    return True

for path in sys.stdin.buffer.read().split(b"\0"):
    if not path:
        continue
    with open(path, "rb") as source:
        start = output.tell()
        if headers == "1":
            name = path[2:].decode("utf-8", "backslashreplace")
            name = name.replace("\r", r"\r").replace("\n", r"\n")
            output.write(f"### {heading}/{name}\n".encode())
        if preset:
            shutil.copyfileobj(source, output)
        elif not copy_utf8(source):
            # A non-text byte can occur after several valid blocks.
            output.seek(start)
            output.truncate()
            continue
        output.write(b"\n")
' "$heading" "$headers" "$preset"
  ) > "$output_file"; then
    print -ru2 -- "$label: could not collect all files; clipboard unchanged."
    return 1
  fi
  if [[ ! -s "$output_file" ]]; then
    print -ru2 -- "$label: no files to copy."
    return 1
  fi

  local rc=0 message='Copied to clipboard as text.'
  if [[ "$mode" == raw ]]; then
    wl-copy -t text/plain < "$output_file" || rc=$?
  else
    message="Copied to clipboard as file: $output_file"
    local uri
    uri=$(python3 -I -c 'import pathlib, sys; print(pathlib.Path(sys.argv[1]).as_uri())' "$output_file") ||
      return 1
    wl-copy -t text/uri-list <<< "$uri" || rc=$?
  fi
  if (( rc )); then
    print -ru2 -- "$label: wl-copy failed (exit $rc)."
    return "$rc"
  fi

  if [[ "$mode" != raw ]]; then
    # The URI must still point to a file when pasted.
    trap - EXIT
  fi
  print -r -- "$message"
)

_copy_completion() {
  if (( CURRENT == 2 )); then
    compadd -- cfg hypr umb raw --help
  elif (( CURRENT == 3 )) && [[ "${words[2]}" == (cfg|hypr|umb) ]]; then
    compadd -- raw
  fi
}

compdef _copy_completion copy
