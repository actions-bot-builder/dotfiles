#!/usr/bin/env python3

import json
import os
import shutil
import subprocess
import sys
from datetime import datetime


DISCORD_SINK = "Virtual_Mic_Sink"
GAME_VOICE_SINK = "Game_Voice_Mic_Sink"
EASY_EFFECTS_SINK = "easyeffects_sink"
SOUNDBOARD_SINK = "Soundboard_Sink"
EASY_EFFECTS_SOURCE = "easyeffects_source"
CONFIG_FILE = os.path.expanduser("~/.config/midi_soundboard.json")

REQUIRED_PORTS = (
    f"{EASY_EFFECTS_SOURCE}:capture_FL",
    f"{EASY_EFFECTS_SOURCE}:capture_FR",
    f"{DISCORD_SINK}:playback_FL",
    f"{DISCORD_SINK}:playback_FR",
    f"{GAME_VOICE_SINK}:playback_FL",
    f"{GAME_VOICE_SINK}:playback_FR",
    f"{SOUNDBOARD_SINK}:monitor_FL",
    f"{SOUNDBOARD_SINK}:monitor_FR",
    f"{EASY_EFFECTS_SINK}:playback_FL",
    f"{EASY_EFFECTS_SINK}:playback_FR",
)

INTERESTING_WORDS = (
    "Soundboard",
    "soundboard",
    "VirtualMic",
    "Virtual Mic",
    "Virtual_Mic",
    "GameVoice",
    "Game Voice",
    "Game_Voice",
    "easyeffects",
    "Easy Effects",
    "EasyEffects",
    "bluez",
    "Bluetooth",
    "alsa_output",
    "pw-loopback",
)


def heading(title: str) -> None:
    print()
    print("=" * 80)
    print(title)
    print("=" * 80)


def run(command: list[str], timeout: int = 15) -> tuple[int, str, str]:
    print("$ " + " ".join(command))

    try:
        result = subprocess.run(
            command,
            text=True,
            capture_output=True,
            timeout=timeout,
        )
    except FileNotFoundError:
        message = f"Command not found: {command[0]}"
        print(f"ERROR: {message}", file=sys.stderr)
        return 127, "", message
    except subprocess.TimeoutExpired as error:
        stdout = error.stdout or ""
        stderr = error.stderr or ""
        print(f"ERROR: timed out after {timeout} seconds", file=sys.stderr)

        if stdout:
            print(stdout.rstrip())

        if stderr:
            print(stderr.rstrip(), file=sys.stderr)

        return 124, stdout, stderr

    print(f"exit code: {result.returncode}")

    if result.stdout:
        print("--- stdout ---")
        print(result.stdout.rstrip())

    if result.stderr:
        print("--- stderr ---", file=sys.stderr)
        print(result.stderr.rstrip(), file=sys.stderr)

    return result.returncode, result.stdout, result.stderr


def filtered(text: str) -> list[str]:
    return [
        line
        for line in text.splitlines()
        if any(word.lower() in line.lower() for word in INTERESTING_WORDS)
    ]


def parse_active_links(text: str) -> set[tuple[str, str]]:
    """
    Parse pw-link -l output.

    Lines look like:
        326 Soundboard_Sink:monitor_FL -> Virtual_Mic_Sink:playback_FL
    """
    links: set[tuple[str, str]] = set()
    for line in text.splitlines():
        if "->" in line:
            parts = line.split("->")
            if len(parts) == 2:
                src_str = parts[0].strip()
                dst_str = parts[1].strip()
                if " " in src_str:
                    first_word, rest = src_str.split(" ", 1)
                    if first_word.isdigit():
                        src_str = rest.strip()
                if src_str and dst_str:
                    links.add((src_str, dst_str))
    return links


def print_matching_links(links: set[tuple[str, str]]) -> None:
    relevant = sorted(
        (source, destination)
        for source, destination in links
        if any(
            word.lower() in source.lower() or word.lower() in destination.lower()
            for word in INTERESTING_WORDS
        )
    )

    if not relevant:
        print("No relevant exact PipeWire links found.")
        return

    for source, destination in relevant:
        print(f"{source} -> {destination}")


def get_expected_and_prohibited_links(mode: str) -> tuple[set[tuple[str, str]], set[tuple[str, str]]]:
    # Monitoring is always expected
    monitoring = {
        (f"{SOUNDBOARD_SINK}:monitor_FL", f"{EASY_EFFECTS_SINK}:playback_FL"),
        (f"{SOUNDBOARD_SINK}:monitor_FR", f"{EASY_EFFECTS_SINK}:playback_FR"),
    }

    voice_discord = {
        (f"{EASY_EFFECTS_SOURCE}:capture_FL", f"{DISCORD_SINK}:playback_FL"),
        (f"{EASY_EFFECTS_SOURCE}:capture_FR", f"{DISCORD_SINK}:playback_FR"),
    }
    voice_game = {
        (f"{EASY_EFFECTS_SOURCE}:capture_FL", f"{GAME_VOICE_SINK}:playback_FL"),
        (f"{EASY_EFFECTS_SOURCE}:capture_FR", f"{GAME_VOICE_SINK}:playback_FR"),
    }
    sb_discord = {
        (f"{SOUNDBOARD_SINK}:monitor_FL", f"{DISCORD_SINK}:playback_FL"),
        (f"{SOUNDBOARD_SINK}:monitor_FR", f"{DISCORD_SINK}:playback_FR"),
    }
    sb_game = {
        (f"{SOUNDBOARD_SINK}:monitor_FL", f"{GAME_VOICE_SINK}:playback_FL"),
        (f"{SOUNDBOARD_SINK}:monitor_FR", f"{GAME_VOICE_SINK}:playback_FR"),
    }

    if mode == "GAME_SB_VOICE_DISCORD":
        expected = monitoring | voice_discord | sb_discord | sb_game
        prohibited = voice_game
    elif mode == "GAME_SB_ONLY_VOICE_DISCORD":
        expected = monitoring | voice_discord | sb_game
        prohibited = voice_game | sb_discord
    elif mode == "DISCORD_ONLY":
        expected = monitoring | voice_discord | sb_discord
        prohibited = voice_game | sb_game
    elif mode == "GAME_ONLY":
        expected = monitoring | voice_game | sb_game
        prohibited = voice_discord | sb_discord
    elif mode == "BOTH_FULL":
        expected = monitoring | voice_discord | voice_game | sb_discord | sb_game
        prohibited = set()
    else:
        expected = monitoring
        prohibited = set()

    return expected, prohibited


