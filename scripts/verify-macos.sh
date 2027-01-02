#!/bin/sh
# Verify an offline build in a temporary profile. No installation or input source changes.
set -eu
repo="$(cd "$(dirname "$0")/.." && pwd)"
build="$(cd "${BUILD_DIR:-$repo/build-release}" && pwd)"
app="${APP_DIR:-$build/app}/msime-macos.app"
ime="$app/Contents/MacOS/msime-macos"
settings="$app/Contents/Helpers/水杉输入法.app/Contents/MacOS/MetasequoiaImeSettings"
panels="$build/server/msime_panels_snapshot.app/Contents/MacOS/msime_panels_snapshot"
for file in "$ime" "$settings" "$panels" "$build/bin/msime_window_smoke"; do
    [ -x "$file" ] || { echo "Missing $file. Run BUILD_TESTS=1 BUNDLE_DICTIONARIES=1 scripts/build.sh" >&2; exit 1; }
    if otool -L "$file" | grep -Eq '/opt/homebrew/|/usr/local/'; then
        echo "Non-system dylib in $file" >&2
        exit 1
    fi
done
plutil -lint "$app/Contents/Info.plist" "$app/Contents/Helpers/水杉输入法.app/Contents/Info.plist"
codesign --verify --deep --strict "$app"
/usr/bin/python3 -I - "$app" <<'PY'
from pathlib import Path
import plistlib, sys
contents = Path(sys.argv[1]) / 'Contents'
info = plistlib.loads((contents / 'Info.plist').read_bytes())
assert info['CFBundleName'] == '水杉'
assert info['CFBundleExecutable'] == 'msime-macos'
assert 'TISIconIsTemplate' not in info  # the colorful logo must not be flattened to a template mask
modes = info['ComponentInputModeDict']['tsInputModeListKey']
assert len(modes) == 2
assert info['tsInputMethodIconFileKey'] == 'Logo.tiff'
# Only the Chinese mode is a menu-bar item; the English mode stays a hidden
# internal target for Shift's 中/英 toggle.
assert info['ComponentInputModeDict']['tsVisibleInputModeOrderedArrayKey'] == \
    [info['CFBundleIdentifier'] + '.Chinese']

# Every TIFF representation must carry explicit XRes/YRes and unassociated
# alpha. HIToolbox resolves the icon's point size from the DPI tags, and
# CoreUI's template-mask extraction silently renders nothing for a
# premultiplied (ExtraSamples=1) TIFF; both quirks left the mode-switch popup
# near the caret drawing blank (fixed in tools/menu_icons.mm).
def assert_tiff_dpi(path):
    data = path.read_bytes()
    assert data[:2] == b'MM', 'expected big-endian TIFF'
    offset = int.from_bytes(data[4:8], 'big')
    seen = 0
    while offset:
        count = int.from_bytes(data[offset:offset + 2], 'big')
        tags = {}
        for i in range(count):
            entry = data[offset + 2 + i * 12: offset + 14 + i * 12]
            tags[int.from_bytes(entry[0:2], 'big')] = entry[8:12]
        assert 282 in tags and 283 in tags, f'{path.name}: rep {seen} has no XRes/YRes'
        assert int.from_bytes(tags[338][:2], 'big') == 2, f'{path.name}: rep {seen} alpha is premultiplied'
        seen += 1
        offset = int.from_bytes(data[offset + 2 + count * 12: offset + 6 + count * 12], 'big')
    assert seen >= 2, f'{path.name}: expected multi-rep TIFF'

for suffix, glyph in (('Chinese', 'Chinese.tiff'), ('English', 'English.tiff')):
    mode = modes[info['CFBundleIdentifier'] + '.' + suffix]
    assert mode['TISIntendedLanguage'] == 'zh-Hans', mode
    assert mode['TISIconLabels'] == {'Primary': '水杉'}, mode
    # Status bar / System Settings use the colorful logo; AlternateMenuIcon
    # keeps the 中/英 glyphs for the system input-source menus.
    assert mode['tsInputModeMenuIconFileKey'] == 'Logo.tiff', mode
    assert mode['tsInputModeAlternateMenuIconFileKey'] == glyph, mode
    assert mode['tsInputModePaletteIconFileKey'] == glyph, mode
    assert (contents / 'Resources' / glyph).is_file()
    assert_tiff_dpi(contents / 'Resources' / glyph)
