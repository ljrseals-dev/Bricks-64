#!/usr/bin/env python3
"""
BRICK-64 / C64-DOS Simulator
A playful DOS-style CLI that emulates the feel of a Commodore 64
with a C64-DOS cartridge + C64-NET + USB support.
"""

import sys
import time
import random
from typing import Dict, Optional

# ---------------------------------------------------------------------------
# Simulated devices
# ---------------------------------------------------------------------------

DISK: Dict[str, dict] = {
    "BRICK-64": {"type": "DEL", "blocks": 0},
    "HELLO.PRG": {"type": "PRG", "blocks": 12, "content": None},
    "README.SEQ": {"type": "SEQ", "blocks": 34, "content": (
        "BRICK-64 / C64-DOS\n"
        "==================\n\n"
        "Welcome to the LEGO-style Commodore 64 experience.\n"
        "Type HELP for available commands.\n"
    )},
}

USB_DISK: Dict[str, dict] = {
    "USB-STICK": {"type": "DEL", "blocks": 0},
    "GAMES.PRG": {"type": "PRG", "blocks": 45, "content": None},
    "NOTES.SEQ": {"type": "SEQ", "blocks": 8, "content": (
        "Notes from the future.\n"
        "This file lives on a simulated USB stick (device 10).\n"
    )},
    "PHOTO.KOA": {"type": "PRG", "blocks": 32, "content": None},
}

FREE_BLOCKS = 202
USB_FREE = 3840          # ~1.9 MB in “blocks”
DISK_NAME = "BRICK-64"
USB_NAME = "USB-STICK"
VERSION = "1.1"

# Network state
NET_IP = "192.168.64.64"
NET_GW = "192.168.64.1"
NET_DNS = "8.8.8.8"
NET_UP = True

# Display mode
MODE = "CLASSIC"         # CLASSIC | HIRES | USB
RESOLUTIONS = {
    "CLASSIC": "40x25 text (green phosphor)",
    "HIRES":   "320x200 multicolor",
    "USB":     "800x600 via USB display adapter",
}

BANNER = f"""
┌──────────────────────────────────────┐
│ BRICK-64  C64-DOS {VERSION}                │
│ 64K RAM   DRIVE 8 READY              │
│ NET READY   USB READY                │
└──────────────────────────────────────┘
"""

HELP_TEXT = """
Core commands:
  DIR [8|10]          List directory (8=floppy, 10=USB)
  LOAD"NAME",8,1      Load from floppy
  LOAD"NAME",10,1     Load from USB
  SAVE"NAME",8        Save to floppy
  TYPE"NAME",8|10     Print sequential file
  SCRATCH / RENAME / COPY / HEADER
  STATUS [USB|NET]    Device / network status
  INFO LIMITS         Memory & file limits
  MODE [CLASSIC|HIRES|USB]   Display mode
  HELP                This help
  BASIC               Exit to BASIC
  RESET               Reboot
  EXIT / QUIT         Leave simulator

Network (C64-NET cartridge):
  IFCONFIG            Show IP configuration
  PING <host>         ICMP echo
  NETSTAT             Open connections
  HTTPGET <url>       Simple HTTP fetch (demo)
  NET                 Switch to NET:\\> prompt
"""

LIMITS_TEXT = """
PRG MAX: ~202 BLOCKS
SEQ MAX: 168656 BYTES
REL MAX: 167132 BYTES/DISK
BASIC RAM: $0801-$9FFF
USB CAPACITY: ~1.9 MB (simulated)
"""


def cmd_dir(device: int = 8):
    if device == 10:
        store, name, free = USB_DISK, USB_NAME, USB_FREE
        print("\nDEVICE 10 (USB)")
    else:
        store, name, free = DISK, DISK_NAME, FREE_BLOCKS
        print()
    print(f'0 "{name:<16}" 64 2A')
    for n, info in store.items():
        if n in (DISK_NAME, USB_NAME):
            continue
        print(f'{info["blocks"]:>2} "{n:<16}" {info["type"]}  {info["blocks"]}')
    print(f"{free} BLOCKS FREE\n")


