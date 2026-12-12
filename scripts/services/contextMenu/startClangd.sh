set -eu

sourceDir=$(cd -- "$(dirname -- "$0")" && pwd)
buildDir=$(mktemp -d)
trap 'rm -rf -- "$buildDir"' EXIT

make -C "$sourceDir" clangdFlags BUILD_DIR="$buildDir" >&2
clangd --compile-commands-dir="$buildDir" "$@"
