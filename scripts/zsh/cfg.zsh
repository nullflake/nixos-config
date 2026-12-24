_cfg_usage() {
  print -r -- "Usage: cfg <command> [arguments]

Commands:
  copy [raw]        Copy visible files outside assets/images as a file, or as text with raw
  discard           Discard uncommitted changes and untracked files
  diff              Show staged and unstaged changes
  edit              Open the repository in Yazi
  fmt               Format all Nix files
  log               Show the one-line commit history
  rewind <commit>   Hard reset the branch to a commit and force-push it
  ship              Format, stage, commit, rebase and push
  status            Show the working tree status
  track             Stage all changes
  tree              Show the repository as a tree"
}

# Manage the NixOS configuration repository.
cfg() (
  emulate -L zsh

  case "$1" in
    copy)
      copy cfg "${@:2}"
      ;;

    discard)
      _cfg_enter_checkout || return
      local repo_root="$PWD" branch_ref target confirm

      branch_ref=$(command git symbolic-ref --quiet HEAD) || branch_ref='(detached HEAD)'
      target=$(command git rev-parse --verify 'HEAD^{commit}') || return

      print -r -- "This will run git reset --hard HEAD and git clean -fd."
      printf 'Discard changes in %s on %s at %s? [y/N] ' "$repo_root" "${branch_ref#refs/heads/}" "$target"

      if ! read -r confirm || [[ "$confirm" != y && "$confirm" != Y ]]; then
        print -r -- 'Aborted.'
        return 1
      fi

      _cfg_verify_checkout "$repo_root" || return
      _cfg_verify_head "$branch_ref" "$target" || return

      if ! command git reset --hard HEAD; then
        print -ru2 -- 'Error: git reset failed.'
        return 1
      fi

      if ! command git clean -fd; then
        print -ru2 -- 'Error: git clean failed.'
        return 1
      fi
      ;;

    diff)
      if (( $# != 1 )); then
        echo "Usage: cfg diff" >&2
        return 1
      fi
      _cfg_enter_checkout || return
      echo "Staged changes:"
      command git --no-pager --no-optional-locks diff --color=always --cached || return
      echo "Unstaged changes:"
      # A worktree diff can refresh the index even with --no-optional-locks.
      command git --no-pager --no-optional-locks -c diff.autoRefreshIndex=false diff --color=always
      ;;

    edit)
      _cfg_enter_checkout || return
      yazi .
      ;;

    fmt|ship)
      if (( $# != 1 )); then
        print -ru2 -- "Usage: cfg $1"
        return 1
      fi

      _cfg_enter_checkout || return
      local repo_root="$PWD"
      print -r -- 'Formatting Nix files...'

      if [[ ! -f flake.nix ]]; then
        print -ru2 -- "Error: flake.nix not found: $repo_root/flake.nix"
        return 1
      fi

      if ! command nix fmt .; then
        print -ru2 -- 'Error: nix fmt failed.'
        return 1
      fi
      print -r -- 'Done.'

      if [[ "$1" == ship ]]; then
        _cfg_verify_checkout "$repo_root" || return
        ship
      fi
      ;;

    log)
      _cfg_enter_checkout || return
      command git log --oneline
      ;;

    rewind)
      if [[ -z "${2-}" ]]; then
        echo "Usage: cfg rewind <commit>"
        return 1
      fi

      _cfg_enter_checkout || return
      local repo_root="$PWD" revision="$2" target branch_ref head expected_remote confirmation

      target=$(command git rev-parse --verify --quiet --end-of-options "$revision^{commit}") || {
        print -ru2 -- 'Error: Invalid commit.'
        return 1
      }

      branch_ref=$(command git symbolic-ref --quiet HEAD) || {
        print -ru2 -- 'Error: HEAD is detached. Check out a branch first.'
        return 1
      }
      head=$(command git rev-parse --verify 'HEAD^{commit}') || return
      _cfg_require_clean_worktree || return

      # Pin the lease before a background fetch can change it during confirmation.
      local branch="${branch_ref#refs/heads/}"
      expected_remote=$(command git rev-parse --verify --quiet "refs/remotes/origin/$branch^{commit}") || {
        print -ru2 -- "Error: cannot verify origin/$branch. Fetch from origin first."
        return 1
      }

      print -r -- "Commits that will be dropped from '$branch' or 'origin/$branch':"
      # Include remote-only commits and list shared commits just once.
      command git log --oneline "$head" "$expected_remote" --not "$target" || return

      print
      print -r -- "Checkout: $repo_root"
      print -r -- "Last known origin/$branch: $expected_remote"
      print -r -- "This will hard reset to $target and FORCE PUSH to origin/$branch, rewriting remote history."
      printf 'Type %s again to confirm: ' "$revision"

      if ! read -r confirmation || [[ "$confirmation" != "$revision" ]]; then
        print -r -- 'Confirmation did not match. Aborted.'
        return 1
      fi

      _cfg_verify_rewind_state "$repo_root" "$branch_ref" "$head" || return

      # Push first, so a failed push leaves the local branch untouched.
      if ! command git push --force-with-lease="${branch_ref}:$expected_remote" origin "$target:$branch_ref"; then
        print -ru2 -- 'Error: push failed. Skipping the local reset.'
        print -ru2 -- 'The remote may have changed since your last fetch.'
        return 1
      fi

      # A branch switch or an edit during the push can make the reset unsafe.
      if ! _cfg_verify_rewind_state "$repo_root" "$branch_ref" "$head"; then
        print -ru2 -- "Error: origin/$branch was pushed to $target. Skipping the local reset."
        return 1
      fi

      if ! command git reset --hard "$target"; then
        print -ru2 -- 'Error: Remote was rewritten but local reset failed.'
        return 1
      fi
      ;;

    status)
      _cfg_enter_checkout || return
      command git --no-optional-locks status
      ;;

    track)
      _cfg_enter_checkout || return
      if ! command git add .; then
        print -ru2 -- 'Error: Failed to stage changes.'
        return 1
      fi
      ;;

    tree)
      _cfg_enter_checkout || return
      eza --tree --icons=always .
      ;;

    "")
      return 0
      ;;

    -h|--help)
      _cfg_usage
      ;;

    *)
      _cfg_usage
      return 1
      ;;
  esac
)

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
