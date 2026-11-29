# BRICK-64 / C64-DOS

**A LEGO-style Commodore 64 with a cartridge that adds a CLI and DOS-style prompts.**

```
┌──────────────────────────────────────┐
│ BRICK-64  C64-DOS 1.0                │
│ 64K RAM   DRIVE 8 READY              │
│                                      │
│ C64:\> DIR                           │
│                                      │
│ 0 "BRICK-64        " 64 2A          │
│ 12 "HELLO.PRG"      PRG  12         │
│ 34 "README.SEQ"     SEQ  34         │
│ 202 BLOCKS FREE                      │
│                                      │
│ C64:\> LOAD"HELLO.PRG",8,1           │
│ LOADING                              │
│ READY.                               │
│ C64:\> _                             │
└──────────────────────────────────────┘
```

## 🧱 Brick Build Concept

**Model:** “BRICK-64” — 1:4-ish breadbin C64

**Palette:**
- Light tan/beige case
- Dark brown trim
- Black keyboard
- Gray keys
- Red LED
- Black monitor bezel

**Build Notes:**
- **Base:** 16×32 dark-gray plate
- **Case:** 1×4 and 1×6 tan bricks, 2×2 slopes for the breadbin wedge, black 1×1 tiles for keys
- **Keyboard:** 4×10 grid of 1×1 printed tiles; function keys in dark gray
- **Cartridge:** black 2×4 brick labeled `C64-DOS` in the rear slot
- **Drive:** tan 1541-style box with black slot and red activity LED
- **Monitor:** black frame with a green-screen tile showing the prompt

See [docs/brick-build.md](docs/brick-build.md) for detailed instructions.

## 💻 C64-DOS Overview

C64-DOS is a cartridge-based shell that gives the Commodore 64 a familiar DOS-style command-line interface while remaining compatible with classic C64 software.

### Prompt Styles

| Prompt     | Meaning                        |
|------------|--------------------------------|
| `C64:\>`   | Main CLI prompt                |
| `8:\>`     | Disk drive 8 prompt            |
| `BASIC>`   | Fallback to stock C64 BASIC    |
| `ERR>`     | Error prompt                   |

### DOS-Style Commands

| Command              | Action                          |
|----------------------|---------------------------------|
| `DIR`                | List directory in blocks        |
| `LOAD"NAME",8,1`     | Load program                    |
| `SAVE"NAME",8`       | Save program                    |
| `TYPE"NAME.SEQ",8`   | Print sequential file           |
| `SCRATCH"NAME",8`    | Delete file                     |
| `RENAME"NEW=OLD",8`  | Rename file                     |
| `COPY"NEW=OLD",8`    | Copy file                       |
| `HEADER"DISK",8`     | Format disk                     |
| `STATUS`             | Drive status                    |
| `HELP`               | Command list                    |
| `BASIC`              | Exit to BASIC                   |
| `RESET`              | Reboot BRICK-64                 |
| `INFO LIMITS`        | Show file size / memory limits  |

### File-Size Notes

```
C64:\> INFO LIMITS
PRG MAX: ~202 BLOCKS
SEQ MAX: 168656 BYTES
REL MAX: 167132 BYTES/DISK
BASIC RAM: $0801-$9FFF
```

## 🚀 Quick Start (Simulator)

### Native binary (Linux & macOS)

The C source builds cleanly on both Linux and macOS (Apple Silicon and Intel).

```bash
make                # builds the binary
./c64dos            # interactive mode
./c64dos --demo     # non-interactive demo
```

**Linux only** – a pre-built x86_64 binary is included:

```bash
chmod +x c64dos
./c64dos
```

**macOS** – just run `make` (uses the system `cc` / clang). No extra dependencies.

### Python (cross-platform)

Works on Linux, macOS, Windows, etc.

```bash
python3 src/c64dos.py
python3 src/c64dos.py --demo
```

## 📁 Repository Structure

```
BRICK-64/
├── README.md              # This file
├── LICENSE                # MIT License
├── Makefile               # Builds native binary (Linux + macOS)
├── c64dos                 # Pre-built Linux binary (x86_64)
├── docs/
│   ├── brick-build.md     # LEGO build guide
│   └── commands.md        # Full command reference
├── src/
│   ├── c64dos.c           # Native C source (Linux + macOS)
│   └── c64dos.py          # Python simulator (any OS)
├── examples/
│   ├── hello.bas          # Sample BASIC program
│   └── readme.seq         # Sample sequential file
└── assets/
    └── (placeholder for screenshots / brick photos)
```

## 🎯 Vision

This project is a playful fusion of physical LEGO modeling and retro computing nostalgia.  
Build the brick C64, plug in the imaginary C64-DOS cartridge, and experience a DOS-flavored shell on a machine that never had one.

Perfect for:
- Desk display models
- Retro computing enthusiasts
- LEGO + vintage tech mashups
- Educational CLI / file-system demos

## License

MIT — see [LICENSE](LICENSE)

---

*“READY.”*
