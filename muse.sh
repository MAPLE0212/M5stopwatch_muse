#!/bin/bash
# Build and flash Muse Gadget SDK firmware with Japanese captions for the M5Stack StopWatch
#   ./muse.sh build          build
#   ./muse.sh flash [PORT]   flash (port is auto-detected if omitted)
#   ./muse.sh monitor [PORT] show the serial log (exit with Ctrl+])
#   ./muse.sh token [PORT]   write the SDK token to the device (you type it yourself)
set -euo pipefail
umask 077   # the build output can contain the token, so keep it private to you

here=$(cd "$(dirname "$0")" && pwd)
sdk=$here/muse-gadget-sdk/esp32
# The same name as board.sh / avatar.py (avatar.py reuses the sdkconfig here = keeps the Japanese captions and mute)
B=$sdk/build-muse-m5stack-stopwatch
IDF=${IDF_EXPORT:-$HOME/.espressif/esp-idf-v6.0.3/export.sh}

[ -f "$IDF" ] || { echo "ESP-IDF v6.0.3 not found: $IDF" >&2; exit 1; }
. "$IDF" >/dev/null 2>&1

port() {
    if [ -n "${1:-}" ]; then echo "$1"; return; fi
    # StopWatch = Espressif native USB (303a:1001)
    python3 - <<'PY'
import sys
from serial.tools import list_ports
ps = [p.device for p in list_ports.comports() if p.vid == 0x303A]
if not ps:
    sys.exit("No StopWatch found. Check that it is connected with a USB cable that carries data.")
if len(ps) > 1:
    sys.exit("Several candidates: " + ", ".join(ps) + "  pass the port explicitly")
print(ps[0])
PY
}

cd "$sdk"
case "${1:-build}" in
build)
    # managed_components is shared with other board builds, so start clean (same as board.sh)
    rm -rf managed_components dependencies.lock
    # Regenerate sdkconfig every time so edits to sdkconfig.ja always take effect (the token isn't stored here)
    rm -f "$B/sdkconfig"
    idf.py -B "$B" -DIDF_TARGET=esp32s3 -DSDKCONFIG="$B/sdkconfig" \
        "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;devices/sdkconfig.muse;devices/sdkconfig.muse-m5stack-stopwatch;$here/sdkconfig.ja" \
        build
    grep -q '^CONFIG_MUSE_CJK_FONT=y' "$B/sdkconfig" && echo "✓ Japanese captions: on"
    ;;
flash)
    p=$(port "${2:-}")
    idf.py -B "$B" -p "$p" flash
    ;;
monitor)
    p=$(port "${2:-}")
    idf.py -B "$B" -p "$p" monitor
    ;;
token)
    p=$(port "${2:-}")
    python3 "$here/set_token.py" "$p"
    ;;
*)
    echo "usage: $0 build|flash|monitor|token [PORT]" >&2; exit 2 ;;
esac
