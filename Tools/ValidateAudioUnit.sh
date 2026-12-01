#!/usr/bin/env bash
# GitHub-hosted macOS runner only. Never installs onto a user's physical Mac.
set -euo pipefail
src="${1:?Audio Unit bundle path required}"
host="${2:?External host audit executable required}"
dest="/Library/Audio/Plug-Ins/Components/La Batterie.component"
: > au-registration.txt
: > auval-audit.txt
: > au-host-audit.txt
exec > >(tee -a au-registration.txt) 2>&1
echo "Runner architecture: $(uname -m)"
# Verify the actual generated Info.plist before touching the component registry.
exe="$(python3 - "$src/Contents/Info.plist" <<'PY'
import plistlib, sys
with open(sys.argv[1], "rb") as f:
    info = plistlib.load(f)
components = info.get("AudioComponents", [])
expected = ("aumu", "Lbat", "Lbms")
print("Generated AudioComponents: " + repr(components), file=sys.stderr)
matches = [c for c in components if (c.get("type"), c.get("subtype"), c.get("manufacturer")) == expected]
if len(matches) != 1:
    raise SystemExit("Generated AU metadata does not match expected instrument identity")
name = info.get("CFBundleExecutable", "")
if not name or "/" in name:
    raise SystemExit("Invalid CFBundleExecutable")
print(name)
PY
)"
/usr/bin/file "$src/Contents/MacOS/$exe"
# cctools lipo expects the input file before -verify_arch; subsequent tokens
# are parsed as architecture names.
/usr/bin/lipo "$src/Contents/MacOS/$exe" -verify_arch arm64
echo "AU ARCHITECTURE PASS: $(/usr/bin/lipo "$src/Contents/MacOS/$exe" -archs)"
# Use the system-standard component directory on the ephemeral runner. Refuse to
# replace anything already installed. Leave the distributed build untouched.
if [[ -e "$dest" || -L "$dest" ]]; then
    echo "Unexpected existing component: refusing overwrite"
    exit 1
fi
sudo -n mkdir -p "$(dirname "$dest")"
cleanup() {
    sudo -n rm -rf -- "$dest"
    killall AudioComponentRegistrar 2>/dev/null || true
}
trap cleanup EXIT
sudo -n ditto "$src" "$dest"
sudo -n /usr/bin/codesign --force --sign - "$dest"
/usr/bin/codesign --verify --deep --strict --verbose=2 "$dest"
# A freshly restarted registrar does not necessarily see a new component immediately.
killall AudioComponentRegistrar 2>/dev/null || true
found=0
for attempt in $(seq 1 30); do
    echo "Audio Unit registry discovery attempt $attempt/30"
    if /usr/bin/auval -a > au-list.tmp 2>&1; then
        if grep -E '^[[:space:]]*aumu[[:space:]]+Lbat[[:space:]]+Lbms([[:space:]]|$)' au-list.tmp; then
            found=1
            break
        fi
    fi
    sleep 2
done
cat au-list.tmp
rm -f au-list.tmp
if [[ "$found" != 1 ]]; then
    echo "AU REGISTRATION FAILED: component identity not present in the registry"
    exit 1
fi
echo "AU REGISTRATION PASS"
# Strict native validation: neither a successful scan nor a VST3 pass substitutes for this.
/usr/bin/auval -v aumu Lbat Lbms 2>&1 | tee auval-audit.txt
grep -q 'AU VALIDATION SUCCEEDED' auval-audit.txt
# Use the same registered bundle while the temporary installation is still alive.
# The separate host creates its own isolated synthetic bank and verifies real MIDI/PCM/state.
"$host" "$dest" 2>&1 | tee au-host-audit.txt
grep -q '^AU HOST AUDIT PASS' au-host-audit.txt
