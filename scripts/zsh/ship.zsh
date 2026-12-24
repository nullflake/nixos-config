# Stage, commit, rebase and push the current Git repository.
ship() {
  emulate -L zsh

  if (( $# )); then
    print -ru2 -- 'Usage: ship'
    return 2
  fi

  local repo branch git_dir upstream state diff_status
  repo=$(command git rev-parse --show-toplevel 2>/dev/null) || {
    print -ru2 -- 'ship: run this inside a Git working tree.'
    return 1
  }

  git_dir=$(command git -C "$repo" rev-parse --absolute-git-dir) || return
  for state in rebase-merge rebase-apply MERGE_HEAD CHERRY_PICK_HEAD REVERT_HEAD sequencer; do
    if [[ -e "$git_dir/$state" ]]; then
      print -ru2 -- 'ship: finish the Git operation in progress first.'
      return 1
    fi
  done

  branch=$(command git -C "$repo" symbolic-ref --quiet HEAD) || {
    print -ru2 -- 'ship: check out a branch first.'
    return 1
  }
  branch=${branch#refs/heads/}

  command git -C "$repo" add -A || return
  command git -C "$repo" diff --cached --quiet --
  diff_status=$?
  case $diff_status in
    0) ;;
    1) command git -C "$repo" commit --edit || return ;;
    *) return "$diff_status" ;;
  esac

  if ! command git -C "$repo" rev-parse --verify --quiet HEAD >/dev/null; then
    print -r -- 'ship: no changes to commit.'
    return 0
  fi

  if command git -C "$repo" config --get "branch.$branch.merge" >/dev/null; then
    if upstream=$(command git -C "$repo" rev-parse --verify --quiet '@{upstream}') &&
      command git -C "$repo" merge-base --is-ancestor HEAD "$upstream"; then
      print -r -- 'ship: no local commits to push.'
      return 0
    fi

    command git -C "$repo" pull --rebase || return
    command git -C "$repo" push
  else
    command git -C "$repo" push --set-upstream origin HEAD
  fi
}