assert modes[info['CFBundleIdentifier'] + '.English']['tsInputModeIsVisibleKey'] is False
assert modes[info['CFBundleIdentifier'] + '.Chinese']['tsInputModeIsVisibleKey'] is True
assert (contents / 'Resources' / 'Logo.tiff').is_file()
assert_tiff_dpi(contents / 'Resources' / 'Logo.tiff')
settings = contents / 'Helpers' / '水杉输入法.app'
settings_info = plistlib.loads((settings / 'Contents' / 'Info.plist').read_bytes())
assert settings_info['CFBundleDisplayName'] == '水杉输入法', settings_info.get('CFBundleDisplayName')
assert settings_info['CFBundleName'] == '水杉输入法', settings_info.get('CFBundleName')
assert settings_info.get('LSHasLocalizedDisplayName') is True
for lang in ('en', 'zh_CN', 'zh-Hans'):
    strings = settings / 'Contents' / 'Resources' / f'{lang}.lproj' / 'InfoPlist.strings'
    assert strings.is_file() and '水杉输入法' in strings.read_text(encoding='utf-8'), strings
PY
for file in "$ime" "$settings" "$(dirname "$app")/msime-input-source"; do
    [ "$(lipo -archs "$file")" = arm64 ] || { echo "Expected arm64 only in $file" >&2; exit 1; }
    minos="$(vtool -show-build "$file" | awk '$1 == "minos" {print $2; exit}')"
    [ "$minos" = "${MACOSX_DEPLOYMENT_TARGET:-13.0}" ] || { echo "Unexpected minimum macOS $minos in $file" >&2; exit 1; }
