#!/usr/bin/env bash
set -euo pipefail

# TJCap Companion APK release build script.
# Ephemeral/on-the-fly keystore generation is intentionally prohibited so every
# published Companion APK is signed by the same permanent release signing key
# and supports seamless in-place upgrades on Android devices.
#
# Required environment variables:
#   TJCAP_ANDROID_KEYSTORE_PATH    Path to the permanent release keystore (.p12/.jks)
#     OR
#   TJCAP_ANDROID_KEYSTORE_BASE64  Base64-encoded permanent release keystore (GitHub Actions Secret)
#   TJCAP_ANDROID_KEYSTORE_PASSWORD Keystore password
#   TJCAP_ANDROID_KEY_ALIAS         Signing key alias (e.g. tjcap_companion)
#   TJCAP_ANDROID_KEY_PASSWORD      Key password

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
MANIFEST="$SCRIPT_DIR/app/src/main/AndroidManifest.xml"

TMP_KEYSTORE=""
WORK_DIR="$REPO_ROOT/build-apk"

cleanup() {
    if [[ -n "$TMP_KEYSTORE" && -f "$TMP_KEYSTORE" ]]; then
        rm -f "$TMP_KEYSTORE"
    fi
}
trap cleanup EXIT

# Enforce permanent signing credentials BEFORE compiling anything.
if [[ -z "${TJCAP_ANDROID_KEYSTORE_PATH:-}" && -z "${TJCAP_ANDROID_KEYSTORE_BASE64:-}" ]]; then
    echo "[APK][ERROR] Missing release signing keystore." >&2
    echo "[APK][ERROR] Generating ephemeral keystores is strictly prohibited." >&2
    echo "[APK][ERROR] Provide TJCAP_ANDROID_KEYSTORE_PATH or TJCAP_ANDROID_KEYSTORE_BASE64 (GitHub Actions Secret)." >&2
    exit 1
fi
if [[ -z "${TJCAP_ANDROID_KEYSTORE_PASSWORD:-}" || -z "${TJCAP_ANDROID_KEY_ALIAS:-}" || -z "${TJCAP_ANDROID_KEY_PASSWORD:-}" ]]; then
    echo "[APK][ERROR] Missing one or more required signing env vars:" >&2
    echo "[APK][ERROR]   TJCAP_ANDROID_KEYSTORE_PASSWORD, TJCAP_ANDROID_KEY_ALIAS, TJCAP_ANDROID_KEY_PASSWORD" >&2
    exit 1
fi

if [[ -n "${TJCAP_ANDROID_KEYSTORE_PATH:-}" ]]; then
    if [[ ! -f "$TJCAP_ANDROID_KEYSTORE_PATH" ]]; then
        echo "[APK][ERROR] Keystore file not found: $TJCAP_ANDROID_KEYSTORE_PATH" >&2
        exit 1
    fi
    KEYSTORE="$TJCAP_ANDROID_KEYSTORE_PATH"
else
    TMP_KEYSTORE="$(mktemp /tmp/tjcap_release_ks.XXXXXX)"
    chmod 600 "$TMP_KEYSTORE"
    printf '%s' "$TJCAP_ANDROID_KEYSTORE_BASE64" | tr -d '\r\n ' | base64 -d > "$TMP_KEYSTORE"
    KEYSTORE="$TMP_KEYSTORE"
fi

# Resolve Android SDK root across local Linux devboxes and GitHub Actions runners.
SDK_ROOT="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/opt/android-sdk}}"
if [[ ! -d "$SDK_ROOT" && -d "/usr/local/lib/android/sdk" ]]; then
    SDK_ROOT="/usr/local/lib/android/sdk"
fi
if [[ ! -d "$SDK_ROOT" ]]; then
    echo "[APK][ERROR] Android SDK directory not found (checked ANDROID_HOME, ANDROID_SDK_ROOT, /opt/android-sdk, /usr/local/lib/android/sdk)." >&2
    exit 1
fi

BUILD_TOOLS="$SDK_ROOT/build-tools/35.0.0"
PLATFORM_JAR="$SDK_ROOT/platforms/android-35/android.jar"

if [[ ! -x "$BUILD_TOOLS/aapt2" ]]; then
    BUILD_TOOLS="$(ls -d "$SDK_ROOT"/build-tools/* | sort -V | tail -n 1)"
fi
if [[ ! -f "$PLATFORM_JAR" ]]; then
    PLATFORM_JAR="$(ls "$SDK_ROOT"/platforms/android-*/android.jar | sort -V | tail -n 1)"
fi

