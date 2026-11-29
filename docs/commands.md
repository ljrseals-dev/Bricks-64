# C64-DOS Command Reference (v1.1)

C64-DOS provides a DOS-flavored command-line interface for the Commodore 64,
extended with **C64-NET** networking and **USB** device support.

## Prompts

| Prompt    | Description                                      |
|-----------|--------------------------------------------------|
| `C64:\>`  | Default shell prompt                             |
| `NET:\>`  | Network shell (after `NET` command)              |
| `8:\>`    | Disk drive 8 prompt                              |
| `BASIC>`  | Returned to native Commodore BASIC               |

## Core Commands

| Command | Action |
|---------|--------|
| `DIR` / `DIR 10` | List floppy (8) or USB (10) directory |
| `LOAD"NAME",8,1` | Load program from floppy |
| `LOAD"NAME",10,1` | Load program from USB |
| `SAVE"NAME",8` | Save program |
| `TYPE"NAME",8` / `TYPE"NAME",10` | Display sequential file |
| `SCRATCH"NAME",8` | Delete file |
| `RENAME"NEW=OLD",8` | Rename file |
| `COPY"NEW=OLD",8` | Copy file |
| `HEADER"DISK",8` | Format disk |
| `STATUS` | Drive status + current display mode |
| `STATUS USB` | USB device info |
| `STATUS NET` | Network cartridge info |
| `MODE` | Show current display mode |
| `MODE CLASSIC` | 40×25 green phosphor text |
| `MODE HIRES` | 320×200 multicolor |
| `MODE USB` | 800×600 via USB display adapter |
| `INFO LIMITS` | File size / memory limits |
| `HELP` | Command list |
| `BASIC` | Exit to BASIC |
| `RESET` | Reboot BRICK-64 |

## Network Commands (C64-NET)

| Command | Action |
|---------|--------|
| `IFCONFIG` / `IP` | Show IP configuration |
| `PING <host>` | ICMP echo |
| `NETSTAT` | Active connections |
| `HTTPGET <url>` | Simple HTTP fetch (demo) |
| `NET` | Switch to `NET:\>` prompt |

## USB

- Device number **10**
- Simulated volume `USB-STICK` with sample files (`GAMES.PRG`, `NOTES.SEQ`, `PHOTO.KOA`)
- `DIR 10`, `LOAD"…",10,1`, `TYPE"…",10`, `STATUS USB`

## Display Modes

| Mode | Resolution |
|------|------------|
| CLASSIC | 40×25 text (green phosphor) |
| HIRES | 320×200 multicolor |
| USB | 800×600 via USB display adapter |
