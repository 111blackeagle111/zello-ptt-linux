#!/usr/bin/env python3
"""Export the GTK strings from the shared translation catalog."""

import json
from pathlib import Path
import sys


def escape(value):
    return value.replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r")


source, output = map(Path, sys.argv[1:])
catalog = json.loads(source.read_text(encoding="utf-8"))
with output.open("w", encoding="utf-8") as destination:
    for language, strings in catalog.items():
        destination.write(f"[{language}]\n")
        for key, value in strings.items():
            if key == "loading" or key.startswith("native"):
                destination.write(f"{key}={escape(value)}\n")
        destination.write("\n")
