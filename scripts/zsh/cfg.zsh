typeset -g _cfg_checkout_dir=
if [[ "${1-}" == --cfg-checkout ]]; then
  _cfg_checkout_dir="${2-}"
fi

cfg() {
  local cfg_dir="${FLAKE-}"

  case "$1" in
    copy)
      copy cfg "${@:2}"
      ;;

    discard) (
      local expected_dir="$_cfg_checkout_dir" checkout_dir repo_root confirm

      if [[ -z "$expected_dir" ]]; then
        echo "Error: the NixOS checkout path was not configured for cfg." >&2
        return 1
      fi

      checkout_dir="${expected_dir:P}"
      if [[ -z "$cfg_dir" || ! -d "$cfg_dir" || "${cfg_dir:P}" != "$checkout_dir" ]]; then
        echo "Error: FLAKE must point to the NixOS checkout at $expected_dir." >&2
        return 1
      fi

      # Keep validation and destructive commands bound to the same checkout.
      builtin cd -q -P -- "$checkout_dir" || return
      unset GIT_DIR GIT_WORK_TREE GIT_COMMON_DIR GIT_INDEX_FILE || return
      if ! repo_root=$(git rev-parse --show-toplevel) || [[ "$repo_root" != "$checkout_dir" ]]; then
        echo "Error: $checkout_dir is not the root of a Git worktree." >&2
        return 1
      fi

      echo "This will run git reset --hard HEAD and git clean -fd."
      printf "Discard changes in %s? [y/N] " "$repo_root"

      if ! read -r confirm || [[ "$confirm" != "y" && "$confirm" != "Y" ]]; then
        echo "Aborted."
        return 1
      fi

      if [[ ! "$repo_root" -ef . ]]; then
        echo "Error: the verified checkout moved during confirmation." >&2
        return 1
      fi

      if ! git reset --hard HEAD; then
        echo "Error: git reset failed." >&2
        return 1
      fi

      if ! git clean -fd; then
        echo "Error: git clean failed." >&2
        return 1
      fi
    ) ;;

    diff)
      if (( $# != 1 )); then
        echo "Usage: cfg diff" >&2
        return 1
      fi
      echo "Staged changes:"
      git --no-pager -C "$cfg_dir" diff --color=always --cached || return
      echo "Unstaged changes:"
      git --no-pager -C "$cfg_dir" diff --color=always
      ;;

    edit)
      yazi "$cfg_dir"
      ;;

    fmt)
      echo "Formatting Nix files..."

      if [[ ! -f "$cfg_dir/flake.nix" ]]; then
        echo "Error: flake.nix not found: $cfg_dir/flake.nix" >&2
        return 1
      fi

      # nix fmt must be run from the flake directory;
      # passing $cfg_dir directly does not work reliably.
      (
        cd "$cfg_dir" || exit 1
        command nix fmt .
      ) || {
        echo "Error: nix fmt failed." >&2
        return 1
      }

      echo "Done."
      ;;

    log)
      git -C "$cfg_dir" log --oneline
      ;;

    rewind)
      if [[ -z "$2" ]]; then
        echo "Usage: cfg rewind <commit>"
        return 1
      fi

      local target branch
      target=$(git -C "$cfg_dir" rev-parse --verify --quiet "$2^{commit}") || {
        echo "Error: Invalid commit." >&2
        return 1
      }

      branch=$(git -C "$cfg_dir" symbolic-ref --quiet --short HEAD) || {
        echo "Error: HEAD is detached. Check out a branch first." >&2
        return 1
      }

      if [[ -n "$(git -C "$cfg_dir" status --porcelain)" ]]; then
        echo "Error: uncommitted changes would be lost. Commit them or run 'cfg discard' first." >&2
        return 1
      fi

      echo "Commits that will be dropped from '$branch':"
      git -C "$cfg_dir" log --oneline "$target"..HEAD

      echo
      echo "This will hard reset to '$2' and FORCE PUSH to origin/$branch, rewriting remote history."
      printf "Type the commit hash again to confirm: "
      read -r confirm_hash

      if [[ "$confirm_hash" != "$2" ]]; then
        echo "Confirmation did not match. Aborted."
        return 1
      fi

      # Push first, so a failed push leaves the local branch untouched.
      # --force-with-lease refuses to overwrite remote commits we have not seen.
      if ! git -C "$cfg_dir" push --force-with-lease origin "${target}:refs/heads/${branch}"; then
        echo "Error: Remote history was not rewritten; local branch is unchanged." >&2
        echo "The remote may have changed since your last fetch." >&2
        return 1
      fi

      if ! git -C "$cfg_dir" reset --hard "$target"; then
        echo "Error: Remote was rewritten but local reset failed." >&2
        return 1
      fi
      ;;

    ship)
      if (( $# != 1 )); then
        echo "Usage: cfg ship" >&2
        return 1
      fi

      cfg fmt || return
      (
        cd "$cfg_dir" || exit 1
        ship
      )
      ;;

    status)
      git -C "$cfg_dir" status
      ;;

    track)
      if ! git -C "$cfg_dir" add .; then
        echo "Error: Failed to stage changes." >&2
        return 1
      fi
      ;;

    tree)
      eza --tree --icons=always "$cfg_dir"
      ;;

    "")
      return 0
      ;;

    *)
      echo "Usage: cfg <command> [arguments]"
      echo
      echo "Commands:"
      echo "  copy [raw]"
      echo "  discard"
      echo "  diff"
      echo "  edit"
      echo "  fmt"
      echo "  log"
      echo "  rewind <commit>"
      echo "  ship"
      echo "  status"
      echo "  track"
      echo "  tree"
      return 1
      ;;
  esac
}

# Autocompletion for cfg.
_cfg_completion() {
  local -a subcommands
  subcommands=(
    copy
    discard
    diff
    edit
    fmt
    log
    rewind
    ship
    status
    track
    tree
  )

  if (( CURRENT == 2 )); then
    compadd -- $subcommands
  elif (( CURRENT == 3 )) && [[ "$words[2]" == copy ]]; then
    compadd -- raw
  fi
}

compdef _cfg_completion cfg