def main() -> int:
    heading("SOUNDBOARD / PIPEWIRE DIAGNOSTIC")
    print(f"Time: {datetime.now().isoformat(timespec='seconds')}")
    print(f"User: {os.environ.get('USER', '<unset>')}")
    print("XDG_RUNTIME_DIR: " + os.environ.get("XDG_RUNTIME_DIR", "<unset>"))

    mode = "GAME_SB_VOICE_DISCORD"
    if os.path.exists(CONFIG_FILE):
        try:
            with open(CONFIG_FILE, "r", encoding="utf-8") as f:
                data = json.load(f)
                mode = data.get("destination_sink", "GAME_SB_VOICE_DISCORD")
        except Exception:
            pass

    print(f"Active Configured Mode: {mode}")

    heading("COMMAND AVAILABILITY")

    for command in (
        "pw-link",
        "wpctl",
        "pactl",
        "systemctl",
        "bluetoothctl",
    ):
        print(f"{command}: {shutil.which(command) or 'NOT FOUND'}")

    heading("USER SERVICES")
    run(["systemctl", "--user", "is-active", "pipewire.service"])
    run(["systemctl", "--user", "is-active", "wireplumber.service"])
    run(["systemctl", "--user", "is-active", "pipewire-pulse.service"])
    run(["systemctl", "--user", "is-active", "easyeffects.service"])

    heading("PIPEWIRE PORTS")
    _, outputs, _ = run(["pw-link", "-o"])
    _, inputs, _ = run(["pw-link", "-i"])

    all_ports = outputs + "\n" + inputs

    heading("RELEVANT OUTPUT PORTS")
    output_lines = filtered(outputs)
    print("\n".join(output_lines) if output_lines else "No relevant ports found.")

    heading("RELEVANT INPUT PORTS")
    input_lines = filtered(inputs)
    print("\n".join(input_lines) if input_lines else "No relevant ports found.")

    heading("REQUIRED PORT CHECK")
    all_present = True

    for port in REQUIRED_PORTS:
        present = port in all_ports
        all_present = all_present and present
        status = "OK" if present else "MISSING"
        print(f"[{status}] {port}")

    heading("EXACT PIPEWIRE LINK GRAPH")
    link_exit, link_output, _ = run(["pw-link", "-l"])

    exact_links = parse_active_links(link_output)

    print()
    print("Relevant exact links:")
    print_matching_links(exact_links)

    expected_links, prohibited_links = get_expected_and_prohibited_links(mode)

    heading(f"EXPECTED LINK CHECK FOR MODE '{mode}'")
    missing_links = []
    for source, destination in sorted(expected_links):
        present = (source, destination) in exact_links
        if not present:
            missing_links.append((source, destination))
        status = "PRESENT" if present else "MISSING"
        print(f"[{status}] {source} -> {destination}")

    heading(f"PROHIBITED LINK CHECK FOR MODE '{mode}'")
    active_prohibited = []
    for source, destination in sorted(prohibited_links):
        present = (source, destination) in exact_links
        if present:
            active_prohibited.append((source, destination))
        status = "VIOLATION (ACTIVE)" if present else "OK (INACTIVE)"
        print(f"[{status}] {source} -> {destination}")

    heading("WRONG STATIC-HARDWARE ROUTE CHECK")

    static_hardware_routes = sorted(
        (source, destination)
        for source, destination in exact_links
        if source.startswith(f"{SOUNDBOARD_SINK}:monitor_")
        and destination.startswith("alsa_output.")
    )

    if static_hardware_routes:
        print("WARNING: stale soundboard links to a physical ALSA device found:")

        for source, destination in static_hardware_routes:
            print(f"  {source} -> {destination}")
    else:
        print(
            "OK: no SoundboardSink monitor links directly target "
            "a physical ALSA output."
        )

    heading("WIREPLUMBER STATUS")
    run(["wpctl", "status"])

    heading("PULSE AUDIO DETAILS")
    run(["pactl", "info"])
    run(["pactl", "list", "short", "sinks"])
    run(["pactl", "list", "short", "sink-inputs"])

    heading("RESULT")

    if not all_present:
        print("FAIL: one or more required PipeWire ports are missing.")
        return 1

    if link_exit != 0:
        print("FAIL: could not read the PipeWire link graph.")
        return 1

    if missing_links:
        print("FAIL: one or more expected soundboard links are missing.")
        for source, destination in missing_links:
            print(f"  Missing: {source} -> {destination}")
        return 1

    if active_prohibited:
        print("FAIL: one or more prohibited routes are currently active!")
        for source, destination in active_prohibited:
            print(f"  Prohibited link active: {source} -> {destination}")
        return 1

    if static_hardware_routes:
        print(
            "WARN: expected dynamic routes exist, but old static "
            "speaker routes also remain."
        )
        return 2

    print(f"PASS: Audio graph matches all routing rules for mode '{mode}'.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
