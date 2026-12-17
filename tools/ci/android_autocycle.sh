#!/usr/bin/env bash
# Runs inside the Android emulator job: installs the debug APK, starts the opt-in preset
# walk-through (see native/include/application/preset_autocycle.h), screenshots every step,
# and fails if the app crashes, hits an ANR, or a preset fails to load.
set -u
APK=${1:-app/build/outputs/apk/debug/app-debug.apk}
OUT=${2:-ci-out/android}
STEP_SECONDS=${STEP_SECONDS:-12}
SETTLE_SECONDS=${SETTLE_SECONDS:-5}
PKG=com.android.glappjni
TOTAL_STEPS=8   # startup, shadows off, shadows on, 4 presets, done
mkdir -p "$OUT"

adb wait-for-device
adb shell getprop ro.build.version.release | sed 's/^/Android /'
adb shell getprop ro.product.cpu.abi
adb install -r -g "$APK"
adb logcat -c
adb logcat -v time > "$OUT/logcat.txt" 2>&1 &
LOGCAT_PID=$!

adb shell am start -W -n "$PKG/.GLAppJNIActivity" --ef ci_autocycle "$STEP_SECONDS"

status=0
for step in $(seq 0 $((TOTAL_STEPS - 1))); do
  found=""
  for _ in $(seq 1 $((STEP_SECONDS * 4 + 60))); do
    found=$(grep -m1 "DGS_AUTOCYCLE step=$step " "$OUT/logcat.txt" || true)
    [ -n "$found" ] && break
    if ! adb shell pidof "$PKG" > /dev/null; then break; fi
    sleep 1
  done
  if [ -z "$found" ]; then
    echo "::error::step $step never logged (app pid: $(adb shell pidof $PKG || echo none))"
    status=1
    break
  fi
  echo "$(date +%T) $found"
  case "$found" in *"ok=0"*) echo "::error::step $step failed: $found"; status=1 ;; esac
  case "$found" in *"action=done"*) break ;; esac
  sleep "$SETTLE_SECONDS"
  name=$(printf '%02d' "$step")
  label=$(echo "$found" | sed -E 's/.*action=([a-z]+).*/\1/')
  [ "$label" = "preset" ] && label="preset-$(echo "$found" | sed -E 's/.*name=([^ ]+).*/\1/' | tr ' ' '_')"
  [ "$label" = "shadows" ] && label="shadows-$(echo "$found" | sed -E 's/.*shadows=([01]).*/\1/')"
  adb exec-out screencap -p > "$OUT/step${name}-${label}.png"
  if grep -q "DGS_AUTOCYCLE step=$((step + 1)) action" "$OUT/logcat.txt"; then
    echo "::warning::screenshot for step $step was taken after step $((step + 1)) began; raise STEP_SECONDS"
    status=1
  fi
done

sleep 2
if adb shell pidof "$PKG" > /dev/null; then echo "App still running"; else echo "::error::app is not running at the end"; status=1; fi
kill $LOGCAT_PID 2>/dev/null || true
adb logcat -d -b crash > "$OUT/logcat-crash.txt" 2>&1 || true
grep -E "GL_VERSION|Creating OpenGL|Skybox|Shadows|DGS_AUTOCYCLE|GL error|glDrawElements" "$OUT/logcat.txt" | head -80 || true
if grep -E "FATAL EXCEPTION|Fatal signal|ANR in $PKG|backtrace:" "$OUT/logcat.txt" "$OUT/logcat-crash.txt"; then
  echo "::error::crash or ANR found in logcat"
  status=1
fi
ls -la "$OUT"
exit $status
