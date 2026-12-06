#!/usr/bin/env bash
# Builds the macOS disk image for Fermata, signed and notarized when the credentials are available.
#
#   packaging/macos/package.sh <path to Fermata.app> <version> <output folder>
#
# Signing and notarization use these environment variables (GitHub secrets in CI). Without
# MACOS_CERTIFICATE the app is ad-hoc signed: it runs, but macOS asks the user to allow it once
# in System Settings > Privacy & Security ("Open Anyway").
#   MACOS_CERTIFICATE            base64 of a "Developer ID Application" certificate exported as .p12
#   MACOS_CERTIFICATE_PASSWORD   the .p12 password
#   APPLE_ID                     Apple ID email of the developer account (for notarization)
#   APPLE_TEAM_ID                10-character team ID
#   APPLE_APP_SPECIFIC_PASSWORD  app-specific password for that Apple ID (appleid.apple.com)
set -euo pipefail

APP="$1"
VERSION="$2"
OUT="$3"
HERE="$(cd "$(dirname "$0")" && pwd)"
ENTITLEMENTS="$HERE/Fermata.entitlements"
DMG="$OUT/Fermata-$VERSION-macOS.dmg"
mkdir -p "$OUT"

lipo -info "$APP/Contents/MacOS/Fermata"

SIGNED=0
if [ -n "${MACOS_CERTIFICATE:-}" ]; then
    KEYCHAIN="$RUNNER_TEMP/fermata-signing.keychain-db"
    KEYCHAIN_PASSWORD="$(uuidgen)"
    echo "$MACOS_CERTIFICATE" | base64 --decode > "$RUNNER_TEMP/certificate.p12"
    security create-keychain -p "$KEYCHAIN_PASSWORD" "$KEYCHAIN"
    security set-keychain-settings -lut 21600 "$KEYCHAIN"
    security unlock-keychain -p "$KEYCHAIN_PASSWORD" "$KEYCHAIN"
    security import "$RUNNER_TEMP/certificate.p12" -P "$MACOS_CERTIFICATE_PASSWORD" -A -t cert -f pkcs12 -k "$KEYCHAIN"
    security set-key-partition-list -S apple-tool:,apple: -s -k "$KEYCHAIN_PASSWORD" "$KEYCHAIN" > /dev/null
    security list-keychains -d user -s "$KEYCHAIN" $(security list-keychains -d user | tr -d '"')
    rm -f "$RUNNER_TEMP/certificate.p12"

    IDENTITY="$(security find-identity -v -p codesigning "$KEYCHAIN" | grep 'Developer ID Application' | head -1 | sed -E 's/.*"(.*)"/\1/')"
    if [ -z "$IDENTITY" ]; then
        echo "::error::No Developer ID Application identity in MACOS_CERTIFICATE"
        exit 1
    fi
    echo "Signing as: $IDENTITY"

    # Sign nested code first, then the app, with the hardened runtime (required for notarization).
    find "$APP/Contents" \( -name "*.dylib" -o -name "*.framework" -o -name "*.bundle" \) -print0 2>/dev/null |
        xargs -0 -I{} codesign --force --timestamp --options runtime --sign "$IDENTITY" "{}" || true
    codesign --force --timestamp --options runtime --entitlements "$ENTITLEMENTS" --sign "$IDENTITY" "$APP"
    SIGNED=1
else
    echo "::warning::No signing certificate configured: the app is ad-hoc signed and not notarized."
    codesign --force --deep --entitlements "$ENTITLEMENTS" --sign - "$APP"
fi

codesign --verify --deep --strict --verbose=2 "$APP"

# Disk image: the app and a link to Applications, so installing is a drag.
STAGING="$(mktemp -d)"
ditto "$APP" "$STAGING/Fermata.app"
ln -s /Applications "$STAGING/Applications"
rm -f "$DMG"
hdiutil create -volname "Fermata $VERSION" -srcfolder "$STAGING" -fs HFS+ -format UDZO -ov "$DMG"
rm -rf "$STAGING"

if [ "$SIGNED" = 1 ]; then
    codesign --force --timestamp --sign "$IDENTITY" "$DMG"

    if [ -n "${APPLE_ID:-}" ] && [ -n "${APPLE_TEAM_ID:-}" ] && [ -n "${APPLE_APP_SPECIFIC_PASSWORD:-}" ]; then
        xcrun notarytool submit "$DMG" --apple-id "$APPLE_ID" --team-id "$APPLE_TEAM_ID" \
            --password "$APPLE_APP_SPECIFIC_PASSWORD" --wait --timeout 60m
        xcrun stapler staple "$DMG"
        xcrun stapler validate "$DMG"
        spctl --assess --type open --context context:primary-signature --verbose=2 "$DMG"
    else
        echo "::warning::Signed but not notarized (APPLE_ID, APPLE_TEAM_ID or APPLE_APP_SPECIFIC_PASSWORD missing)."
    fi
fi

hdiutil verify "$DMG"
echo "Built $DMG"