VERSION_NAME="$(sed -n 's/.*android:versionName="\([^"]*\)".*/\1/p' "$MANIFEST" | head -n 1)"
if [[ -z "$VERSION_NAME" ]]; then
    echo "[APK][ERROR] Failed to parse android:versionName from $MANIFEST" >&2
    exit 1
fi

echo "[APK] Building TJCap Companion v${VERSION_NAME}"
echo "[APK] Using Android build-tools: $BUILD_TOOLS"
echo "[APK] Using Android platform   : $PLATFORM_JAR"

# Regenerate multi-density launcher icons when Pillow is available; otherwise verify committed icons exist.
if python3 -c "import PIL" >/dev/null 2>&1; then
    python3 - "$REPO_ROOT/assets/app_icon.png" "$SCRIPT_DIR/app/src/main/res" << 'PY'
import sys, pathlib
from PIL import Image

src = Image.open(sys.argv[1]).convert("RGBA")
res_root = pathlib.Path(sys.argv[2])
densities = {
    "mipmap-mdpi": 48,
    "mipmap-hdpi": 72,
    "mipmap-xhdpi": 96,
    "mipmap-xxhdpi": 144,
    "mipmap-xxxhdpi": 192,
}
for folder, px in densities.items():
    out_dir = res_root / folder
    out_dir.mkdir(parents=True, exist_ok=True)
    im = src.resize((px, px), Image.Resampling.LANCZOS)
    im.save(out_dir / "ic_launcher.png", format="PNG", optimize=True)
PY
elif [[ ! -f "$SCRIPT_DIR/app/src/main/res/mipmap-xxxhdpi/ic_launcher.png" ]]; then
    echo "[APK][ERROR] Python Pillow not installed and pre-generated mipmap icons are missing." >&2
    exit 1
fi

rm -rf "$WORK_DIR"
mkdir -p "$WORK_DIR/compiled_res" "$WORK_DIR/gen" "$WORK_DIR/classes" "$WORK_DIR/dex" "$REPO_ROOT/companion"

# 1. Compile & link resources with aapt2
"$BUILD_TOOLS/aapt2" compile --dir "$SCRIPT_DIR/app/src/main/res" -o "$WORK_DIR/compiled_res/res.zip"
"$BUILD_TOOLS/aapt2" link \
    -o "$WORK_DIR/unaligned.apk" \
    -I "$PLATFORM_JAR" \
    --manifest "$MANIFEST" \
    --java "$WORK_DIR/gen" \
    --auto-add-overlay \
    "$WORK_DIR/compiled_res/res.zip"

# 2. Compile Java sources against android.jar
find "$SCRIPT_DIR/app/src/main/java" "$WORK_DIR/gen" -name "*.java" | sort > "$WORK_DIR/sources.txt"
javac --release 11 -encoding UTF-8 \
    -cp "$PLATFORM_JAR" \
    -d "$WORK_DIR/classes" \
    @"$WORK_DIR/sources.txt"

# 3. Convert .class files to classes.dex with d8
find "$WORK_DIR/classes" -name "*.class" | sort > "$WORK_DIR/classes.txt"
"$BUILD_TOOLS/d8" \
    --lib "$PLATFORM_JAR" \
    --min-api 26 \
    --release \
    --output "$WORK_DIR/dex" \
    @"$WORK_DIR/classes.txt"

# 4. Add classes.dex to APK and zipalign to 4-byte boundary
(cd "$WORK_DIR/dex" && zip -q "$WORK_DIR/unaligned.apk" classes.dex)
"$BUILD_TOOLS/zipalign" -f -p 4 "$WORK_DIR/unaligned.apk" "$WORK_DIR/aligned.apk"

# 5. Sign APK with the permanent release keystore (v1 + v2 + v3 for Android 8..16)
# Remove stale Companion APKs so older/test versions never coexist with the new build.
rm -f "$REPO_ROOT"/companion/TJCap-Companion-*.apk "$REPO_ROOT"/companion/TJCap-Companion-*.apk.idsig

OUT_APK="$REPO_ROOT/companion/TJCap-Companion-v${VERSION_NAME}.apk"
export TJCAP_ANDROID_KEYSTORE_PASSWORD TJCAP_ANDROID_KEY_PASSWORD
"$BUILD_TOOLS/apksigner" sign \
    --ks "$KEYSTORE" \
    --ks-key-alias "$TJCAP_ANDROID_KEY_ALIAS" \
    --ks-pass "env:TJCAP_ANDROID_KEYSTORE_PASSWORD" \
    --key-pass "env:TJCAP_ANDROID_KEY_PASSWORD" \
    --v1-signing-enabled true \
    --v2-signing-enabled true \
    --v3-signing-enabled true \
    --out "$OUT_APK" \
    "$WORK_DIR/aligned.apk"

rm -f "${OUT_APK}.idsig"

"$BUILD_TOOLS/apksigner" verify --verbose --print-certs "$OUT_APK" | grep -E "Verifies|Verified using|Signer #1 certificate (DN|SHA-256)"
ls -lh "$OUT_APK"
