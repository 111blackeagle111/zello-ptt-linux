# Zello PTT Linux

[Leggi in italiano](README.md)

Zello PTT Linux is a desktop app for talking and listening on a Zello Work channel. It comes as an x86_64 AppImage and uses GTK 3, WebKitGTK 4.1 and `pacat` for audio output. It was tested on KDE neon.

![Zello PTT Linux desktop window with the channel sign-in form and Talk button](./demo.png)

## Get on the air

Download `Zello-PTT-Linux-0.1.11-x86_64.AppImage` from the project releases. Make it executable and open it from your file manager. The AppImage includes its interface files and opens its own window. [GitHub Releases](https://github.com/111blackeagle111/zello-ptt-linux/releases/tag/v0.1.11)

From the download directory, you can also launch it from a terminal.

```bash
chmod +x ./Zello-PTT-Linux-0.1.11-x86_64.AppImage
./Zello-PTT-Linux-0.1.11-x86_64.AppImage
```

Enter your network name without `.zellowork.com`, your username and password, and the exact channel name. Once the channel is **Online**, hold **Talk** and wait for **Transmitting. Speak now.** Release the button when you're done. You can also hold Space or Enter while the Talk button has focus. The first time you try to transmit, the app asks for microphone access. Grant it, then press **Talk** again.

If you use the same channel regularly, **Save profile** keeps the network, username and channel on this PC. Enter your password again when you connect. **Mini mode** keeps the channel name, status and Talk button in a smaller window. Select **Expand** to return to the full radio view.

The app follows your system language on first launch and falls back to English if needed. Pick a different language from the **Language** menu and the app will remember it. Italian, English, French, Spanish, German and Portuguese are available.

To check both directions, join a test channel with someone using the official Zello app. Send a short message from Linux and have them reply.

## Build from source

On Debian or Ubuntu, install the build dependencies.

```bash
sudo apt install build-essential pkg-config python3 libwebkit2gtk-4.1-dev libsoup-3.0-dev squashfs-tools
```

Open a terminal at the root of the source checkout. Download the 0.1.11 AppImage into `~/Downloads` and adjust `base` if you saved it elsewhere. The commands below extract the matching runtime and the editable interface files into a temporary directory, then compile a new AppImage from the current desktop sources. [GitHub Releases](https://github.com/111blackeagle111/zello-ptt-linux/releases/tag/v0.1.11)

```bash
base="$HOME/Downloads/Zello-PTT-Linux-0.1.11-x86_64.AppImage"
build_dir=$(mktemp -d)
chmod +x "$base"
offset=$("$base" --appimage-offset)
head -c "$offset" "$base" > "$build_dir/runtime-x86_64"
chmod +x "$build_dir/runtime-x86_64"
unsquashfs -o "$offset" -processors 2 -d "$build_dir/extracted" "$base" usr/share/ptt-da-linux/web
export PTT_UI_ASSETS_DIR="$build_dir/extracted/usr/share/ptt-da-linux/web"
./desktop/build-appimage.sh "$build_dir/runtime-x86_64" "$PWD/Zello-PTT-Linux-local-x86_64.AppImage"
```

Edit the Linux code in `desktop/` and the interface files in `$PTT_UI_ASSETS_DIR`. After editing, rerun the last command in the same terminal to rebuild. The resulting `Zello-PTT-Linux-local-x86_64.AppImage` opens directly from the file manager.

With Node.js installed, run `./tests/run.sh` in the same terminal to check playback, recovery from playback errors and profile storage. The tests use simulated audio output.

The app sends your sign-in details directly to Zello Work over a secure WebSocket. The included Zello Channels SDK comes from commit `4658469`. Its license is at `$PTT_UI_ASSETS_DIR/sdk/LICENSE.txt`. [Zello Channels SDK](https://github.com/zelloptt/zello-channel-api/tree/4658469e35701994b89e14ef5ab9d69c9c2ee712/sdks/js/dist)

## Diagnose clipped audio

Close the app and reopen it from the download directory with audio diagnostics enabled. Receive one message and send one, then close the app. The log captures packet counts, sample counts and timing. Voice and credentials stay out of the log.

```bash
(
    umask 077
    ./Zello-PTT-Linux-0.1.11-x86_64.AppImage --diagnostica-audio 2> "$HOME/Downloads/zello-audio-nuovo.log"
)
```

To hear a synthetic replay using the recorded timing and the startup buffer, run the command below. It writes its results to `~/Downloads/zello-riproduzione-buffer.log`.

```bash
python3 ./tests/replay-rx-timing.py --verifica-buffer --log "$HOME/Downloads/zello-audio-nuovo.log"
```
