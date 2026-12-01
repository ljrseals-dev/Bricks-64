/*
 * BRICK-64 MicroVM  (prototype v0.0.3, DRAFT)
 * Security-focused software micro VM built around the BRICK-64 / C64-DOS idea:
 * 64 KB guest RAM, 256-byte pages (= C64-DOS blocks), a virtual drive 8, a console.
 *
 * NOT hardware isolation. This is a software sandbox: the security comes from the
 * interpreter checking everything. See BRICK-64-MicroVM-Spec for the threat model.
 *
 * Build:   cc -std=c11 -O2 -Wall -Wextra -o brickvm brickvm.c
 * Test:    ./brickvm                (runs the built-in self-tests)
 * Run:     ./brickvm run prog.b64v [console,drive_r,drive_w]
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- constants ---------- */
#define MEM_SIZE   65536u
#define PAGE       256u
#define NPAGES     256u
#define CODE_MIN   0x0800u          /* below this: zero page, stack, I/O = never mapped */
#define MAP_MAX    0xF000u          /* top 4 KB never mapped (guard) */
#define NREG       8
#define OUT_MAX    4096u
#define WRITE_MAX  256u
#define AUD_N      32
#define VD_FILES   16
#define VD_NAME    16
#define VD_FILE_MAX 1024u
#define VD_QUOTA   4096u
#define DEFAULT_FUEL 1000000u
#define INFER_PROMPT_MAX 256u
#define INFER_OUT_MAX    256u
#define INFER_MAX_NEW    64u         /* per call; the VM budget caps the total */

enum { P_R = 1, P_W = 2, P_X = 4 };
enum { CAP_CONSOLE = 1, CAP_DRIVE_R = 2, CAP_DRIVE_W = 4, CAP_NET = 8, CAP_INFER = 16 };
enum { S_READY, S_RUN, S_HALT, S_FAULT };
typedef enum { F_NONE, F_ILLEGAL, F_REG, F_MEM_R, F_MEM_W, F_MEM_X, F_ALIGN,
               F_FUEL, F_SYS_DENIED, F_SYS_BAD, F_QUOTA } Fault;
static const char *FAULT_NAME[] = { "NONE", "ILLEGAL-OP", "BAD-REGISTER", "MEM-READ",
    "MEM-WRITE", "MEM-EXEC", "MISALIGNED-PC", "FUEL-EXHAUSTED", "SYSCALL-DENIED",
    "SYSCALL-UNKNOWN", "OUTPUT-QUOTA" };

enum { OP_HALT, OP_LDI, OP_LDB, OP_STB, OP_ADD, OP_SUB, OP_MOV, OP_JMP, OP_JNZ, OP_SYS };
enum { SYS_EXIT, SYS_PUTC, SYS_WRITE, SYS_FWRITE, SYS_FREAD, SYS_NET, SYS_INFER };
enum { A_LOAD, A_SYS, A_DENY, A_FAULT, A_HALT, A_RESET, A_REFUSE, A_INFER };

/* ---------- virtual drive 8: pure RAM, no host filesystem ---------- */
typedef struct { char name[VD_NAME + 1]; uint16_t len; uint8_t data[VD_FILE_MAX]; int used; } VFile;
typedef struct { VFile f[VD_FILES]; uint32_t used; } VDrive;

typedef struct { uint32_t step; uint16_t pc, info; uint8_t kind; } Audit;

/* Host-side inference hook. The guest never sees weights or host pointers: it passes a prompt and gets bytes back.
 * Returns output length (>=0) or <0 on refusal. *used = tokens charged against the VM budget. */
typedef int (*InferFn)(void *ctx, const uint8_t *prompt, uint32_t plen, uint8_t *out, uint32_t ocap,
                       uint32_t max_new, uint32_t budget, uint32_t *used);

typedef struct {
    uint8_t  mem[MEM_SIZE];
    uint8_t  perm[NPAGES];
    uint16_t r[NREG], pc, exit_code, data_base;
    uint32_t code_start, code_end;   /* loaded code image bounds: the only executable bytes */
    uint8_t  caps, state;
    Fault    fault;
    uint32_t fuel, steps;
    char     out[OUT_MAX + 1];
    uint32_t outlen;
    int      echo;
    Audit    aud[AUD_N];
    uint64_t aud_n;                  /* 64-bit sequence; ring keeps the last AUD_N events */
    VDrive   vd;
    InferFn  infer;                  /* NULL = no model attached */
    void    *infer_ctx;
    uint32_t infer_budget;           /* tokens this VM may still spend on inference */
} VM;

