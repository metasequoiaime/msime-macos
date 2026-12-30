#!/bin/sh
# 一键构建、测试、签名、公证，并生成 .pkg 安装包和带安装脚本的 .zip（对应 msime-windows 的 installer/package-simplysign.ps1）。
#
#   scripts/package-pkg.sh 1.0.0            正式包：可以发给用户
#   scripts/package-pkg.sh 1.0.0 --local    本机试装包：不需要 Developer ID，不能发给用户
#   加 --skip-tests                         跳过单元测试（应用包检查始终执行）
#
# 正式包需要（每台打包的 Mac 准备一次）：
#   1. 钥匙串里有 Developer ID Application 和 Developer ID Installer 证书；
#   2. 公证凭据：xcrun notarytool store-credentials msime-notary
# 可选环境变量：APP_IDENTITY、INSTALLER_IDENTITY（有多张证书时指定）、NOTARY_PROFILE（默认 msime-notary）、BUILD_DIR。
# 产物：$BUILD_DIR/MetasequoiaIME_macOS_v<版本>.pkg、.zip 和各自的 .sha256。
set -eu
repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"
fail() { echo "错误：$*" >&2; exit 1; }
usage() { sed -n '2,13s/^# \{0,1\}//p' "$0"; }

version= local_build=0 skip_tests=0
for arg in "$@"; do
    case "$arg" in
        --local) local_build=1 ;;
        --skip-tests) skip_tests=1 ;;
        -h|--help) usage; exit 0 ;;
        -*) fail "不认识的参数 $arg" ;;
        *) [ -z "$version" ] || fail "只能指定一个版本号"; version="$arg" ;;
    esac
done
[ -n "$version" ] || { usage >&2; exit 2; }
printf '%s\n' "$version" | grep -Eqx '(0|[1-9][0-9]*)(\.(0|[1-9][0-9]*)){2}' || fail "版本号要写成 1.2.3 的形式"
[ "$(uname -m)" = arm64 ] || fail "只能在 Apple 芯片的 Mac 上打包"

# Prints the SHA-1 of the one valid identity of that kind.
find_identity() {
    found="$(security find-identity -v | awk -v kind="\"$1:" 'index($0, kind) {print $2}' | sort -u)"
    [ "$(printf '%s\n' "$found" | grep -c .)" -le 1 ] || fail "有多张 $1 证书，请用 $2 指定其中一张"
    printf '%s' "$found"
}
# Check everything a release needs before the long build.
if [ "$local_build" = 1 ]; then
    suffix=-local
    app_identity="${APP_IDENTITY:-$(security find-identity -v -p codesigning | awk '/"Apple Development:/ {print $2; exit}')}"
    installer_identity=
    timestamp=--timestamp=none
else
    suffix=
    app_identity="${APP_IDENTITY:-$(find_identity 'Developer ID Application' APP_IDENTITY)}"
    installer_identity="${INSTALLER_IDENTITY:-$(find_identity 'Developer ID Installer' INSTALLER_IDENTITY)}"
    [ -n "$app_identity" ] || fail "钥匙串里没有 Developer ID Application 证书。只想在本机试装请加 --local"
    [ -n "$installer_identity" ] || fail "钥匙串里没有 Developer ID Installer 证书。只想在本机试装请加 --local"
    notary="${NOTARY_PROFILE:-msime-notary}"
    xcrun notarytool history --keychain-profile "$notary" >/dev/null ||
        fail "公证凭据 $notary 不可用，请先运行 xcrun notarytool store-credentials $notary"
    [ -z "$(git status --porcelain)" ] || fail "工作区有未提交的改动，正式包必须能对应到一个提交"
    timestamp=--timestamp
fi

export BUILD_DIR="${BUILD_DIR:-$repo/build-release}"
MSIME_VERSION="$version" MSIME_VERSION_SUFFIX="$suffix" BUILD_TESTS=1 BUNDLE_DICTIONARIES=1 scripts/build.sh
BUILD_DIR="$(cd "$BUILD_DIR" && pwd)"
if [ "$skip_tests" = 0 ]; then
    MSIME_TEST_DICT_SOURCE="$BUILD_DIR/factory-dictionaries" \
    METASEQUOIA_ZHUYIN_DB_PATH="$BUILD_DIR/factory-dictionaries/msime-zhuyin.db" \
        ctest --test-dir "$BUILD_DIR" -j 6 --output-on-failure
fi
scripts/verify-macos.sh
scripts/test-install-zip.sh

stage="$(mktemp -d "$BUILD_DIR/package-XXXXXX")"
trap 'rm -rf "$stage"' EXIT
app="$stage/root/msime-macos.app"
mkdir -p "$stage/root" "$stage/scripts" "$stage/resources"
ditto --norsrc --noextattr --noqtn "$BUILD_DIR/app/msime-macos.app" "$app"
ditto --norsrc --noextattr --noqtn macos/installer/scripts "$stage/scripts"
cp "$BUILD_DIR/app/msime-input-source" "$stage/scripts/"
chmod 755 "$stage/scripts/"*
find "$app" -name .DS_Store -delete

# The app is Apple Silicon only, and must not look for libraries in the build folder.
sherpa="$app/Contents/Frameworks/libsherpa-onnx-c-api.dylib"
if [ "$(lipo -archs "$sherpa")" != arm64 ]; then
    lipo "$sherpa" -thin arm64 -output "$sherpa.arm64"
    mv "$sherpa.arm64" "$sherpa"
