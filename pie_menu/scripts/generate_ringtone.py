#!/usr/bin/env python3
"""Generate Pie Menu's short synthetic timer chime without third-party audio."""

from __future__ import annotations

import math
import struct
import wave
from pathlib import Path


SAMPLE_RATE = 22_050
MOTIF = ((784.0, 0.34), (0.0, 0.10), (988.0, 0.34), (0.0, 0.10), (1175.0, 0.48), (0.0, 0.30))
OUTPUT = Path(__file__).resolve().parents[1] / "assets" / "ringtone.wav"


def samples() -> bytes:
    pcm = bytearray()
    for frequency, duration in MOTIF * 2:
        count = round(SAMPLE_RATE * duration)
        for index in range(count):
            if frequency == 0.0:
                value = 0.0
            else:
                elapsed = index / SAMPLE_RATE
                envelope = min(1.0, elapsed / 0.012) * math.exp(-3.2 * elapsed / duration)
                fundamental = math.sin(2.0 * math.pi * frequency * elapsed)
                overtone = math.sin(4.0 * math.pi * frequency * elapsed) * 0.22
                value = 0.28 * envelope * (fundamental + overtone)
            pcm.extend(struct.pack("<h", round(max(-1.0, min(1.0, value)) * 32767)))
    return bytes(pcm)


def main() -> None:
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(OUTPUT), "wb") as audio:
        audio.setnchannels(1)
        audio.setsampwidth(2)
        audio.setframerate(SAMPLE_RATE)
        audio.writeframes(samples())
    print(OUTPUT)


if __name__ == "__main__":
    main()
