# Mobile environment facts for an SDD suite: append to
# tests/sorrel/sdd/detect_facts.local.sh (sourced by detect_facts.sh, which
# provides have() and fact()). Cards that need a device or toolchain use
# these in @Is lines, so they are skipped where it is missing.
fact java_available "$(have java)"
fact gradle_wrapper_available "$([[ -x ../../../gradlew ]] && echo true || echo false)"
fact adb_available "$(have adb)"
android_devices=0
if command -v adb >/dev/null 2>&1; then
    android_devices="$(adb devices 2>/dev/null | grep -c $'\tdevice$' || true)"
fi
fact android_devices "${android_devices:-0}"
fact xcodebuild_available "$(have xcodebuild)"
ios_simulators_booted=0
if command -v xcrun >/dev/null 2>&1; then
    ios_simulators_booted="$(xcrun simctl list devices booted 2>/dev/null | grep -c '(Booted)' || true)"
fi
fact ios_simulators_booted "${ios_simulators_booted:-0}"
fact flutter_available "$(have flutter)"
fact dart_available "$(have dart)"
