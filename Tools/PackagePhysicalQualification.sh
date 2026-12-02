#!/bin/bash
set -euo pipefail
worker="${1:?audit executable required}"
sha="${2:?source commit required}"
[[ -x "$worker" ]]
[[ "$sha" =~ ^[0-9a-f]{40}$ ]]
app="Qualification La Batterie.app"
test ! -e "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$worker" "$app/Contents/Resources/LaBatterieVisualAudit"
chmod +x "$app/Contents/Resources/LaBatterieVisualAudit"
swiftc -O -target arm64-apple-macos12.0 Tools/PhysicalQualification.swift -o "$app/Contents/MacOS/Qualification"
cat > "$app/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>Qualification</string>
<key>CFBundleIdentifier</key><string>com.libertymusicsoftware.labatterie.qualification</string>
<key>CFBundleName</key><string>Qualification La Batterie</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>0.3.5.14</string>
<key>CFBundleVersion</key><string>1</string>
<key>LSMinimumSystemVersion</key><string>12.0</string>
<key>NSHighResolutionCapable</key><true/>
<key>LBSourceCommit</key><string>$sha</string>
</dict></plist>
PLIST
plutil -lint "$app/Contents/Info.plist"
lipo "$app/Contents/MacOS/Qualification" -verify_arch arm64
lipo "$app/Contents/Resources/LaBatterieVisualAudit" -verify_arch arm64
codesign --force --sign - "$app/Contents/Resources/LaBatterieVisualAudit"
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"
"$app/Contents/MacOS/Qualification" --self-test "$PWD/physical-launcher-evidence" 2>&1 | tee physical-launcher-smoke.txt
grep -Fx "PHYSICAL LAUNCHER SELF-TEST PASS" physical-launcher-smoke.txt
ditto -c -k --keepParent "$app" "Qualification-La-Batterie-macOS-ARM64.zip"