done
if grep -q 'UNVERIFIED-DEMO-ONLY' "$app"/Contents/Resources/skins/*/skin.toml; then
    echo 'Development-only skin in app' >&2
    exit 1
fi
profile="$(mktemp -d)"
trap 'rm -rf "$profile"' EXIT
export METASEQUOIA_IME_DATA_DIR="$profile/水杉数据" METASEQUOIA_IME_CONFIG_DIR="$profile/水杉数据"
export METASEQUOIA_IME_AUX_PORT_NAME="com.metasequoiaime.preview.$$" METASEQUOIA_IME_SETTINGS_INSTANCE="preview-$$"
unset METASEQUOIA_IME_SETTINGS_APP MSIME_PANELS_SNAPSHOT_KEEP
export METASEQUOIA_IME_LOG_DIR="$profile/logs"
mkdir -p "$METASEQUOIA_IME_DATA_DIR"
"$ime" --check-bundle
cd "$METASEQUOIA_IME_DATA_DIR"
for file in msime.db others.db english.db; do test -s "$file"; done
# Optional dictionaries are downloaded from Settings: the app ships only their empty tables.
for file in dict_japanese.dat msime-zhuyin.db; do test ! -e "$file"; done
for table in wubi86 wubi98 wubixsj; do test "$(sqlite3 msime.db "SELECT count(*) FROM $table")" = 0; done
for table in english_words en_zh_glosses zh_en_glosses; do test "$(sqlite3 english.db "SELECT count(*) FROM $table")" = 0; done
test "$(sqlite3 msime.db 'SELECT count(*) FROM quick_parases')" = 0
test "$(sqlite3 others.db 'SELECT count(*) FROM symbol_catalog')" -gt 0
test "$(sqlite3 others.db 'SELECT count(*) FROM symbol_code')" -gt 0
test "$(sqlite3 others.db "SELECT symbol FROM symbol_code WHERE code='xl' ORDER BY sort_order LIMIT 1")" = α
test "$(sqlite3 others.db "SELECT symbol FROM symbol_code WHERE code='alpha' AND mixed=1 ORDER BY sort_order LIMIT 1")" = α
# Simulate a partial upgrade with edits in both existing profiles.
sqlite3 msime.db "CREATE TABLE verify_preservation (id INTEGER); DROP TABLE wubixsj;
INSERT INTO wubi98 VALUES('zzzz','保留九八',123); INSERT INTO wubi86 VALUES('zzzz','保留八六',456);"
sqlite3 others.db "DROP TABLE symbol_code; DROP TABLE symbol_catalog;"
printf '\n# preserve-local-settings\n' >> config.toml
"$ime" --check-bundle
sqlite3 msime.db 'SELECT * FROM verify_preservation;'
test "$(sqlite3 msime.db 'SELECT count(*) FROM wubixsj')" = 0
test "$(sqlite3 msime.db "SELECT weight FROM wubi98 WHERE value='保留九八'")" = 123
test "$(sqlite3 msime.db "SELECT weight FROM wubi86 WHERE value='保留八六'")" = 456
test "$(sqlite3 others.db 'SELECT count(*) FROM symbol_catalog')" -gt 0
test "$(sqlite3 others.db 'SELECT count(*) FROM symbol_code')" -gt 0
test "$(sqlite3 others.db "SELECT symbol FROM symbol_code WHERE code='xl' ORDER BY sort_order LIMIT 1")" = α
grep -q 'preserve-local-settings' config.toml
/usr/bin/python3 -I - <<'PY'
from pathlib import Path
config = Path('config.toml')
text = config.read_text().replace('caret_state_indicator = false', 'caret_state_indicator = true')
assert 'floating_toolbar_handwriting = false' in text
config.write_text(text.replace('floating_toolbar_handwriting = false', 'floating_toolbar_handwriting = true'))
PY
cd "$repo"
# The remaining checks type with Wubi and take screenshots as if every dictionary had been downloaded.
rm -f "$METASEQUOIA_IME_DATA_DIR"/msime.db-* "$METASEQUOIA_IME_DATA_DIR"/english.db-*
/usr/bin/python3 -I scripts/build-dictionary-packs.py full "$build/factory-dictionaries" "$METASEQUOIA_IME_DATA_DIR"
output="$(mktemp -d "$build/preview-XXXXXX")"
mkdir "$output/settings"
"$build/bin/msime_window_smoke" "$output"
"$panels" "$output"
"$settings" --snapshot-pages "$output/settings"
"$build/bin/msime_input_pipeline_e2e" --check-reload
# The writer runs asynchronously and must retain the 98 profile across scheme changes.
test "$(sqlite3 "$METASEQUOIA_IME_DATA_DIR/msime.db" "SELECT value FROM wubi98 WHERE key='kg' ORDER BY weight DESC LIMIT 1")" = 吴
/usr/bin/python3 -I - "$output" <<'PY'
import pathlib, struct, sys
root = pathlib.Path(sys.argv[1])
expected = ['candidate', 'candidate-helpcode', 'toolbar', 'menu', 'caret_state', 'msime-panel-emoji', 'msime-panel-handwriting',
            'msime-panel-keyboard', 'msime-voice-overlay-0', 'msime-voice-overlay-1']
pages = list((root / 'settings').glob('*.png'))
expected_pages = {
    'input', 'appearance', 'helpcode', 'ai-settings', 'translation-settings', 'shortcut',
    'dict', 'skin', 'voice', 'screenkb-settings', 'handwriting-settings', 'tools-settings',
    'floating-toolbar', 'stats', 'sync-settings', 'advanced-settings', 'help-settings', 'about-settings', 'feedback-settings',
}
missing = expected_pages - {page.stem for page in pages}
if missing:
    raise SystemExit(f'Missing settings pages: {sorted(missing)}')
for name in pages + [root / (stem + '.png') for stem in expected]:
    data = name.read_bytes()
    if data[:8] != b'\x89PNG\r\n\x1a\n' or min(struct.unpack('>II', data[16:24])) < 10:
        raise SystemExit(f'Invalid snapshot {name}')
print(f'Verified {len(pages)} settings pages and {len(expected)} IME windows in {root}')
PY
