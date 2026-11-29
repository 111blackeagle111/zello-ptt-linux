# Zello PTT Linux

[Read in English](README.en.md)

Zello PTT Linux è un’app desktop per parlare e ascoltare su un canale Zello Work. È distribuita come AppImage x86_64 e usa GTK 3, WebKitGTK 4.1 e `pacat` per l’uscita audio. È stata provata su KDE neon.

![Finestra di Zello PTT Linux con il modulo di accesso al canale e il pulsante Parla](./demo.png)

## Parlare sul canale

Scarica `Zello-PTT-Linux-0.1.11-x86_64.AppImage` dalle release del progetto. Rendila eseguibile e aprila dal gestore file. L’AppImage contiene i file dell’interfaccia e si apre in una finestra propria. [Release su GitHub](https://github.com/111blackeagle111/zello-ptt-linux/releases/tag/v0.1.11)

Puoi avviarla anche da terminale, dalla cartella in cui l’hai scaricata.

```bash
chmod +x ./Zello-PTT-Linux-0.1.11-x86_64.AppImage
./Zello-PTT-Linux-0.1.11-x86_64.AppImage
```

Inserisci il nome della rete senza `.zellowork.com`, il tuo nome utente, la password e il nome esatto del canale. Quando il canale è **Online**, tieni premuto **Parla** e aspetta il messaggio **Parla ora**. Rilascia il pulsante quando hai finito. Se il pulsante è selezionato, puoi tenere premuto anche Spazio o Invio. Al primo tentativo l’app chiede il permesso di usare il microfono. Dopo averlo concesso, premi di nuovo **Parla**.

Se usi spesso lo stesso canale, **Salva profilo** memorizza rete, utente e canale su questo PC. Quando ti colleghi, inserisci di nuovo la password. **Modalità mini** tiene il canale, lo stato e il pulsante Parla in una finestra più piccola. Con **Espandi** torni alla vista completa.

Al primo avvio l’app usa la lingua del sistema, se disponibile, oppure l’inglese. Puoi cambiarla dal menu **Lingua**. L’app ricorda la scelta. Sono disponibili italiano, inglese, francese, spagnolo, tedesco e portoghese.

Per controllare ricezione e trasmissione, entra in un canale di prova con qualcuno che usa l’app ufficiale Zello. Invia un breve messaggio da Linux e chiedi una risposta.

## Compilare dai sorgenti

Su Debian e Ubuntu, installa le dipendenze di compilazione.

```bash
sudo apt install build-essential pkg-config python3 libwebkit2gtk-4.1-dev libsoup-3.0-dev squashfs-tools
```

Apri un terminale nella cartella principale del progetto. Scarica l’AppImage 0.1.11 in `~/Downloads` e adatta `base` se l’hai salvata altrove. Questi comandi estraggono il runtime e i file modificabili dell’interfaccia in una directory temporanea, poi compilano una nuova AppImage dai sorgenti desktop. [Release su GitHub](https://github.com/111blackeagle111/zello-ptt-linux/releases/tag/v0.1.11)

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

Modifica il codice Linux in `desktop/` e i file dell’interfaccia in `$PTT_UI_ASSETS_DIR`. Per ricompilare dopo le modifiche, riesegui l’ultimo comando nello stesso terminale. Puoi aprire `Zello-PTT-Linux-local-x86_64.AppImage` dal gestore file.

Con Node.js installato, esegui `./tests/run.sh` nello stesso terminale per controllare la riproduzione, il recupero dagli errori audio e il salvataggio dei profili. I test usano un’uscita audio simulata.

L’app invia le credenziali direttamente a Zello Work tramite un WebSocket sicuro. Lo SDK Zello Channels incluso proviene dal commit `4658469` e la sua licenza si trova in `$PTT_UI_ASSETS_DIR/sdk/LICENSE.txt`. [SDK Zello Channels](https://github.com/zelloptt/zello-channel-api/tree/4658469e35701994b89e14ef5ab9d69c9c2ee712/sdks/js/dist)

## Diagnostica dell’audio tagliato

Chiudi l’app e riaprila da terminale, dalla cartella in cui l’hai scaricata, con la diagnostica attiva. Ricevi un messaggio e inviane uno, poi chiudi l’app. Il log raccoglie tempi, conteggi dei pacchetti e dei campioni. Voce e credenziali restano fuori dal log.

```bash
(
    umask 077
    ./Zello-PTT-Linux-0.1.11-x86_64.AppImage --diagnostica-audio 2> "$HOME/Downloads/zello-audio-nuovo.log"
)
```

Dalla cartella principale del progetto, questo comando riproduce un suono sintetico usando i tempi registrati e il buffer di avvio. Il risultato viene scritto in `~/Downloads/zello-riproduzione-buffer.log`.

```bash
python3 ./tests/replay-rx-timing.py --verifica-buffer --log "$HOME/Downloads/zello-audio-nuovo.log"
```
