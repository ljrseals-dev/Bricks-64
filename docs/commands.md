# C64-DOS Command Reference

C64-DOS provides a DOS-flavored command-line interface for the Commodore 64.

## Prompts

| Prompt    | Description                                      |
|-----------|--------------------------------------------------|
| `C64:\>`  | Default shell prompt                             |
| `8:\>`    | Current device is drive 8                        |
| `BASIC>`  | Returned to native Commodore BASIC               |
| `ERR>`    | Last command produced an error                   |

## Core Commands

### DIR
List the contents of the current disk.

```
C64:\> DIR
```

Example output:
```
0 "BRICK-64        " 64 2A
12 "HELLO.PRG"      PRG  12
34 "README.SEQ"     SEQ  34
202 BLOCKS FREE
```

### LOAD
Load a program into memory.

```
C64:\> LOAD"HELLO.PRG",8,1
LOADING
READY.
```

### SAVE
Save the current program.

```
C64:\> SAVE"MYPROG",8
```

### TYPE
Display the contents of a sequential file.

```
C64:\> TYPE"README.SEQ",8
```

### SCRATCH
Delete a file.

```
C64:\> SCRATCH"OLDFILE",8
```

### RENAME
Rename a file.

```
C64:\> RENAME"NEWNAME=OLDNAME",8
```

### COPY
Copy a file.

```
C64:\> COPY"BACKUP=ORIGINAL",8
```

### HEADER
Format (header) a disk.

```
C64:\> HEADER"MYDISK",8
```

### STATUS
Show drive status and free blocks.

```
C64:\> STATUS
```

### HELP
List available commands.

```
C64:\> HELP
```

### BASIC
Exit the C64-DOS shell and return to stock BASIC.

```
C64:\> BASIC
```

### RESET
Reboot the system.

```
C64:\> RESET
```

### INFO LIMITS
Display C64 DOS and memory limits.

```
C64:\> INFO LIMITS
PRG MAX: ~202 BLOCKS
SEQ MAX: 168656 BYTES
REL MAX: 167132 BYTES/DISK
BASIC RAM: $0801-$9FFF
```

## Notes on File Sizes

- A standard 1541 disk has 683 blocks total; after formatting and directory overhead roughly 664 blocks are usable, with practical free space often reported around 202–664 depending on content.
- PRG files are limited by available RAM and disk space.
- SEQ files can be larger but are constrained by the 1541 filesystem.
- Relative (REL) files have their own size ceilings.

These limits are shown by `INFO LIMITS` for educational and nostalgic accuracy.