def cmd_load(name: str, device: int = 8):
    name = name.upper()
    store = USB_DISK if device == 10 else DISK
    if name not in store or store[name]["type"] != "PRG":
        print("?FILE NOT FOUND  ERROR")
        return
    print("LOADING")
    time.sleep(0.35)
    print("READY.")


def cmd_type(name: str, device: int = 8):
    name = name.upper()
    store = USB_DISK if device == 10 else DISK
    if name not in store or store[name]["type"] != "SEQ":
        print("?FILE NOT FOUND  ERROR")
        return
    content = store[name].get("content") or "(empty)"
    print()
    print(content)
    print()


def cmd_status(what: str = ""):
    what = what.upper()
    if what == "USB":
        print("USB DEVICE 10")
        print(f"  VOLUME: {USB_NAME}")
        print(f"  FREE:   {USB_FREE} BLOCKS")
        print("  STATE:  READY")
    elif what == "NET":
        print("C64-NET CARTRIDGE")
        print(f"  IP:     {NET_IP}")
        print(f"  GW:     {NET_GW}")
        print(f"  DNS:    {NET_DNS}")
        print(f"  LINK:   {'UP' if NET_UP else 'DOWN'}")
    else:
        print(f"0,{DISK_NAME},00,00")
        print(f"{FREE_BLOCKS} BLOCKS FREE.")
        print(f"MODE: {MODE}  ({RESOLUTIONS[MODE]})")


def cmd_mode(arg: str = ""):
    global MODE
    arg = arg.upper().strip()
    if not arg:
        print(f"CURRENT MODE: {MODE}")
        print(f"  {RESOLUTIONS[MODE]}")
        print("Available: CLASSIC  HIRES  USB")
        return
    if arg in RESOLUTIONS:
        MODE = arg
        print(f"MODE SET TO {MODE}")
        print(f"  {RESOLUTIONS[MODE]}")
        if MODE == "USB":
            print("USB DISPLAY ADAPTER ACTIVE")
    else:
        print("?UNKNOWN MODE  (CLASSIC|HIRES|USB)")


def cmd_ifconfig():
    print()
    print("C64-NET0: flags=UP,BROADCAST")
    print(f"  inet {NET_IP}  netmask 255.255.255.0")
    print(f"  gateway {NET_GW}")
    print(f"  dns {NET_DNS}")
    print("  ether 64:64:64:01:02:03")
    print()


def cmd_ping(host: str):
    if not host:
        print("?SYNTAX ERROR  (PING <host>)")
        return
    print(f"PING {host} ({host}): 56 data bytes")
    for i in range(1, 5):
        time.sleep(0.25)
        ms = random.randint(12, 48)
        print(f"64 bytes from {host}: icmp_seq={i} time={ms} ms")
    print("--- ping statistics ---")
    print("4 packets transmitted, 4 received, 0% packet loss")


def cmd_netstat():
    print()
    print("Active connections")
    print("Proto  Local Address          Foreign Address        State")
    print(f"tcp    {NET_IP}:64            0.0.0.0:*              LISTEN")
    print(f"udp    {NET_IP}:53            {NET_DNS}:53           ESTABLISHED")
    print()


def cmd_httpget(url: str):
    if not url:
        print("?SYNTAX ERROR  (HTTPGET <url>)")
        return
    print(f"GET {url}")
    time.sleep(0.4)
    print("HTTP/1.1 200 OK")
    print("Content-Type: text/plain")
    print()
    print("BRICK-64 says hello from the network.")
    print("(demo response – no real sockets used)")
    print()


def cmd_info_limits():
    print(LIMITS_TEXT)


def cmd_help():
    print(HELP_TEXT)


def parse_quoted(arg: str) -> Optional[str]:
    arg = arg.strip()
    if arg.startswith('"') and '"' in arg[1:]:
        end = arg.find('"', 1)
        return arg[1:end]
    return arg.split(",")[0].strip().strip('"') or None