/* ---------- helpers ---------- */
static void secure_zero(void *p, size_t n) {          /* not optimised away */
    volatile uint8_t *q = (volatile uint8_t *)p;
    while (n--) *q++ = 0;
}

static void audit(VM *v, uint8_t kind, uint16_t info) {
    Audit *a = &v->aud[v->aud_n++ % AUD_N];
    a->step = v->steps; a->pc = v->pc; a->kind = kind; a->info = info;
}

static void vm_fault(VM *v, Fault f, uint16_t info) {
    v->state = S_FAULT; v->fault = f; audit(v, A_FAULT, info);
}

/* one check for every guest memory access: whole range, every page, exact permission */
static int chk(const VM *v, uint32_t a, uint32_t len, uint8_t perm) {
    if (len == 0) return 1;
    uint32_t end = a + len - 1;
    if (end > 0xFFFFu) return 0;
    for (uint32_t p = a >> 8; p <= (end >> 8); p++)
        if ((v->perm[p] & perm) != perm) return 0;
    return 1;
}

/* ---------- virtual drive ---------- */
static int name_ok(const char *n) {
    size_t l = strlen(n);
    if (l == 0 || l > VD_NAME || n[0] == '.') return 0;
    for (size_t i = 0; i < l; i++) {
        char c = n[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_'))
            return 0;
    }
    return 1;
}
static VFile *vd_find(VDrive *d, const char *n) {
    for (int i = 0; i < VD_FILES; i++)
        if (d->f[i].used && strcmp(d->f[i].name, n) == 0) return &d->f[i];
    return NULL;
}
static int vd_write(VDrive *d, const char *n, const uint8_t *data, uint32_t len) {
    if (!name_ok(n) || len > VD_FILE_MAX) return -1;
    VFile *f = vd_find(d, n);
    uint32_t old = f ? f->len : 0;
    if (d->used - old + len > VD_QUOTA) return -1;
    if (!f) {
        for (int i = 0; i < VD_FILES; i++) if (!d->f[i].used) { f = &d->f[i]; break; }
        if (!f) return -1;
        memset(f, 0, sizeof *f);
        strcpy(f->name, n); f->used = 1;
    }
    memcpy(f->data, data, len);
    f->len = (uint16_t)len;
    d->used = d->used - old + len;
    return 0;
}

/* ---------- lifecycle ---------- */
static void vm_reset(VM *v, int wipe_drive) {
    secure_zero(v->mem, sizeof v->mem);
    secure_zero(v->perm, sizeof v->perm);
    secure_zero(v->r, sizeof v->r);
    v->pc = 0; v->exit_code = 0; v->data_base = 0; v->code_start = v->code_end = 0;
    v->state = S_READY; v->fault = F_NONE; v->steps = 0;
    secure_zero(v->out, sizeof v->out); v->outlen = 0;
    if (wipe_drive) secure_zero(&v->vd, sizeof v->vd);
    audit(v, A_RESET, wipe_drive);
}
static void vm_init(VM *v, uint8_t caps, uint32_t fuel) {
    secure_zero(v, sizeof *v);
    v->caps = caps; v->fuel = fuel; v->state = S_READY;
}

/* Image: "B64V" load16 code_len16 data_len16 bss_len16 entry16 | code | data  (little endian) */
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t round_page(uint32_t n) { return (n + PAGE - 1) & ~(PAGE - 1); }

static int load_impl(VM *v, const uint8_t *img, size_t n, int keep_drive) {
    if (n < 14 || memcmp(img, "B64V", 4) != 0) return -1;
    uint32_t load = le16(img + 4), clen = le16(img + 6), dlen = le16(img + 8);
    uint32_t bss = le16(img + 10), entry = le16(img + 12);
    if (n != 14u + clen + dlen) return -2;                       /* exact size, no trailing bytes */
    if (load % PAGE || load < CODE_MIN) return -3;               /* page aligned, above reserved area */
    if (clen == 0 || clen % 4) return -4;
    if (entry < load || entry >= load + clen || entry % 4) return -5;
    uint32_t dbase = load + round_page(clen);
    uint32_t dtot = dlen + bss;
    uint32_t end = dbase + round_page(dtot);
    if (end > MAP_MAX) return -6;
    vm_reset(v, !keep_drive);                                    /* new guest => drive wiped unless caller keeps it */
    memcpy(v->mem + load, img + 14, clen);
    memcpy(v->mem + dbase, img + 14 + clen, dlen);
    for (uint32_t p = load >> 8; p < (load + round_page(clen)) >> 8; p++) v->perm[p] = P_R | P_X;
    for (uint32_t p = dbase >> 8; p < end >> 8; p++) v->perm[p] = P_R | P_W;
    for (int p = 0; p < (int)NPAGES; p++)                        /* W^X invariant, checked not assumed */
        if ((v->perm[p] & P_W) && (v->perm[p] & P_X)) { vm_reset(v, 1); return -7; }
    v->pc = (uint16_t)entry; v->data_base = (uint16_t)dbase;
    v->code_start = load; v->code_end = load + clen;             /* exact image bounds, not page bounds */
    audit(v, A_LOAD, (uint16_t)entry);
    return 0;
}
/* keep_drive=1 only when the SAME guest is reloaded; a different guest must get keep_drive=0 */
static int vm_load(VM *v, const uint8_t *img, size_t n, int keep_drive) {
    int rc = load_impl(v, img, n, keep_drive);
    if (rc) audit(v, A_REFUSE, (uint16_t)(-rc));
    return rc;
}

/* ---------- console (sanitised: no escape sequences reach the host terminal) ---------- */
static void emit_out(VM *v, uint8_t c) {
    if (v->outlen >= OUT_MAX) { vm_fault(v, F_QUOTA, 0); return; }
    char o = (c == '\n' || (c >= 0x20 && c <= 0x7E)) ? (char)c : '.';
    v->out[v->outlen++] = o;
    if (v->echo) putchar(o);
}

/* ---------- syscalls: deny by default, capability bits granted at VM creation ---------- */
static void deny(VM *v, uint16_t n) { audit(v, A_DENY, n); vm_fault(v, F_SYS_DENIED, n); }

/* returns 0 ok, -1 bad name (soft error), -2 fault raised */
static int read_name(VM *v, uint32_t addr, char out[VD_NAME + 1]) {
    for (uint32_t i = 0; i <= VD_NAME; i++) {
        if (!chk(v, addr + i, 1, P_R)) { vm_fault(v, F_MEM_R, (uint16_t)(addr + i)); return -2; }
        out[i] = (char)v->mem[addr + i];
        if (out[i] == 0) return 0;
    }
    return -1;
}

static void do_sys(VM *v, uint16_t n) {
    audit(v, A_SYS, n);
    char name[VD_NAME + 1];
    uint16_t r0 = v->r[0], r1 = v->r[1], r2 = v->r[2];
    switch (n) {
    case SYS_EXIT: v->exit_code = r0; v->state = S_HALT; audit(v, A_HALT, r0); break;
    case SYS_PUTC:
        if (!(v->caps & CAP_CONSOLE)) { deny(v, n); break; }
        emit_out(v, (uint8_t)r0); break;
    case SYS_WRITE:
        if (!(v->caps & CAP_CONSOLE)) { deny(v, n); break; }
        if (r1 > WRITE_MAX) { v->r[0] = 0xFFFF; break; }
        if (!chk(v, r0, r1, P_R)) { vm_fault(v, F_MEM_R, r0); break; }
        if (v->outlen + r1 > OUT_MAX) { vm_fault(v, F_QUOTA, r1); break; }   /* all-or-nothing, r0 untouched */
        for (uint32_t i = 0; i < r1 && v->state == S_RUN; i++) emit_out(v, v->mem[r0 + i]);
        v->r[0] = r1; break;
    case SYS_FWRITE: {
        if (!(v->caps & CAP_DRIVE_W)) { deny(v, n); break; }
        int rc = read_name(v, r0, name);
        if (rc == -2) break;
        if (rc == -1 || r2 > VD_FILE_MAX) { v->r[0] = 0xFFFF; break; }
        if (!chk(v, r1, r2, P_R)) { vm_fault(v, F_MEM_R, r1); break; }
        v->r[0] = (uint16_t)(vd_write(&v->vd, name, v->mem + r1, r2) == 0 ? 0 : 0xFFFF);
        break; }
    case SYS_FREAD: {
        if (!(v->caps & CAP_DRIVE_R)) { deny(v, n); break; }
        int rc = read_name(v, r0, name);
        if (rc == -2) break;
        VFile *f = (rc == 0) ? vd_find(&v->vd, name) : NULL;
        if (!f || f->len > r2) { v->r[0] = 0xFFFF; break; }
        if (!chk(v, r1, f->len, P_W)) { vm_fault(v, F_MEM_W, r1); break; }
        memcpy(v->mem + r1, f->data, f->len);
        v->r[0] = f->len; break; }
    case SYS_INFER: {                   /* r0=prompt ptr r1=prompt len r2=out ptr r3=out cap -> r0=out len or 0xFFFF */
        if (!(v->caps & CAP_INFER)) { deny(v, n); break; }
        uint16_t r3 = v->r[3];
        if (!v->infer || r1 == 0 || r1 > INFER_PROMPT_MAX || r3 == 0 || r3 > INFER_OUT_MAX || v->infer_budget == 0) {
            v->r[0] = 0xFFFF; break; }
        if (!chk(v, r0, r1, P_R)) { vm_fault(v, F_MEM_R, r0); break; }
        if (!chk(v, r2, r3, P_W)) { vm_fault(v, F_MEM_W, r2); break; }
        uint8_t tmp[INFER_OUT_MAX]; uint32_t used = 0;
        int got = v->infer(v->infer_ctx, v->mem + r0, r1, tmp, r3, INFER_MAX_NEW, v->infer_budget, &used);
        if (used > v->infer_budget) used = v->infer_budget;
        v->infer_budget -= used;
        audit(v, A_INFER, (uint16_t)(used > 0xFFFF ? 0xFFFF : used));
        if (got < 0 || (uint32_t)got > r3) { v->r[0] = 0xFFFF; break; }
        memcpy(v->mem + r2, tmp, (size_t)got);
        v->r[0] = (uint16_t)got; break; }
    case SYS_NET:                       /* no network in this build: even with the cap it only errors */
        if (!(v->caps & CAP_NET)) { deny(v, n); break; }
        v->r[0] = 0xFFFF; break;
    default: vm_fault(v, F_SYS_BAD, n);
    }
}

/* ---------- the interpreter: fixed 4-byte instructions [op][ra][imm_lo][imm_hi] ---------- */
static Fault vm_run(VM *v) {
    if (v->state != S_READY) return v->fault;
    v->state = S_RUN;
    while (v->state == S_RUN) {
        if (v->steps >= v->fuel) { vm_fault(v, F_FUEL, 0); break; }
        if (v->pc & 3) { vm_fault(v, F_ALIGN, v->pc); break; }
        if (v->pc < v->code_start || (uint32_t)v->pc + 4u > v->code_end ||
            !chk(v, v->pc, 4, P_X)) { vm_fault(v, F_MEM_X, v->pc); break; }
        const uint8_t *i = &v->mem[v->pc];
        uint8_t op = i[0], a = i[1], b = i[2];
        uint16_t imm = le16(i + 2), next = (uint16_t)(v->pc + 4);
        v->steps++;
        int two = (op == OP_LDB || op == OP_STB || op == OP_ADD || op == OP_SUB || op == OP_MOV);
        if (two && (a >= NREG || b >= NREG || i[3] != 0)) { vm_fault(v, F_REG, v->pc); break; }
        if ((op == OP_LDI || op == OP_JNZ) && a >= NREG) { vm_fault(v, F_REG, v->pc); break; }
        /* reserved fields must be zero: HALT uses none, JMP and SYS use only imm */
        if ((op == OP_HALT && (a || imm)) || ((op == OP_JMP || op == OP_SYS) && a)) {
            vm_fault(v, F_ILLEGAL, v->pc); break; }
        switch (op) {
        case OP_HALT: v->state = S_HALT; audit(v, A_HALT, 0); break;
        case OP_LDI: v->r[a] = imm; break;
        case OP_MOV: v->r[a] = v->r[b]; break;
        case OP_ADD: v->r[a] = (uint16_t)(v->r[a] + v->r[b]); break;
        case OP_SUB: v->r[a] = (uint16_t)(v->r[a] - v->r[b]); break;
        case OP_LDB:
            if (!chk(v, v->r[b], 1, P_R)) { vm_fault(v, F_MEM_R, v->r[b]); break; }
            v->r[a] = v->mem[v->r[b]]; break;
        case OP_STB:
            if (!chk(v, v->r[a], 1, P_W)) { vm_fault(v, F_MEM_W, v->r[a]); break; }
            v->mem[v->r[a]] = (uint8_t)v->r[b]; break;
        case OP_JMP: next = imm; break;
        case OP_JNZ: if (v->r[a]) next = imm; break;
        case OP_SYS: do_sys(v, imm); break;
        default: vm_fault(v, F_ILLEGAL, op);
        }
        if (v->state == S_RUN) v->pc = next;
    }
    return v->fault;
}

static void audit_dump(const VM *v) {
    static const char *K[] = { "LOAD", "SYS", "DENY", "FAULT", "HALT", "RESET", "REFUSE", "INFER" };
    uint64_t n = v->aud_n < AUD_N ? v->aud_n : AUD_N, s = v->aud_n - n;
    for (uint64_t i = 0; i < n; i++) {
        const Audit *a = &v->aud[(s + i) % AUD_N];
        printf("  [%llu] step=%u pc=%04X %-6s info=%04X\n", (unsigned long long)(s + i), a->step, a->pc, K[a->kind], a->info);
    }
}

/* ======================================================================
 * Self-tests: every security property has a test that tries to break it.
 * ====================================================================== */
static int parse_caps(const char *s, uint8_t *out);
static VM V;                                   /* static: VM is ~85 KB */
static int pass_n, fail_n;

static void I(uint8_t *c, int *n, uint8_t op, uint8_t a, uint16_t imm) {
    c[(*n)++] = op; c[(*n)++] = a; c[(*n)++] = imm & 255; c[(*n)++] = imm >> 8;
}
static int build(uint8_t *o, uint16_t load, const uint8_t *code, int clen, const uint8_t *data,
                 int dlen, uint16_t bss, uint16_t entry) {
    memcpy(o, "B64V", 4);
    o[4] = load & 255; o[5] = load >> 8; o[6] = clen & 255; o[7] = clen >> 8;
    o[8] = dlen & 255; o[9] = dlen >> 8; o[10] = bss & 255; o[11] = bss >> 8;
    o[12] = entry & 255; o[13] = entry >> 8;
    memcpy(o + 14, code, clen); if (dlen) memcpy(o + 14 + clen, data, dlen);
    return 14 + clen + dlen;
}
static void ok(const char *name, int cond) {
    printf("  %-4s %s\n", cond ? "PASS" : "FAIL", name);
    if (cond) pass_n++; else fail_n++;
}
/* load at 0x0800, run, return the fault */
static Fault go(uint8_t caps, uint32_t fuel, const uint8_t *code, int clen,
                const uint8_t *data, int dlen, uint16_t bss) {
    uint8_t img[1024];
    int n = build(img, 0x0800, code, clen, data, dlen, bss, 0x0800);
    vm_init(&V, caps, fuel);
    if (vm_load(&V, img, (size_t)n, 0) != 0) return (Fault)99;
    return vm_run(&V);
}
#define DB 0x0900u                             /* data base when code <= 256 bytes at 0x0800 */

static int selftest(void) {
    uint8_t c[256]; int n;
    printf("BRICK-64 MicroVM self-test\n");

    n = 0; I(c, &n, OP_LDI, 0, DB); I(c, &n, OP_LDI, 1, 5); I(c, &n, OP_SYS, 0, SYS_WRITE); I(c, &n, OP_SYS, 0, SYS_EXIT);
    ok("hello runs, prints, exits 5", go(CAP_CONSOLE, 1000, c, n, (const uint8_t *)"HELLO", 5, 0) == F_NONE
       && strcmp(V.out, "HELLO") == 0 && V.exit_code == 5 && V.state == S_HALT);
    uint32_t steps1 = V.steps; char out1[16]; strcpy(out1, V.out);
    go(CAP_CONSOLE, 1000, c, n, (const uint8_t *)"HELLO", 5, 0);
    ok("deterministic: same steps and output on re-run", V.steps == steps1 && strcmp(V.out, out1) == 0);
    vm_reset(&V, 1);
    int zero = 1; for (uint32_t i = 0; i < MEM_SIZE; i++) if (V.mem[i]) zero = 0;
    ok("reset zeroises RAM, registers, drive", zero && V.r[0] == 0 && V.vd.used == 0);

    n = 0; I(c, &n, OP_LDI, 0, 0x0800); I(c, &n, OP_LDI, 1, 1); I(c, &n, OP_STB, 0, 1);
    ok("write to code page -> MEM-WRITE fault (code is read-only)", go(0, 1000, c, n, 0, 0, 0) == F_MEM_W);

    n = 0; I(c, &n, OP_JMP, 0, DB);
    ok("jump into data page -> MEM-EXEC fault (data is never executable)", go(0, 1000, c, n, (const uint8_t *)"X", 1, 0) == F_MEM_X);

    n = 0; I(c, &n, OP_JMP, 0, 0x0802);
    ok("misaligned jump -> MISALIGNED-PC fault", go(0, 1000, c, n, 0, 0, 0) == F_ALIGN);

    n = 0; I(c, &n, OP_JMP, 0, 0x0800);
    ok("infinite loop -> FUEL-EXHAUSTED fault (no host hang)", go(0, 1000, c, n, 0, 0, 0) == F_FUEL && V.steps == 1000);

    n = 0; I(c, &n, OP_LDI, 0, 0); I(c, &n, OP_LDB, 1, 0);
    ok("read address 0 -> MEM-READ fault (null trap)", go(0, 1000, c, n, 0, 0, 0) == F_MEM_R);

    n = 0; I(c, &n, OP_LDI, 0, 0xFFFF); I(c, &n, OP_LDB, 1, 0);
    ok("read past end of RAM -> MEM-READ fault", go(0, 1000, c, n, 0, 0, 0) == F_MEM_R);

    n = 0; I(c, &n, OP_SYS, 0, SYS_NET);
    ok("network syscall without capability -> SYSCALL-DENIED", go(CAP_CONSOLE, 1000, c, n, 0, 0, 0) == F_SYS_DENIED);
    ok("  ...and the denial is in the audit log", V.aud[(V.aud_n - 2) % AUD_N].kind == A_DENY);

    n = 0; I(c, &n, OP_SYS, 0, SYS_NET); I(c, &n, OP_HALT, 0, 0);
    ok("network syscall even WITH capability only returns an error code",
       go(CAP_NET, 1000, c, n, 0, 0, 0) == F_NONE && V.r[0] == 0xFFFF);

    n = 0; I(c, &n, OP_SYS, 0, SYS_PUTC);
    ok("console without capability -> SYSCALL-DENIED", go(0, 1000, c, n, 0, 0, 0) == F_SYS_DENIED);

    n = 0; I(c, &n, OP_SYS, 0, 77);
    ok("unknown syscall -> SYSCALL-UNKNOWN", go(CAP_CONSOLE, 1000, c, n, 0, 0, 0) == F_SYS_BAD);

    n = 0; I(c, &n, OP_ADD, 9, 0);
    ok("bad register number -> BAD-REGISTER fault", go(0, 1000, c, n, 0, 0, 0) == F_REG);

    n = 0; I(c, &n, 0xFF, 0, 0);
    ok("illegal opcode -> ILLEGAL-OP fault", go(0, 1000, c, n, 0, 0, 0) == F_ILLEGAL);

    n = 0; I(c, &n, OP_LDI, 0, DB); I(c, &n, OP_LDI, 1, 6); I(c, &n, OP_SYS, 0, SYS_WRITE); I(c, &n, OP_HALT, 0, 0);
    go(CAP_CONSOLE, 1000, c, n, (const uint8_t *)"A\x1b[2JB", 6, 0);
    ok("terminal escape byte is neutralised in console output", strcmp(V.out, "A.[2JB") == 0);

    /* drive: name at DB, payload at DB+16, scratch (bss) at DB+32 */
    uint8_t d[32]; memset(d, 0, sizeof d);
    memcpy(d, "../ETC/PASSWD", 13); memcpy(d + 16, "X", 1);
    n = 0; I(c, &n, OP_LDI, 0, DB); I(c, &n, OP_LDI, 1, DB + 16); I(c, &n, OP_LDI, 2, 1);
    I(c, &n, OP_SYS, 0, SYS_FWRITE); I(c, &n, OP_HALT, 0, 0);
    ok("path-traversal file name rejected, nothing stored",
       go(CAP_DRIVE_W, 1000, c, n, d, 32, 32) == F_NONE && V.r[0] == 0xFFFF && V.vd.used == 0);

    memset(d, 0, sizeof d); memcpy(d, "NOTE.SEQ", 8); memcpy(d + 16, "HI", 2);
    n = 0; I(c, &n, OP_LDI, 0, DB); I(c, &n, OP_LDI, 1, DB + 16); I(c, &n, OP_LDI, 2, 2);
    I(c, &n, OP_SYS, 0, SYS_FWRITE);
    I(c, &n, OP_LDI, 0, DB); I(c, &n, OP_LDI, 1, DB + 32); I(c, &n, OP_LDI, 2, 16);
    I(c, &n, OP_SYS, 0, SYS_FREAD); I(c, &n, OP_HALT, 0, 0);
    ok("virtual drive write/read round-trip", go(CAP_DRIVE_R | CAP_DRIVE_W, 1000, c, n, d, 32, 32) == F_NONE
       && V.r[0] == 2 && memcmp(V.mem + DB + 32, "HI", 2) == 0);

    ok("drive write without capability -> SYSCALL-DENIED", go(CAP_DRIVE_R, 1000, c, n, d, 32, 32) == F_SYS_DENIED);

    {   /* quotas, driven directly */
        VDrive *vd = &V.vd; secure_zero(vd, sizeof *vd);
        uint8_t big[VD_FILE_MAX]; memset(big, 7, sizeof big);
        int good = 1; char nm[16];
        for (int k = 0; k < 4; k++) { snprintf(nm, sizeof nm, "F%d", k); good &= (vd_write(vd, nm, big, 1024) == 0); }
        ok("drive: 4 x 1 KB files fill the 4 KB quota", good);
        ok("drive: 5th file refused (quota)", vd_write(vd, "F9", big, 1) == -1);
        ok("drive: oversize file refused", vd_write(vd, "F0", big, 1025) == -1);
    }

    {   /* loader */
        uint8_t img[1024]; int m;
        n = 0; I(c, &n, OP_HALT, 0, 0);
        vm_init(&V, 0, 100);
        m = build(img, 0x0801, c, n, 0, 0, 0, 0x0801);
        ok("loader rejects unaligned load address", vm_load(&V, img, (size_t)m, 0) == -3);
        m = build(img, 0x0400, c, n, 0, 0, 0, 0x0400);
        ok("loader rejects load inside reserved low memory", vm_load(&V, img, (size_t)m, 0) == -3);
        m = build(img, 0x0800, c, n, 0, 0, 0, 0x0900);
        ok("loader rejects entry point outside code", vm_load(&V, img, (size_t)m, 0) == -5);
        m = build(img, 0x0800, c, n, 0, 0, 0xF000, 0x0800);
        ok("loader rejects image that would map the top guard area", vm_load(&V, img, (size_t)m, 0) == -6);
        m = build(img, 0x0800, c, n, 0, 0, 0, 0x0800);
        ok("loader rejects trailing bytes", vm_load(&V, img, (size_t)m + 1, 0) == -2);
        ok("loader rejects bad magic", (img[0] = 'X', vm_load(&V, img, (size_t)m, 0) == -1));
    }

    /* ---- v0.0.2: findings from the independent review ---- */
    n = 0; I(c, &n, OP_JMP, 0, 0x0804);
    ok("jump into zero padding after the code image -> MEM-EXEC (was silently HALT)", go(0, 1000, c, n, 0, 0, 0) == F_MEM_X);
    n = 0; I(c, &n, OP_HALT, 1, 0);
    ok("HALT with nonzero reserved register field -> ILLEGAL-OP", go(0, 1000, c, n, 0, 0, 0) == F_ILLEGAL);
    n = 0; I(c, &n, OP_HALT, 0, 5);
    ok("HALT with nonzero immediate -> ILLEGAL-OP", go(0, 1000, c, n, 0, 0, 0) == F_ILLEGAL);
    n = 0; I(c, &n, OP_JMP, 2, 0x0800);
    ok("JMP with nonzero register field -> ILLEGAL-OP", go(0, 1000, c, n, 0, 0, 0) == F_ILLEGAL);
    n = 0; I(c, &n, OP_SYS, 3, SYS_EXIT);
    ok("SYS with nonzero register field -> ILLEGAL-OP", go(0, 1000, c, n, 0, 0, 0) == F_ILLEGAL);
    {
        uint8_t img[256]; int m; uint8_t k;
        n = 0; I(c, &n, OP_HALT, 0, 0);
        m = build(img, 0x0800, c, n, 0, 0, 0, 0x0800);
        vm_init(&V, CAP_DRIVE_W, 100); vd_write(&V.vd, "KEEP", (const uint8_t *)"Z", 1);
        ok("same guest reload with keep_drive=1 keeps files", vm_load(&V, img, (size_t)m, 1) == 0 && V.vd.used == 1);
        ok("new guest load (keep_drive=0) wipes the drive", vm_load(&V, img, (size_t)m, 0) == 0 && V.vd.used == 0);
        ok("loader rejects truncated header", vm_load(&V, img, 10, 0) == -1);
        ok("loader rejects truncated payload", vm_load(&V, img, (size_t)m - 1, 0) == -2);
        ok("refused load is recorded in the audit log", V.aud[(V.aud_n - 1) % AUD_N].kind == A_REFUSE);
        ok("capability list: exact tokens accepted", parse_caps("console,drive_r", &k) == 0 && k == (CAP_CONSOLE | CAP_DRIVE_R));
        ok("capability list: 'notconsole' refused", parse_caps("notconsole", &k) != 0);
        ok("capability list: empty token, 'net' and wrong case refused",
           parse_caps("console,,drive_r", &k) != 0 && parse_caps("net", &k) != 0 && parse_caps("CONSOLE", &k) != 0);
        /* console write that would cross the output quota is all-or-nothing */
        n = 0; I(c, &n, OP_LDI, 0, DB); I(c, &n, OP_LDI, 1, 5); I(c, &n, OP_SYS, 0, SYS_WRITE); I(c, &n, OP_HALT, 0, 0);
        m = build(img, 0x0800, c, n, (const uint8_t *)"HELLO", 5, 0, 0x0800);
        vm_init(&V, CAP_CONSOLE, 100); vm_load(&V, img, (size_t)m, 0);
        V.outlen = OUT_MAX - 2;
        ok("console write crossing the quota emits nothing and faults",
           vm_run(&V) == F_QUOTA && V.outlen == OUT_MAX - 2 && V.r[0] == DB);
        ok("audit sequence counter is 64-bit", sizeof V.aud_n == 8);
    }

    printf("\n%d passed, %d failed\n", pass_n, fail_n);
    return fail_n ? 1 : 0;
}

/* ---------- CLI ---------- */
/* exact comma-separated tokens only; anything unknown (or empty) is refused. "net" is not grantable from the CLI. */
static int parse_caps(const char *s, uint8_t *out) {
    uint8_t c = 0; char tok[16]; size_t i = 0;
    for (;;) {
        char ch = *s++;
        if (ch == ',' || ch == 0) {
            tok[i] = 0;
            if (strcmp(tok, "console") == 0) c |= CAP_CONSOLE;
            else if (strcmp(tok, "drive_r") == 0) c |= CAP_DRIVE_R;
            else if (strcmp(tok, "drive_w") == 0) c |= CAP_DRIVE_W;
            else if (strcmp(tok, "infer") == 0) c |= CAP_INFER;
            else return -1;
            if (ch == 0) break;
            i = 0;
        } else {
            if (i >= sizeof tok - 1) return -1;
            tok[i++] = ch;
        }
    }
    *out = c; return 0;
}
#ifndef BRICKVM_LIB
int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "run") == 0) {
        uint8_t caps = 0;
        if (argc >= 4 && parse_caps(argv[3], &caps) != 0) {
            fprintf(stderr, "bad capability list (use console,drive_r,drive_w,infer)\n"); return 2; }
        FILE *f = fopen(argv[2], "rb");
        if (!f) { perror("open"); return 2; }
        static uint8_t img[MEM_SIZE + 16];
        size_t n = fread(img, 1, sizeof img, f);
        int bad = ferror(f) || fgetc(f) != EOF;            /* read error, or file larger than the buffer */
        fclose(f);
        if (bad) { fprintf(stderr, "image unreadable or too large\n"); return 2; }
        vm_init(&V, caps, DEFAULT_FUEL); V.echo = 1;
        int rc = vm_load(&V, img, n, 0);
        if (rc) { fprintf(stderr, "load refused (%d)\n", rc); return 3; }
        Fault fl = vm_run(&V);
        printf("\nSTATE=%s FAULT=%s STEPS=%u EXIT=%u\n", V.state == S_HALT ? "HALT" : "FAULT",
               FAULT_NAME[fl], V.steps, V.exit_code);
        if (fl) audit_dump(&V);
        return fl ? 1 : 0;
    }
    return selftest();
}
#endif /* BRICKVM_LIB */
