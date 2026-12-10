#!/usr/bin/env python3
"""Select Linux raw MIDI endpoints and store the host's three-port JSON config."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bridge", required=True, type=Path)
    parser.add_argument("--prefs", required=True, type=Path)
    parser.add_argument("--list", action="store_true", help="List endpoints without changing preferences")
    args = parser.parse_args()
    result = subprocess.run([str(args.bridge), "--list-ids"], check=True, capture_output=True, text=True)
    devices = {"input": [], "output": []}
    for line in result.stdout.splitlines():
        direction, uid, name = line.split(" ", 2)
        devices["input" if direction == "IN" else "output"].append((int(uid), bytes.fromhex(name).decode("utf-8", "replace")))
    for kind, entries in devices.items():
        print(f"\nMIDI {kind}:")
        for idx, (_, name) in enumerate(entries, 1):
            print(f"  {idx}. {name}")
        if not entries:
            print("  No raw MIDI endpoints found")
    if args.list:
        return
    if not devices["input"] or not devices["output"]:
        raise SystemExit("Connect a USB MIDI interface first. No preferences changed.")
    old = {}
    if args.prefs.exists():
        try:
            old = json.loads(args.prefs.read_text())
        except (ValueError, OSError):
            pass
    previous = old.get("ports", [])
    if not isinstance(previous, list):
        previous = []
    ports = []
    used = {"input": set(), "output": set()}
    try:
        for index in range(3):
            previous_port = previous[index] if index < len(previous) and isinstance(previous[index], dict) else {}
            if index > 0 and not previous_port and input(f"\nConfigure optional port {index+1}? [y/N] ").strip().lower() != "y":
                ports.append({"input": None, "output": None})
                continue
            pair = {}
            for kind, entries in devices.items():
                current = previous_port.get(kind)
                default = next((i for i, (uid, _) in enumerate(entries, 1) if uid == current), None)
                if default is None and index == 0 and len(entries) == 1:
                    default = 1
                if default is None and index > 0:
                    default = 0
                while True:
                    hint = f" [{default}]" if default is not None else ""
                    raw = input(f"Port {index+1} {kind} (0 = disconnected for optional ports){hint}: ").strip()
                    try:
                        choice = int(raw) if raw else default
                        if choice is None or not 0 <= choice <= len(entries) or (index == 0 and choice == 0):
                            raise ValueError()
                        value = entries[choice-1][0] if choice else None
                        if value is not None and value in used[kind]:
                            print("Already assigned; choose a different endpoint.")
                            continue
                        pair[kind] = value
                        if value is not None:
                            used[kind].add(value)
                        break
                    except ValueError:
                        print("Invalid choice.")
            ports.append(pair)
        if previous == ports:
            print("MIDI preferences unchanged.")
            return
        if input("\nSave these MIDI selections? [y/N] ").strip().lower() != "y":
            print("No preferences changed.")
            return
    except (EOFError, KeyboardInterrupt):
        print("\nNo preferences changed.")
        return
    args.prefs.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode="w", dir=args.prefs.parent, prefix=".midi-", delete=False) as handle:
        temp = handle.name
        json.dump({"ports": ports}, handle, indent=2)
        handle.write("\n")
        handle.flush()
        os.fsync(handle.fileno())
    os.chmod(temp, 0o600)
    os.replace(temp, args.prefs)
    print("MIDI preferences saved. Restart the MCL service to apply changes.")

if __name__ == "__main__":
    main()