def parse_device(arg: str, default: int = 8) -> int:
    """Look for ,8 or ,10 in the argument string."""
    if ",10" in arg.replace(" ", ""):
        return 10
    if ",8" in arg.replace(" ", ""):
        return 8
    return default


def process(line: str, prompt: str = "C64") -> tuple[bool, str]:
    """
    Process one command.
    Returns (continue?, new_prompt)
    """
    line = line.strip()
    if not line:
        return True, prompt

    upper = line.upper()
    parts = upper.split(None, 1)
    cmd = parts[0]
    rest = parts[1] if len(parts) > 1 else ""

    if cmd in ("EXIT", "QUIT", "BYE"):
        print("READY.")
        return False, prompt

    if cmd == "RESET":
        print("\n*** BRICK-64 REBOOT ***\n")
        time.sleep(0.3)
        print(BANNER)
        return True, "C64"

    if cmd == "BASIC":
        print("\n***** COMMODORE 64 BASIC V2 *****\n")
        print(" 64K RAM SYSTEM  38911 BASIC BYTES FREE\n")
        print("READY.")
        print("(Returning to C64-DOS shell...)\n")
        return True, "C64"

    if cmd == "NET":
        print("C64-NET SHELL")
        return True, "NET"

    if cmd == "DIR":
        dev = 10 if "10" in rest else 8
        cmd_dir(dev)
        return True, prompt

    if cmd == "LOAD":
        name = parse_quoted(line[4:])
        dev = parse_device(line[4:])
        if name:
            cmd_load(name, dev)
        else:
            print("?SYNTAX ERROR")
        return True, prompt

    if cmd == "TYPE":
        name = parse_quoted(line[4:])
        dev = parse_device(line[4:])
        if name:
            cmd_type(name, dev)
        else:
            print("?SYNTAX ERROR")
        return True, prompt

    if cmd == "STATUS":
        cmd_status(rest)
        return True, prompt

    if cmd == "MODE":
        cmd_mode(rest)
        return True, prompt

    if cmd in ("IFCONFIG", "IP"):
        cmd_ifconfig()
        return True, prompt

    if cmd == "PING":
        cmd_ping(rest.strip())
        return True, prompt

    if cmd == "NETSTAT":
        cmd_netstat()
        return True, prompt

    if cmd == "HTTPGET":
        cmd_httpget(rest.strip())
        return True, prompt

    if cmd in ("INFO", "LIMITS") or upper == "INFO LIMITS":
        cmd_info_limits()
        return True, prompt

    if cmd in ("HELP", "?"):
        cmd_help()
        return True, prompt

    if cmd in ("SAVE", "SCRATCH", "RENAME", "COPY", "HEADER"):
        print("(Command recognized – simulated only)")
        print("READY.")
        return True, prompt

    print("?SYNTAX ERROR")
    return True, prompt


def run_demo():
    print(BANNER)
    commands = [
        "DIR",
        "DIR 10",
        'LOAD"HELLO.PRG",8,1',
        'LOAD"GAMES.PRG",10,1',
        "STATUS",
        "STATUS USB",
        "STATUS NET",
        "MODE",
        "MODE HIRES",
        "MODE USB",
        "IFCONFIG",
        "PING 8.8.8.8",
        "NETSTAT",
        "HTTPGET http://brick64.local/",
        "INFO LIMITS",
        "HELP",
    ]
    prompt = "C64"
    for cmd in commands:
        print(f"{prompt}:\\> {cmd}")
        cont, prompt = process(cmd, prompt)
        time.sleep(0.45)
    print(f"{prompt}:\\> _")
    print("\n(Demo complete. Run without --demo for interactive mode.)")


def main():
    if len(sys.argv) > 1 and sys.argv[1] in ("--demo", "-d"):
        run_demo()
        return

    print(BANNER)
    print("Type HELP for commands, EXIT to quit.\n")
    prompt = "C64"

    while True:
        try:
            line = input(f"{prompt}:\\> ")
        except (EOFError, KeyboardInterrupt):
            print("\nREADY.")
            break
        cont, prompt = process(line, prompt)
        if not cont:
            break


if __name__ == "__main__":
    main()
