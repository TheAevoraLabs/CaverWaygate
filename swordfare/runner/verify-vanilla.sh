#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Original new-game regression, no existing profile data.
set -euo pipefail
if [[ $# != 2 ]]; then echo "Usage: $0 PREFLIGHT_BINARY STOCK_APK_OR_APKM" >&2; exit 2; fi
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
preflight=$(realpath -- "$1")
package=$(realpath -- "$2")
work=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-vanilla.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
python3 "$here/stage-stock-assets.py" "$package" "$work/assets"
mkdir "$work/files" "$work/cache"
cat >"$work/touches" <<'TOUCH'
85 1 879 116
88 2 879 116
175 1 724 364
178 2 724 364
3700 1 228 218
3703 2 228 218
3800 1 228 218
3803 2 228 218
3950 1 221 484
4000 2 221 484
4050 1 865 470
4064 2 865 470
TOUCH
bash "$here/build-local.sh" "$work/swordfare"
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy ALSOFT_DRIVERS=null
# This fixed touch recording was authored with the stock phone HUD.
export SWORDF_HUD_LAYOUT=phone SWORDF_FFP_CONTEXT=gles SWORDF_UI_SCALE=stock
unset SWORDF_DEV_PLUGIN_PLAN SWORDF_DEV_PLUGIN_DIR SWORDF_SHARED_DOCUMENTS SWORDF_SHARED_RESOURCES SWORDF_DISPLAY_CONTROL SWORDF_DEV_GLOBAL_ASSETS SWORDF_DEV_SELECTED_ASSETS SWORDF_SESSION_STOP_FILE
export SWORDF_SMOKE_TOUCHES="$work/touches" SWORDF_SMOKE_FRAMES=4070 SWORDF_SMOKE_FRAME="$work/frame.bmp"
"$preflight" --write-runner-plan "$package" |
    "$work/swordfare" --menu-smoke "$work/assets" "$work" | tee "$work/output.txt"
grep -qx 'stock_frames_returned=4070' "$work/output.txt"
grep -qx 'registered_destructors_finished=true' "$work/output.txt"
python3 - "$work" <<'PY'
from pathlib import Path
import sys

def varint(buf, pos):
    value = 0
    for shift in range(0, 70, 7):
        if pos >= len(buf):
            raise ValueError("Truncated profile")
        byte = buf[pos]
        pos += 1
        value |= (byte & 127) << shift
        if byte < 128:
            return value, pos
    raise ValueError("Invalid profile varint")

def fields(buf):
    pos = 0
    while pos < len(buf):
        tag, pos = varint(buf, pos)
        number, kind = divmod(tag, 8)
        if kind == 0:
            _, pos = varint(buf, pos)
        elif kind in (1, 5):
            pos += 8 if kind == 1 else 4
        elif kind == 2:
            size, pos = varint(buf, pos)
            end = pos + size
            if end > len(buf):
                raise ValueError("Truncated profile field")
            yield number, buf[pos:end]
            pos = end
        else:
            raise ValueError("Unsupported profile wire type")
        if pos > len(buf):
            raise ValueError("Truncated profile")

def matching(tag, buf):
    return [value for number, value in fields(buf) if number == tag]

work = Path(sys.argv[1])
profiles = list((work / "files/Documents").glob("*.gplayer"))
if len(profiles) != 1:
    raise SystemExit("Expected one fresh original save")
profile = profiles[0].read_bytes()
states = matching(4, profile)
flags = [flag for state in states for level in matching(2, state)
         for props in matching(3, level) for flag in matching(1, props)]
if b"movieplayed" not in flags:
    raise SystemExit("Original new-game cinematic did not complete")
if (work / "frame.bmp").stat().st_size < 54:
    raise SystemExit("Missing stock framebuffer capture")
print("Fresh stock save has movieplayed after native touch replay and normal shutdown.")
PY
