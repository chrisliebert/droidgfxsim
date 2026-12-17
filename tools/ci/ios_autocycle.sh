#!/usr/bin/env bash
# Runs in the iOS Simulator job: boots a simulator, installs the app, starts the opt-in preset
# walk-through (see native/include/application/preset_autocycle.h), screenshots every step,
# and fails if the app crashes or a preset fails to load.
set -u
APP=$1
OUT=${2:-ci-out/ios}
STEP_SECONDS=${STEP_SECONDS:-50}  # simctl screenshots took up to 41 s on CI (GLES at ~1 fps with shadows)
SETTLE_SECONDS=${SETTLE_SECONDS:-5}
BUNDLE=com.droidgfxsim.app
TOTAL_STEPS=8
mkdir -p "$OUT"

DEV=$(xcrun simctl list devices available -j | python3 -c "import json,sys; d=json.load(sys.stdin)['devices']; print(next(x['udid'] for k,v in sorted(d.items(), reverse=True) if 'iOS' in k for x in v if x['name'].startswith('iPhone')))")
xcrun simctl list devices | grep "$DEV"
xcrun simctl boot "$DEV" || true
xcrun simctl bootstatus "$DEV" -b
xcrun simctl install "$DEV" "$APP"

xcrun simctl launch --terminate-running-process --stdout="$PWD/$OUT/app-stdout.txt" --stderr="$PWD/$OUT/app-stderr.txt" \
  "$DEV" "$BUNDLE" -DGSAutoCycle "$STEP_SECONDS"

running() { xcrun simctl spawn "$DEV" launchctl list | grep -q "$BUNDLE"; }

status=0
for step in $(seq 0 $((TOTAL_STEPS - 1))); do
  found=""
  for _ in $(seq 1 $((STEP_SECONDS * 4 + 60))); do
    found=$(grep -m1 "DGS_AUTOCYCLE step=$step " "$OUT/app-stdout.txt" 2>/dev/null || true)
    [ -n "$found" ] && break
    running || break
    sleep 1
  done
  if [ -z "$found" ]; then
    echo "::error::step $step never logged"
    status=1
    break
  fi
  echo "$(date +%T) $found"
  case "$found" in *"ok=0"*) echo "::error::step $step failed: $found"; status=1 ;; esac
  case "$found" in *"action=done"*) break ;; esac
  sleep "$SETTLE_SECONDS"
  name=$(printf '%02d' "$step")
  label=$(echo "$found" | sed -E 's/.*action=([a-z]+).*/\1/')
  [ "$label" = "preset" ] && label="preset-$(echo "$found" | sed -E 's/.*name=([^ ]+).*/\1/')"
  [ "$label" = "shadows" ] && label="shadows-$(echo "$found" | sed -E 's/.*shadows=([01]).*/\1/')"
  xcrun simctl io "$DEV" screenshot "$OUT/step${name}-${label}.png"
  echo "$(date +%T) screenshot step${name}-${label}.png"
  if grep -q "DGS_AUTOCYCLE step=$((step + 1)) action" "$OUT/app-stdout.txt"; then
    echo "::warning::screenshot for step $step was taken after step $((step + 1)) began; raise STEP_SECONDS"
    status=1
  fi
done

sleep 2
if running; then echo "App still running"; else echo "::error::app is not running at the end"; status=1; fi
xcrun simctl spawn "$DEV" log show --last 10m --style compact --predicate 'process == "DroidGfxSim"' > "$OUT/simulator-log.txt" 2>&1 || true
cp ~/Library/Logs/DiagnosticReports/*DroidGfxSim* "$OUT/" 2>/dev/null && { echo "::error::crash report found"; status=1; }
grep -E "Creating OpenGL|Skybox|Shadows|DGS_AUTOCYCLE|ERROR|GL error" "$OUT/app-stdout.txt" "$OUT/app-stderr.txt" | head -80 || true
ls -la "$OUT"
exit $status
