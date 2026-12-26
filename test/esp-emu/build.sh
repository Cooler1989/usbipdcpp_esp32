#!/bin/bash
# Build the emulator test firmware in the official IDF container.
# Works on a copy in work/fw (including uncommitted edits); the project is not modified.
set -euo pipefail
T=$(cd "$(dirname "$0")" && pwd); ROOT=$(git -C "$T" rev-parse --show-toplevel); W=$T/work
IMAGE=${IDF_IMAGE:-espressif/idf:release-v5.5}
mkdir -p "$W/fw" "$W/rmc"
(cd "$ROOT" && git ls-files -z --recurse-submodules && git ls-files -z --others --exclude-standard main components) | rsync -a --ignore-missing-args --from0 --files-from=- "$ROOT/" "$W/fw/"
rsync -a "$T/emu_test" "$W/fw/components/"
patch -s -p1 -d "$W/fw" < "$T/hook.patch"
rc=0
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -e IDF_CCACHE_ENABLE=0 \
  -e SDKCONFIG_DEFAULTS=sdkconfig.defaults.esp32p4 \
  -v "$W/fw:/project" -v "$W/rmc:/opt/esp/root_managed_components" -w /project "$IMAGE" \
  bash -c '{ [ -f sdkconfig ] || idf.py set-target esp32p4; } && idf.py build && idf.py merge-bin -o merged.bin' \
  > "$W/build.log" 2>&1 || rc=$?
[ $rc = 0 ] || grep -E 'error|FAILED|undefined' "$W/build.log" | head -20 || true
echo "build rc=$rc (log: $W/build.log)"; exit $rc
