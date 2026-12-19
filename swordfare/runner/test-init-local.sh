#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-init.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
bash "$here/build-local.sh" "$out/initialize"
if [[ ( ${1:-} == --through-jni || ${1:-} == --first-frame || ${1:-} == --play || ${1:-} == --menu-smoke || ${1:-} == --abi-smoke ) && $# == 2 ]]; then
    state=$out
    if [[ -n ${SWORDF_SMOKE_STATE:-} ]]; then
        state=${SWORDF_SMOKE_STATE}
        if [[ ! -d $state || -L $state || ! -O $state || ! -f $state/.swordfare-test-state || -L $state/.swordfare-test-state ]]; then
            echo "Expected a private disposable test-state directory marked .swordfare-test-state" >&2
            exit 2
        fi
    fi
    mkdir -p "$state/files" "$state/cache"
    "$out/initialize" "$1" "$2" "$state"
else
    "$out/initialize" "$@"
fi
