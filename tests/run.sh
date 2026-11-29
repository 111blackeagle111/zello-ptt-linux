#!/usr/bin/env bash
set -euo pipefail
ulimit -c 0

test_dir=$(cd -- "$(dirname -- "$0")" && pwd)
ui_assets=${PTT_UI_ASSETS_DIR:?Imposta PTT_UI_ASSETS_DIR al percorso della cartella dell’interfaccia esterna al repository}
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT

node --test "$test_dir/desktop-reception.cjs"
read -r -a cflags <<< "$(pkg-config --cflags webkit2gtk-4.1)"
read -r -a libraries <<< "$(pkg-config --libs webkit2gtk-4.1)"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror "${cflags[@]}" "$test_dir/native-playback.c" \
    -o "$temp/native-playback" "${libraries[@]}"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror "${cflags[@]}" "$test_dir/native-preferences.c" "$test_dir/../desktop/locale.c" \
    -o "$temp/native-preferences" "${libraries[@]}"
mkdir "$temp/web"
python3 "$test_dir/../desktop/native-locales.py" "$ui_assets/translations.json" "$temp/web/locale-native.ini"
PTT_TEST_PROFILES="$temp/profiles" PTT_TEST_WEB_ROOT="$temp/web" \
    XDG_CONFIG_HOME="$temp/config" LANGUAGE=fr_FR:en "$temp/native-preferences"

mkdir "$temp/bin" "$temp/no-pacat"
cat > "$temp/bin/pacat" <<'PACAT'
#!/bin/sh
set -eu
rate=
for argument; do
    case $argument in --rate=*) rate=${argument#--rate=} ;; esac
done
test -n "$rate"
printf '%s\n' "$rate" >> "$PTT_TEST_DIR/launches"
if [ "$PTT_TEST_MODE" = failing ]; then exit 1; fi
if [ "$PTT_TEST_MODE" = stalled ] && [ "$rate" = 48000 ]; then exec /bin/sleep 60; fi
/bin/cat > "$PTT_TEST_DIR/$rate.pcm"
PACAT
chmod 755 "$temp/bin/pacat"

for mode in healthy buffered failing missing stalled; do
    mkdir "$temp/$mode"
    case $mode in
        missing) test_path="$temp/no-pacat" ;;
        *) test_path="$temp/bin:$PATH" ;;
    esac
    PATH="$test_path" PTT_TEST_DIR="$temp/$mode" PTT_TEST_MODE="$mode" G_DEBUG=fatal-criticals \
        "$temp/native-playback" "$mode"
done
test "$(wc -l < "$temp/failing/launches")" -eq 2
test ! -e "$temp/missing/launches"

mkdir "$temp/levels"
PATH="$temp/bin:$PATH" PTT_TEST_DIR="$temp/levels" PTT_TEST_MODE=healthy PTT_TEST_LEVELS=1 \
    G_DEBUG=fatal-criticals "$temp/native-playback" healthy 2> "$temp/levels.log"
grep -q 'rx-output drained track=1 .*active_samples=3 peak=0\.750000' "$temp/levels.log"
grep -q 'rx-output drained track=2 .*active_samples=3 peak=0\.750000' "$temp/levels.log"
