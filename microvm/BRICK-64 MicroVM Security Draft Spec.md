# BRICK-64 MicroVM: Security Draft Spec

Draft v0.0.1, based on BRICK-OS v0.1.8 (C64-DOS simulator). Prototype: `brickvm.c`.

## 1. What this is

A small **software** virtual machine that keeps the BRICK-64 feel (64 KB RAM, 256-byte blocks, drive 8, DOS-style shell) but adds a real CPU loop so guest programs can actually run, and so every guest action can be checked.

The v0.1.8 `c64dos.c` is a command-line simulator: it prints canned output and has no CPU, no guest memory and no program execution. The MicroVM is therefore a new core. C64-DOS stays on top as the host-side shell that creates, loads, runs and resets VMs.

## 2. Honest scope

- This is a **software sandbox**, not hardware isolation. Safety depends on the interpreter having no bugs. It does not replace KVM, Firecracker or a process sandbox.
- Run the host process itself under OS limits (seccomp, no network namespace, memory and CPU limits) for real defence in depth.
- Nothing here has been fuzzed or audited. The prototype passed its own 29 self-tests, also under AddressSanitizer and UBSan.

## 3. Threat model

**Untrusted:** the guest program image and everything it does.

**Trusted:** the VM runtime and the host shell.

**Goals:** the guest cannot read or write host files, reach the network, hang the host, exhaust host memory, inject terminal escape codes, or modify its own code.

**Out of scope for v0.0.1:** timing side channels, bugs in the host C runtime, multi-tenant scheduling, a malicious host operator.

## 4. Architecture

| Layer | Responsibility |
| --- | --- |
| Host shell (C64-DOS) | Create, load, run, reset VMs; show audit log |
| VM core | State machine: READY, RUN, HALT, FAULT |
| Guest RAM | 64 KB in 256 pages, one permission byte per page |
| Interpreter | Fixed 4-byte instructions, 8 registers of 16 bits |
| Syscall gate | Deny by default; capability bits set at VM creation |
| Virtual drive 8 | In-RAM files, no host filesystem access |
| Console | Sanitised output, size-capped |
| Audit ring | Last 32 loads, syscalls, denials, faults |

## 5. Memory map and rules

- `0x0000-0x07FF`: never mapped (null trap, reserved zero page and stack area).
- Code starts at a page-aligned address of `0x0800` or higher. Code pages are **read and execute only**.
- Data and BSS pages follow, **read and write only**.
- Top `0x1000` bytes are never mapped (guard).
- **W^X** is checked by the loader after mapping, not assumed. A page can never be both writable and executable.
- Every load, store and instruction fetch goes through one function that checks the whole range, every page it touches, and the exact permission.

## 6. Security controls and how each is tested

| Control | Behaviour | Test |
| --- | --- | --- |
| W^X | Write to code page faults | write-to-code test |
| No data execution | Jump into data faults | exec-data test |
| Alignment | Misaligned PC faults | misaligned-jump test |
| Fuel | Hard step limit, fault when spent | infinite-loop test |
| Null and bounds | Address 0 and past RAM fault | null and end-of-RAM tests |
| Register hygiene | Bad register or nonzero pad byte faults | bad-register test |
| Capabilities | Missing cap means fault plus audit entry | console, drive, net denial tests |
| No network | Even with the cap, the call only returns an error | net-with-cap test |
| Console sanitising | Non-printable bytes become `.` | escape-byte test |
| Drive names | `A-Z 0-9 . - _`, max 16, no leading dot | path-traversal test |
| Drive quotas | 16 files, 1 KB each, 4 KB total | quota tests |
| Strict loader | Exact size, aligned, entry inside code, no overlap with guard | six loader tests |
| Zeroising reset | RAM, registers, drive wiped; no stale data | reset and determinism tests |

## 7. Instruction set (prototype)

`HALT`, `LDI`, `LDB`, `STB`, `ADD`, `SUB`, `MOV`, `JMP`, `JNZ`, `SYS`. Instruction format is `[op][ra][imm_lo][imm_hi]`.

## 8. Syscalls

| Number | Name | Capability |
| --- | --- | --- |
| 0 | EXIT | always |
| 1 | PUTC | console |
| 2 | WRITE (max 256 bytes) | console |
| 3 | FWRITE | drive write |
| 4 | FREAD | drive read |
| 5 | NET | network (still returns error only) |

Soft errors (bad name, too big, not found) return `0xFFFF`. Policy violations fault the VM.

## 9. Next steps (proposed)

1. Decide the real guest ISA: keep this simple bytecode, or implement 6502 so real C64 programs run.
2. Hook the VM into the C64-DOS shell (`LOAD`, `RUN`, `INFO`, `AUDIT`, `RESET`).
3. Add snapshots with a hash, and a signed-image option.
4. Fuzz the loader and interpreter (libFuzzer or AFL).
5. Run the host under seccomp with no network.
6. Optional: AV-style alerts built from the audit ring.

## 10. Known limitations

- Prototype only; not fuzzed or independently reviewed.
- Fuel counts instructions, not wall-clock time.
- The host-side `SAVE`, `SCRATCH`, `RENAME`, `COPY` commands in `c64dos.c` are still simulated stubs.
