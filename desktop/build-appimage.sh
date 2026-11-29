#!/usr/bin/env bash
set -euo pipefail

source_dir=$(cd -- "$(dirname -- "$0")" && pwd)
project_dir=$(dirname -- "$source_dir")
runtime=${1:?Passa il percorso del runtime ufficiale AppImage type 2 per x86_64}
output=${2:-"$project_dir/Zello-PTT-Linux-0.1.11-x86_64.AppImage"}
ui_assets=${PTT_UI_ASSETS_DIR:?Imposta PTT_UI_ASSETS_DIR al percorso della cartella dell’interfaccia esterna al repository}

if [[ $(uname -m) != x86_64 || ! -x $runtime ]]; then
    printf '%s\n' 'Servono un host x86_64 e un runtime eseguibile.' >&2
    exit 1
fi

if [[ $("$runtime" --appimage-offset) != $(stat -c '%s' -- "$runtime") ]]; then
    printf '%s\n' 'Usa il file runtime-x86_64, privo di payload SquashFS.' >&2
    exit 1
fi

work=$(mktemp -d)
pending=
cleanup() {
    rm -rf -- "$work"
    if [[ -n $pending ]]; then rm -f -- "$pending"; fi
}
trap cleanup EXIT

appdir="$work/AppDir"
install -d "$appdir/usr/bin" "$appdir/usr/share/ptt-da-linux/web" \
    "$appdir/usr/share/applications" "$appdir/usr/share/icons/hicolor/256x256/apps"
read -r -a cflags <<< "$(pkg-config --cflags webkit2gtk-4.1 libsoup-3.0)"
read -r -a libraries <<< "$(pkg-config --libs webkit2gtk-4.1 libsoup-3.0)"
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror "${cflags[@]}" \
    "$source_dir/main.c" "$source_dir/playback.c" "$source_dir/preferences.c" "$source_dir/locale.c" \
    -o "$appdir/usr/bin/ptt-da-linux" "${libraries[@]}"
install -m 755 "$source_dir/AppRun" "$appdir/AppRun"
install -m 644 "$source_dir/ptt-da-linux.desktop" "$appdir/usr/share/applications/"
install -m 644 "$source_dir/ptt-da-linux.png" "$appdir/usr/share/icons/hicolor/256x256/apps/"
ln -s usr/share/applications/ptt-da-linux.desktop "$appdir/ptt-da-linux.desktop"
ln -s usr/share/icons/hicolor/256x256/apps/ptt-da-linux.png "$appdir/ptt-da-linux.png"
ln -s ptt-da-linux.png "$appdir/.DirIcon"
cp -a -- "$ui_assets/." "$appdir/usr/share/ptt-da-linux/web/"
python3 "$source_dir/native-locales.py" "$ui_assets/translations.json" \
    "$appdir/usr/share/ptt-da-linux/web/locale-native.ini"

mksquashfs "$appdir" "$work/payload.squashfs" -noappend -all-root -comp zstd \
    -processors 2 -no-progress -quiet
pending=$(mktemp -- "${output}.XXXXXX")
cat -- "$runtime" "$work/payload.squashfs" > "$pending"
chmod 755 -- "$pending"
mv -- "$pending" "$output"
pending=
printf '%s\n' "$output"
