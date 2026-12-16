typeset -g _cfg_checkout_dir=
if [[ "${1-}" == --cfg-checkout ]]; then
  _cfg_checkout_dir="${2-}"
fi

_cfg_verify_checkout() {
  local checkout_dir="$1" repo_root

  # A different directory can take the same path while we wait for confirmation.
  if [[ ! "$checkout_dir" -ef . ]]; then
    print -ru2 -- "Error: the verified checkout moved: $checkout_dir."
    return 1
  fi

  if ! repo_root=$(command git rev-parse --show-toplevel) || [[ "$repo_root" != "$checkout_dir" ]]; then
    print -ru2 -- "Error: $checkout_dir is not the root of a Git worktree."
    return 1
  fi
}

# Run this and the operation in the same subshell so both use the verified
# directory and Git environment without changing the caller's shell.
_cfg_enter_checkout() {
  local expected_dir="$_cfg_checkout_dir" flake_dir="${FLAKE-}" checkout_dir git_env

  if [[ -z "$expected_dir" ]]; then
    print -ru2 -- 'Error: the NixOS checkout path was not configured for cfg.'
    return 1
  fi

  checkout_dir="${expected_dir:P}"
  if [[ -z "$flake_dir" || ! -d "$flake_dir" || "${flake_dir:P}" != "$checkout_dir" ]]; then
    print -ru2 -- "Error: FLAKE must point to the NixOS checkout at $expected_dir."
    return 1
  fi

  builtin cd -q -P -- "$checkout_dir" || return
  # Inherited Git variables can redirect the worktree or index even after cd.
  git_env=$(command git rev-parse --local-env-vars) || return
  unset -- "${(@f)git_env}" GIT_NAMESPACE || return
  _cfg_verify_checkout "$checkout_dir"
}

_cfg_verify_head() {
  local branch_ref target

  branch_ref=$(command git symbolic-ref --quiet HEAD) || branch_ref='(detached HEAD)'
  target=$(command git rev-parse --verify 'HEAD^{commit}') || return
  if [[ "$branch_ref" != "$1" || "$target" != "$2" ]]; then
    print -ru2 -- 'Error: the branch or HEAD changed since the preview.'
    return 1
  fi
}

_cfg_require_clean_worktree() {
  local changes
  # A hard reset can overwrite untracked files hidden by status.showUntrackedFiles.
  changes=$(command git --no-optional-locks status --porcelain --untracked-files=normal) || return
  if [[ -n "$changes" ]]; then
    print -ru2 -- "Error: uncommitted changes would be lost. Commit them or run 'cfg discard' first."
    return 1
  fi
}

_cfg_verify_rewind_state() {
  _cfg_verify_checkout "$1" || return
  _cfg_verify_head "$2" "$3" || return
  _cfg_require_clean_worktree
}
