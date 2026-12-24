#!/usr/bin/env -S uv run --script
# /// script
# dependencies = [
#     "mido",
#     "python-rtmidi",
# ]
# ///

#    uv run soundboard/debug_midi.py

# 2. Perform each of these actions on your Arturia MiniLab:
#    - **Main Black Knob (Under the Screen)**:
#      - Turn left
#      - Turn right
#      - Click/press down
#    - **Pads (1 to 8)**: Press each pad once.
#    - **Knobs (1 to 8)**: Turn each knob slightly.
#    - **Faders (1 to 4)**: Move each fader up and down.

# 3. Use the output to update `soundboard/src/keyboard_widget.cpp` and
#    `soundboard/src/main_window.cpp` with the exact controls for your controller mode.

import sys

import mido


def main():
    print("=" * 60)
    print(" MIDI INPUT DIAGNOSTIC TOOL ")
    print("=" * 60)

    ports = mido.get_input_names()
    if not ports:
        print("ERROR: No MIDI input ports detected!")
        sys.exit(1)

    print("\nAvailable MIDI Input Ports:")
    for idx, name in enumerate(ports):
        print(f"  [{idx}] {name}")

    # Auto-select MiniLab / Arturia or first non-'Midi Through' port
    selected_port = None
    for name in ports:
        name_lower = name.lower()
        if "midi through" not in name_lower and any(
            kw in name_lower for kw in ["arturia", "minilab", "midi"]
        ):
            selected_port = name
            break

    if not selected_port:
        selected_port = ports[0]

    print(f"\nAuto-selected Port: '{selected_port}'")
    print("Listening for MIDI events in real-time...")
    print("Perform the actions below, then press Ctrl+C to exit.\n" + "-" * 60)

    try:
        with mido.open_input(selected_port) as inport:
            for msg in inport:
                if msg.type == "control_change":
                    print(
                        f"  [CONTROL CHANGE] Channel: {msg.channel:<2} | CC: {msg.control:<3} | Value: {msg.value:<3}"
                    )
                elif msg.type in ("note_on", "note_off"):
                    print(
                        f"  [{msg.type.upper():<14}] Channel: {msg.channel:<2} | Note: {msg.note:<3} | Velocity: {msg.velocity:<3}"
                    )
                elif msg.type == "pitchwheel":
                    print(
                        f"  [PITCHWHEEL]     Channel: {msg.channel:<2} | Pitch: {msg.pitch}"
                    )
                else:
                    print(f"  [OTHER ({msg.type})] {msg}")
    except KeyboardInterrupt:
        print("\n" + "=" * 60)
        print("Diagnostic stopped.")
    except Exception as e:
        print(f"\nERROR reading MIDI port: {e}")


if __name__ == "__main__":
    main()
