#!/bin/bash
# Reproducible physical-iPhone build. Dependency/download output stays ignored.
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
qt_ios="$repo_dir/build-mobile-deps/qt/6.10.1/ios"
qt_host="${GRAVITINO_QT_HOST:-$HOME/Qt/6.10.1/macos}"
if [ ! -f "$qt_ios/lib/cmake/Qt6/qt.toolchain.cmake" ]; then
    (cd /tmp && uv tool run --from aqtinstall aqt install-qt mac ios 6.10.1 ios \
        -O "$repo_dir/build-mobile-deps/qt" --archives qtbase)
fi
cmake -S "$repo_dir/mobile/core" -B "$repo_dir/build-mobile-core" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$qt_ios/lib/cmake/Qt6/qt.toolchain.cmake" \
    -DQT_HOST_PATH="$qt_host" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_SYSROOT=iphoneos -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build "$repo_dir/build-mobile-core" -j4
swift "$repo_dir/mobile/tools/MakeIcon.swift" "$repo_dir/mobile/App/Assets.xcassets/AppIcon.appiconset/AppIcon.png"
swift build --package-path "$repo_dir/mobile/Transfer" --scratch-path "$repo_dir/build-mobile-transfer" -c release
mkdir -p "$repo_dir/build"
cp "$repo_dir/build-mobile-transfer/release/gravitino-share" "$repo_dir/build/gravitino-share"
(cd "$repo_dir/mobile" && xcodegen generate)
if [ -n "${GRAVITINO_SIGNING_TEAM:-}" ]; then
    xcodebuild -project "$repo_dir/mobile/GravitinoPocket.xcodeproj" -scheme GravitinoPocket \
        -configuration Release -destination 'generic/platform=iOS' \
        -derivedDataPath "$repo_dir/build-mobile-app" \
        DEVELOPMENT_TEAM="$GRAVITINO_SIGNING_TEAM" -allowProvisioningUpdates build
else
    printf '%s\n' 'Set GRAVITINO_SIGNING_TEAM to your Apple team ID to sign the app.'
fi
