#!/usr/bin/env python3
"""Replay a synthetic signal through the same output as the desktop app."""

import argparse
from array import array
from collections import defaultdict
import math
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time


def read_timing(path):
    arrivals = defaultdict(list)
    decoded = {}
    for line in path.read_text().splitlines():
        fields = dict(re.findall(r"([a-z]+)=(\d+)", line))
        if " rx-wire " in line:
            arrivals[fields["track"]].append(int(fields["t"]))
        elif " rx-decoder " in line and fields.get("failed") == "0":
            decoded[fields["track"]] = fields
    candidates = [track for track, times in arrivals.items()
                  if len(times) >= 10 and track in decoded
                  and int(decoded[track]["frames"]) == len(times)]
    if not candidates:
        raise ValueError("Il log non contiene una ricezione completa di almeno 10 pacchetti.")
    track = max(candidates, key=lambda i: max(b - a for a, b in zip(arrivals[i], arrivals[i][1:])))
    times = arrivals[track]
    offsets = [(t - times[0]) / 1_000_000 for t in times]
    return track, int(decoded[track]["rate"]), int(decoded[track]["samples"]), offsets


def signal(rate, samples):
    # The last three short tones rise in pitch so a missing ending is audible.
    marker_samples = round(rate * 0.15)
    marker_start = samples - 3 * marker_samples
    pcm = array("f")
    for i in range(samples):
        if i < marker_start:
            position = i % round(rate * 0.26)
            length = round(rate * 0.18)
            frequency = 350
        else:
            marker, position = divmod(i - marker_start, marker_samples)
            length = round(rate * 0.115)
            frequency = (500, 650, 850)[marker]
        envelope = max(0, min(1, position / (rate * 0.006), (length - position) / (rate * 0.006)))
        pcm.append(0.15 * envelope * math.sin(math.tau * frequency * position / rate))
    if sys.byteorder != "little":
        pcm.byteswap()
    return pcm.tobytes()


def chunks(data, rate, offsets):
    # The trace has the total samples, so approximate packet sizes in 10 ms steps.
    quantum = rate // 100
    nominal = math.ceil(len(data) / (4 * len(offsets) * quantum)) * quantum * 4
    cuts = [min(len(data), i * nominal) for i in range(len(offsets))] + [len(data)]
    return [(offset, data[first:last]) for offset, first, last in zip(offsets, cuts, cuts[1:])]


def play(pacat, rate, blocks, label, log):
    command = [pacat, "--playback", "--raw", "--format=float32le", f"--rate={rate}", "--channels=1",
               "--latency-msec=120", "--client-name=Zello PTT Linux", "--stream-name=Ricezione Zello Work", "--verbose"]
    print(f"{label}. Ascolta i tre toni acuti finali.", flush=True)
    with tempfile.TemporaryFile() as stderr:
        with subprocess.Popen(command, stdin=subprocess.PIPE, stderr=stderr) as player:
            start = time.monotonic()
            try:
                for offset, data in blocks:
                    time.sleep(max(0, start + offset - time.monotonic()))
                    player.stdin.write(data)
                    player.stdin.flush()
                player.stdin.close()
                player.wait(timeout=10)
            except (BrokenPipeError, subprocess.TimeoutExpired):
                if player.poll() is None:
                    player.kill()
                player.wait()
        stderr.seek(0)
        detail = stderr.read().decode(errors="replace")
    log.write(f"\n[{label}] exit={player.returncode}\n{detail}\n")
    log.flush()
    if player.returncode:
        raise RuntimeError("L'uscita audio è terminata con errore. Controlla il log della riproduzione.")


def main():
    downloads = Path.home() / "Downloads"
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", type=Path, default=downloads / "zello-audio.log")
    parser.add_argument("--pianifica", action="store_true", help="Verifica i dati senza riprodurre audio")
    parser.add_argument("--verifica-buffer", action="store_true", help="Riproduci solo la prova con il buffer della 0.1.4")
    args = parser.parse_args()
    track, rate, samples, offsets = read_timing(args.log)
    data = signal(rate, samples)
    timed = chunks(data, rate, offsets)
    if b"".join(part for _, part in timed) != data or not all(part for _, part in timed):
        raise ValueError("I dati del log non consentono di ricostruire una sequenza di blocchi valida.")
    gap_ms = round(1000 * max(b - a for a, b in zip(offsets, offsets[1:])))
    summary = f"Traccia {track}, {len(timed)} blocchi, {samples / rate:.2f} s di audio, intervallo massimo {gap_ms} ms."
    print(summary, flush=True)
    if args.pianifica:
        return
    pacat = shutil.which("pacat")
    if not pacat:
        raise RuntimeError("Impossibile trovare pacat.")
    if args.verifica_buffer:
        destination = downloads / "zello-riproduzione-buffer.log"
        wait = min(0.320, offsets[-1])
        with destination.open("w") as log:
            log.write(summary + "\n")
            play(pacat, rate, [(max(wait, offset), part) for offset, part in timed], "Prova C, buffer iniziale", log)
        print(f"Log salvato in {destination}")
        return
    destination = downloads / "zello-riproduzione.log"
    with destination.open("w") as log:
        log.write(summary + "\n")
        play(pacat, rate, [(0, data)], "Prova A, audio continuo", log)
        time.sleep(0.7)
        play(pacat, rate, timed, "Prova B, tempi registrati nel log", log)
    print(f"Log salvato in {destination}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as error:
        sys.exit(str(error))
