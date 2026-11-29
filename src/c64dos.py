#!/usr/bin/env python3
"""
BRICK-64 / C64-DOS Simulator
A playful DOS-style CLI that emulates the feel of a Commodore 64 with a C64-DOS cartridge.
"""

import sys
import time
import random
from typing import Dict, List, Optional

# Simulated disk contents (blocks are approximate)
DISK: Dict[str, dict] = {
    "BRICK-64": {"type": "DEL", "blocks": 0, "note": "disk name"},
    "HELLO.PRG": {"type": "PRG", "blocks": 12, "content": None},
    "README.SEQ": {"type": "SEQ", "blocks": 34, "content": (
        "BRICK-64 / C64-DOS\n"
        "==================\n\n"
        "Welcome to the LEGO-style Commodore 64 experience.\n"
        "This is a sequential file living on a simulated 1541.\n\n"
        "Type HELP for available commands.\n"
        "Type BASIC to return to the real (or emulated) BASIC.\n"
    )},
}

FREE_BLOCKS = 202
DISK_NAME = "BRICK-64"
VERSION = "1.0"

BANNER = f"""
┌──────────────────────────────────────┐
│ BRICK-64  C64-DOS {VERSION}                │
│ 64K RAM   DRIVE 8 READY              │
└──────────────────────────────────────┘
"""

HELP_TEXT = """
Available commands:

  DIR                 List directory
  LOAD"NAME",8,1      Load a program
  SAVE"NAME",8        Save current program
  TYPE"NAME.SEQ",8    Display sequential file
  SCRATCH"NAME",8     Delete file
  RENAME"NEW=OLD",8   Rename file
  COPY"NEW=OLD",8     Copy file
  HEADER"DISK",8      Format disk
  STATUS              Drive status
  INFO LIMITS         Show size / memory limits
  HELP                This help
  BASIC               Exit to BASIC
  RESET               Reboot BRICK-64
  EXIT / QUIT         Leave the simulator
"""

LIMITS_TEXT = """
PRG MAX: ~202 BLOCKS
SEQ MAX: 168656 BYTES
REL MAX: 167132 BYTES/DISK
BASIC RAM: $0801-$9FFF
"""


def print_slow(text: str, delay: float = 0.01):
    """Print with a slight typewriter effect."""
    for ch in text:
        sys.stdout.write(ch)
        sys.stdout.flush()
        time.sleep(delay)
    print()


def show_banner():
    print(BANNER)
    print("C64:\\> ", end="")


def cmd_dir():
    print()
    # Disk name entry
    print(f'0 "{DISK_NAME:<16}" 64 2A')
    for name, info in DISK.items():
        if name == "BRICK-64":
            continue
        blocks = info["blocks"]
        ftype = info["type"]
        print(f'{blocks:>2} "{name:<16}" {ftype}  {blocks}')
    print(f"{FREE_BLOCKS} BLOCKS FREE")
    print()


def cmd_load(name: str):
    name = name.upper()
    if name not in DISK or DISK[name]["type"] != "PRG":
        print("?FILE NOT FOUND  ERROR")
        return
    print("LOADING")
    time.sleep(0.4)
    print("READY.")


def cmd_type(name: str):
    name = name.upper()
    if name not in DISK or DISK[name]["type"] != "SEQ":
        print("?FILE NOT FOUND  ERROR")
        return
    content = DISK[name].get("content") or "(empty sequential file)"
    print()
    print(content)
    print()


def cmd_status():
    print(f"0,{DISK_NAME},00,00")
    print(f"{FREE_BLOCKS} BLOCKS FREE.")


def cmd_info_limits():
    print(LIMITS_TEXT)


def cmd_help():
    print(HELP_TEXT)


def parse_quoted(arg: str) -> Optional[str]:
    """Extract the name from LOAD\"NAME\",8,1 style arguments."""
    arg = arg.strip()
    if arg.startswith('"') and '"' in arg[1:]:
        end = arg.find('"', 1)
        return arg[1:end]
    # Also accept unquoted for convenience
    return arg.split(",")[0].strip().strip('"') or None


def process(line: str) -> bool:
    """Process one command line. Return False to exit."""
    line = line.strip()
    if not line:
        return True

    upper = line.upper()

    if upper in ("EXIT", "QUIT", "BYE"):
        print("READY.")
        return False

    if upper == "RESET":
        print("\n*** BRICK-64 REBOOT ***\n")
        time.sleep(0.3)
        show_banner()
        return True

    if upper == "BASIC":
        print("\n***** COMMODORE 64 BASIC V2 *****\n")
        print(" 64K RAM SYSTEM  38911 BASIC BYTES FREE\n")
        print("READY.")
        print("(Returning to C64-DOS shell...)\n")
        return True

    if upper == "DIR" or upper.startswith("DIR "):
        cmd_dir()
        return True

    if upper.startswith("LOAD"):
        name = parse_quoted(line[4:])
        if name:
            cmd_load(name)
        else:
            print("?SYNTAX ERROR")
        return True

    if upper.startswith("TYPE"):
        name = parse_quoted(line[4:])
        if name:
            cmd_type(name)
        else:
            print("?SYNTAX ERROR")
        return True

    if upper == "STATUS":
        cmd_status()
        return True

    if upper in ("INFO LIMITS", "INFO", "LIMITS"):
        cmd_info_limits()
        return True

    if upper == "HELP" or upper == "?":
        cmd_help()
        return True

    if upper.startswith("SAVE") or upper.startswith("SCRATCH") or \
       upper.startswith("RENAME") or upper.startswith("COPY") or \
       upper.startswith("HEADER"):
        print("(Command recognized – simulated only in this demo)")
        print("READY.")
        return True

    print("?SYNTAX ERROR")
    return True


def run_demo():
    """Non-interactive demonstration of the shell."""
    print(BANNER)
    commands = [
        "DIR",
        'LOAD"HELLO.PRG",8,1',
        "STATUS",
        "INFO LIMITS",
        'TYPE"README.SEQ",8',
        "HELP",
    ]
    for cmd in commands:
        print(f"C64:\\> {cmd}")
        process(cmd)
        time.sleep(0.6)
    print("C64:\\> _")
    print("\n(Demo complete. Run without --demo for interactive mode.)")


def main():
    if len(sys.argv) > 1 and sys.argv[1] in ("--demo", "-d"):
        run_demo()
        return

    print(BANNER)
    print("Type HELP for commands, EXIT to quit.\n")

    while True:
        try:
            line = input("C64:\\> ")
        except (EOFError, KeyboardInterrupt):
            print("\nREADY.")
            break
        if not process(line):
            break


if __name__ == "__main__":
    main()
