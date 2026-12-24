#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ANDROID_JAR="${ANDROID_JAR:-/opt/android-sdk/platforms/android-35/android.jar}"
D8_BIN="${D8_BIN:-/opt/android-sdk/cmdline-tools/latest/bin/d8}"

if [[ ! -f "${ANDROID_JAR}" ]]; then
    echo "ERROR: android.jar not found at ${ANDROID_JAR}" >&2
    exit 1
fi
if [[ ! -x "${D8_BIN}" ]]; then
    echo "ERROR: d8 not found at ${D8_BIN}" >&2
    exit 1
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "${TMP_DIR}"' EXIT

mkdir -p "${TMP_DIR}/classes"

javac \
    --release 11 \
    -classpath "${ANDROID_JAR}" \
    -d "${TMP_DIR}/classes" \
    "${ROOT_DIR}/src/android_server/com/tjcap/server/TjCapServerLauncher.java" \
    "${ROOT_DIR}/src/android_server/com/tjcap/server/TjCapAudioRoutingGuard.java" \
    "${ROOT_DIR}/src/android_server/com/tjcap/server/TjCapAudioCleanup.java"

find "${TMP_DIR}/classes" -name "*.class" -print0 | xargs -0 \
    "${D8_BIN}" --min-api 29 --lib "${ANDROID_JAR}" --output "${ROOT_DIR}/runtime/tjcap-audio-guard.jar"

if [[ -d "${ROOT_DIR}/dist-win64/runtime" ]]; then
    cp "${ROOT_DIR}/runtime/tjcap-audio-guard.jar" "${ROOT_DIR}/dist-win64/runtime/tjcap-audio-guard.jar"
fi

ls -lh "${ROOT_DIR}/runtime/tjcap-audio-guard.jar"
echo "Built runtime/tjcap-audio-guard.jar successfully."