fi
rpaths() { otool -l "$1" | awk '$1 == "cmd" {r = ($2 == "LC_RPATH")} r && $1 == "path" {sub(/^ *path /, ""); sub(/ \(offset [0-9]+\)$/, ""); print}'; }
settings="$app/Contents/Helpers/水杉输入法.app"
for file in "$app/Contents/MacOS/"* "$app/Contents/Frameworks/"* "$settings/Contents/MacOS/"* "$stage/scripts/msime-input-source"; do
    rpaths "$file" | while IFS= read -r path; do
        case "$path" in
            "$repo"/*|"$BUILD_DIR"/*) install_name_tool -delete_rpath "$path" "$file" 2>/dev/null ;;
        esac
    done
    if LC_ALL=C grep -aqF "$HOME/" "$file"; then fail "$file 里含有本机路径"; fi
done

# Notarization needs the hardened runtime. An ad hoc signature cannot satisfy its library validation.
sign() {
    if [ -n "$app_identity" ]; then
        codesign --force --options runtime $timestamp --sign "$app_identity" "$@"
    else
        codesign --force --timestamp=none --sign - "$@"
    fi
}
sign "$app/Contents/Frameworks/"*.dylib
sign "$app/Contents/MacOS/msime-voice-local"
sign "$settings"
sign --entitlements macos/installer/entitlements.plist "$app"
sign --identifier com.metasequoiaime.msime-input-source "$stage/scripts/msime-input-source"
codesign --verify --deep --strict "$app"
# Start the signed copy once: this loads the libraries under the final signature.
mkdir "$stage/profile"
METASEQUOIA_IME_DATA_DIR="$stage/profile" METASEQUOIA_IME_CONFIG_DIR="$stage/profile" METASEQUOIA_IME_LOG_DIR="$stage/profile/logs" \
METASEQUOIA_IME_AUX_PORT_NAME="com.metasequoiaime.package.$$" "$app/Contents/MacOS/msime-macos" --check-bundle

pkg_id=com.metasequoiaime.inputmethod.MetasequoiaIME.pkg
min_os="$(plutil -extract LSMinimumSystemVersion raw "$app/Contents/Info.plist")"
[ "$(plutil -extract CFBundleShortVersionString raw "$app/Contents/Info.plist")" = "$version" ] || fail "应用里的版本号不是 $version"
fill() { sed -e "s/@VERSION@/$version$suffix/g" -e "s/@PKG_VERSION@/$version/g" -e "s/@MIN_OS@/$min_os/g" -e "s/@PKG_ID@/$pkg_id/g" "$1"; }
fill macos/installer/distribution.xml.in > "$stage/distribution.xml"
for page in welcome conclusion; do fill "macos/installer/resources/$page.html" > "$stage/resources/$page.html"; done
cp LICENSE "$stage/resources/LICENSE.txt"
# Without this, Installer follows the bundle id and may update another copy, such as the one in the build folder.
pkgbuild --quiet --analyze --root "$stage/root" "$stage/components.plist"
plutil -replace 0.BundleIsRelocatable -bool NO "$stage/components.plist"
plutil -replace 0.BundleIsVersionChecked -bool NO "$stage/components.plist"
pkgbuild --quiet --root "$stage/root" --component-plist "$stage/components.plist" --scripts "$stage/scripts" \
    --identifier "$pkg_id" --version "$version" --install-location "/Library/Input Methods" "$stage/component.pkg"

name="MetasequoiaIME_macOS_v$version$suffix.pkg"
set -- --quiet --distribution "$stage/distribution.xml" --package-path "$stage" --resources "$stage/resources"
[ -z "$installer_identity" ] || set -- "$@" --sign "$installer_identity" --timestamp
productbuild "$@" "$stage/$name"

if [ "$local_build" = 0 ]; then
    echo "正在提交 Apple 公证，通常需要几分钟……"
    xcrun notarytool submit "$stage/$name" --keychain-profile "$notary" --wait --output-format json > "$stage/notary.json" || true
    if [ "$(plutil -extract status raw "$stage/notary.json" 2>/dev/null || true)" != Accepted ]; then
        cat "$stage/notary.json" >&2
        id="$(plutil -extract id raw "$stage/notary.json" 2>/dev/null || true)"
        [ -z "$id" ] || xcrun notarytool log "$id" --keychain-profile "$notary" >&2 || true
        fail "公证没有通过"
    fi
    xcrun stapler staple "$stage/$name"
    xcrun stapler validate "$stage/$name"
    spctl --assess --type install --verbose=2 "$stage/$name"
    # The ticket also covers the app inside, which the ZIP ships on its own.
    xcrun stapler staple "$app"
fi

# The ZIP holds the same signed app plus scripts, for installing from a terminal or through an AI agent.
folder="${name%.pkg}"
zip="$folder.zip"
mkdir "$stage/$folder"
ditto "$app" "$stage/$folder/msime-macos.app"
cp "$stage/scripts/msime-input-source" macos/installer/zip/install.sh macos/installer/zip/uninstall.sh \
    macos/installer/zip/INSTALL.md LICENSE "$stage/$folder/"
ditto -c -k --norsrc --noextattr --noqtn --keepParent "$stage/$folder" "$stage/$zip"
ditto -x -k "$stage/$zip" "$stage/unzipped"
codesign --verify --deep --strict "$stage/unzipped/$folder/msime-macos.app"

for file in "$name" "$zip"; do
    (cd "$stage" && shasum -a 256 "$file" > "$file.sha256")
    mv "$stage/$file" "$stage/$file.sha256" "$BUILD_DIR/"
    echo "安装包：$BUILD_DIR/$file"
    cat "$BUILD_DIR/$file.sha256"
done
[ "$local_build" = 0 ] || echo "这是本机试装包，没有 Developer ID 签名和公证，请不要发给用户。"
