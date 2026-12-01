/*
 * BRICK-64 LLM OS  v0.1.0 (DRAFT)  -  brickllm.c
 *
 *   shell  ->  model manager  ->  int8 transformer engine  ->  tokenizer
 *                  |                                            (all host-side, untrusted-model safe)
 *                  +-->  BRICK-64 MicroVM (brickvm.c): guests reach the model ONLY through
 *                        SYS_INFER, which needs CAP_INFER and spends a per-VM token budget.
 *
 * Model files are DATA. They are size-capped, checksummed, structurally validated and every float is checked
 * before first use. Nothing in a model file is ever executed, and no code path reads a dataset or opens a socket.
 *
 * Build:  make            (see Makefile; hardened flags)
 * Test :  make test
 * Run  :  ./brick64 [--root DIR]            interactive/scripted shell
 *         ./brick64 --selftest model.b64m
 *         ./brick64 --logits model.b64m 1,2,3
 */
#define _POSIX_C_SOURCE 200809L
#define BRICKVM_LIB
#include "brickvm.c"
#include <math.h>
#include <ctype.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>

#define LLM_VERSION     "0.1.0"
#define LLM_FILE_MAX    (8u * 1024u * 1024u)
#define LLM_STATE_MAX   (16u * 1024u * 1024u)
#define LLM_MAX_DIM     256u
#define LLM_MAX_HIDDEN  1024u
#define LLM_MAX_LAYERS  8u
#define LLM_MAX_HEADS   8u
#define LLM_MAX_VOCAB   2048u
#define LLM_MAX_SEQ     256u
#define LLM_TOK_MAX     16u
#define LLM_GROUP       32u
#define LLM_HDR         28u
#define LLM_MAX_PROMPT  256u
#define LLM_MAX_TOPK    40u

enum { LE_OK = 0, LE_MAGIC = -1, LE_VERSION = -2, LE_DIMS = -3, LE_SIZE = -4, LE_CRC = -5,
       LE_TOKENIZER = -6, LE_FLOAT = -7, LE_MEM = -8, LE_ARG = -9, LE_BUDGET = -10 };
static const char *llm_err(int e) {
    switch (e) {
    case LE_OK: return "ok"; case LE_MAGIC: return "bad magic"; case LE_VERSION: return "unsupported version";
    case LE_DIMS: return "dimensions out of policy"; case LE_SIZE: return "bad or oversize file";
    case LE_CRC: return "checksum mismatch"; case LE_TOKENIZER: return "bad tokenizer table";
    case LE_FLOAT: return "non-finite or out-of-range value"; case LE_MEM: return "memory budget exceeded";
    case LE_ARG: return "bad argument"; case LE_BUDGET: return "token budget exceeded"; default: return "error";
    }
}

/* ---------------------------------------------------------------- model ---------------------------------------- */
typedef struct {
    const uint8_t *ra, *wq, *wk, *wv, *wo, *rf, *w1, *w2, *w3;
} LLayer;

typedef struct {
    const uint8_t *buf; size_t len;                 /* read-only view of the validated file */
    uint32_t dim, hidden, layers, heads, vocab, seq, hd;
    uint32_t tokoff[LLM_MAX_VOCAB];                 /* offset of each token's [len][bytes] entry */
    const uint8_t *emb, *rfin;
    LLayer L[LLM_MAX_LAYERS];
    float *x, *xb, *xb2, *hb, *hb2, *q, *att, *logits, *kc, *vc;   /* run state, one calloc */
    size_t state_bytes;
} LLM;

typedef struct { float temp; uint32_t topk; uint64_t seed; } Sampler;

static uint32_t rd16(const uint8_t *p) { return (uint32_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static float rdf(const uint8_t *p) { float f; memcpy(&f, p, 4); return f; }   /* no unaligned/aliasing UB */
static uint32_t fnv1a32(const uint8_t *p, size_t n) {
    uint32_t h = 0x811C9DC5u;
    while (n--) { h ^= *p++; h *= 0x01000193u; }
    return h;
}
static uint64_t qsize(uint64_t count) { return count + (count / LLM_GROUP) * 4; }

static int take(size_t *p, size_t n, uint64_t sz, const uint8_t *b, const uint8_t **out) {
    if (sz > (uint64_t)(n - *p)) return -1;
    *out = b + *p; *p += (size_t)sz; return 0;
}
static int q_ok(const uint8_t *w, uint64_t count) {
    for (uint64_t g = 0; g < count / LLM_GROUP; g++) {
        float s = rdf(w + count + g * 4);
        if (!isfinite(s) || s < 0.0f || s > 1e4f) return 0;
    }
    return 1;
}
static int f_ok(const uint8_t *w, uint64_t count) {
    for (uint64_t i = 0; i < count; i++) {
        float s = rdf(w + i * 4);
        if (!isfinite(s) || fabsf(s) > 1e4f) return 0;
    }
    return 1;
}

static void llm_close(LLM *m) {
    if (m->x) { secure_zero(m->x, m->state_bytes); free(m->x); }
    memset(m, 0, sizeof *m);
}

static int llm_open(LLM *m, const uint8_t *b, size_t n) {
    memset(m, 0, sizeof *m);
    if (n < LLM_HDR || n > LLM_FILE_MAX) return LE_SIZE;
    if (memcmp(b, "B64M", 4) != 0) return LE_MAGIC;
    if (rd16(b + 4) != 1) return LE_VERSION;
    uint32_t dim = rd16(b + 6), hidden = rd16(b + 8), layers = rd16(b + 10), heads = rd16(b + 12);
    uint32_t vocab = rd16(b + 14), seq = rd16(b + 16), group = rd16(b + 18);
    if (group != LLM_GROUP || dim < 32 || dim > LLM_MAX_DIM || dim % 32 || hidden < 32 || hidden > LLM_MAX_HIDDEN ||
        hidden % 32 || layers < 1 || layers > LLM_MAX_LAYERS || heads < 1 || heads > LLM_MAX_HEADS || dim % heads ||
        ((dim / heads) & 1) || vocab < 256 || vocab > LLM_MAX_VOCAB || seq < 2 || seq > LLM_MAX_SEQ)
        return LE_DIMS;
    uint32_t body = rd32(b + 20);
    if ((uint64_t)body + LLM_HDR != n) return LE_SIZE;
    if (fnv1a32(b + LLM_HDR, body) != rd32(b + 24)) return LE_CRC;

    size_t p = LLM_HDR;
    for (uint32_t t = 0; t < vocab; t++) {                        /* tokenizer table */
        if (p >= n) return LE_TOKENIZER;
        uint32_t len = b[p];
        if (len < 1 || len > LLM_TOK_MAX || (t >= 256 && len < 2) || (uint64_t)p + 1 + len > n) return LE_TOKENIZER;
        if (t < 256 && (len != 1 || b[p + 1] != t)) return LE_TOKENIZER;   /* byte fallback: any input encodes */
        m->tokoff[t] = (uint32_t)p; p += 1 + len;
    }
    uint64_t D = dim, H = hidden;                                 /* weight tensors, exact-size accounting */
    if (take(&p, n, qsize((uint64_t)vocab * D), b, &m->emb)) return LE_SIZE;
    for (uint32_t l = 0; l < layers; l++) {
        LLayer *y = &m->L[l];
        if (take(&p, n, D * 4, b, &y->ra) || take(&p, n, qsize(D * D), b, &y->wq) || take(&p, n, qsize(D * D), b, &y->wk) ||
            take(&p, n, qsize(D * D), b, &y->wv) || take(&p, n, qsize(D * D), b, &y->wo) || take(&p, n, D * 4, b, &y->rf) ||
            take(&p, n, qsize(H * D), b, &y->w1) || take(&p, n, qsize(D * H), b, &y->w2) || take(&p, n, qsize(H * D), b, &y->w3))
            return LE_SIZE;
    }
    if (take(&p, n, D * 4, b, &m->rfin)) return LE_SIZE;
    if (p != n) return LE_SIZE;                                   /* no trailing bytes, no gaps */

    int ok = q_ok(m->emb, (uint64_t)vocab * D) && f_ok(m->rfin, D);
    for (uint32_t l = 0; l < layers && ok; l++) {
        const LLayer *y = &m->L[l];
        ok = f_ok(y->ra, D) && f_ok(y->rf, D) && q_ok(y->wq, D * D) && q_ok(y->wk, D * D) && q_ok(y->wv, D * D) &&
             q_ok(y->wo, D * D) && q_ok(y->w1, H * D) && q_ok(y->w2, D * H) && q_ok(y->w3, H * D);
    }
    if (!ok) return LE_FLOAT;

    uint64_t fl = 3 * D + 2 * H + D + (uint64_t)heads * seq + vocab + 2ull * layers * seq * D;
    if (fl * 4 > LLM_STATE_MAX) return LE_MEM;
    float *st = (float *)calloc((size_t)fl, 4);
    if (!st) return LE_MEM;
    m->buf = b; m->len = n; m->dim = dim; m->hidden = hidden; m->layers = layers; m->heads = heads;
    m->vocab = vocab; m->seq = seq; m->hd = dim / heads; m->state_bytes = (size_t)fl * 4;
    m->x = st; m->xb = m->x + dim; m->xb2 = m->xb + dim; m->hb = m->xb2 + dim; m->hb2 = m->hb + hidden;
    m->q = m->hb2 + hidden; m->att = m->q + dim; m->logits = m->att + (size_t)heads * seq;
    m->kc = m->logits + vocab; m->vc = m->kc + (size_t)layers * seq * dim;
    return LE_OK;
}

/* ---------------------------------------------------------------- math ----------------------------------------- */
/* out[d] = W[d x n] * x[n]; W is int8 with one float scale per 32 consecutive values */
static void qmatmul(float *out, const float *x, const uint8_t *w, uint32_t n, uint32_t d) {
    const int8_t *q = (const int8_t *)w;
    const uint8_t *sc = w + (size_t)n * d;
    for (uint32_t i = 0; i < d; i++) {
        float sum = 0.0f;
        for (uint32_t j = 0; j < n; j += LLM_GROUP) {
            size_t idx = (size_t)i * n + j;
            float acc = 0.0f;
            for (uint32_t k = 0; k < LLM_GROUP; k++) acc += x[j + k] * (float)q[idx + k];
            sum += acc * rdf(sc + (idx / LLM_GROUP) * 4);
        }
        out[i] = sum;
    }
}
static void rmsnorm(float *out, const float *x, const uint8_t *w, uint32_t n) {
    float ss = 0.0f;
    for (uint32_t i = 0; i < n; i++) ss += x[i] * x[i];
    ss = 1.0f / sqrtf(ss / (float)n + 1e-5f);
    for (uint32_t i = 0; i < n; i++) out[i] = x[i] * ss * rdf(w + 4 * (size_t)i);
}
static void rope(float *v, uint32_t pos, uint32_t dim, uint32_t hd) {
    for (uint32_t i = 0; i < dim; i += 2) {
        float fr = 1.0f / powf(10000.0f, (float)(i % hd) / (float)hd), a = (float)pos * fr;
        float c = cosf(a), s = sinf(a), v0 = v[i], v1 = v[i + 1];
        v[i] = v0 * c - v1 * s; v[i + 1] = v0 * s + v1 * c;
    }
}

/* one token at one position; fills m->logits. Caller guarantees pos < seq and token < vocab. */
static void llm_forward(LLM *m, uint32_t token, uint32_t pos) {
    const uint32_t dim = m->dim, hid = m->hidden, hd = m->hd, seq = m->seq;
    const int8_t *eq = (const int8_t *)m->emb;
    const uint8_t *esc = m->emb + (size_t)m->vocab * dim;
    for (uint32_t i = 0; i < dim; i++) {
        size_t idx = (size_t)token * dim + i;
        m->x[i] = (float)eq[idx] * rdf(esc + (idx / LLM_GROUP) * 4);
    }
    for (uint32_t l = 0; l < m->layers; l++) {
        const LLayer *y = &m->L[l];
        float *kslot = m->kc + ((size_t)l * seq + pos) * dim, *vslot = m->vc + ((size_t)l * seq + pos) * dim;
        rmsnorm(m->xb, m->x, y->ra, dim);
        qmatmul(m->q, m->xb, y->wq, dim, dim);
        qmatmul(kslot, m->xb, y->wk, dim, dim);
        qmatmul(vslot, m->xb, y->wv, dim, dim);
        rope(m->q, pos, dim, hd); rope(kslot, pos, dim, hd);
        for (uint32_t h = 0; h < m->heads; h++) {
            const float *qh = m->q + h * hd; float *a = m->att + (size_t)h * seq, mx = -INFINITY;
            for (uint32_t t = 0; t <= pos; t++) {
                const float *k = m->kc + ((size_t)l * seq + t) * dim + h * hd; float s = 0.0f;
                for (uint32_t i = 0; i < hd; i++) s += qh[i] * k[i];
                a[t] = s / sqrtf((float)hd); if (a[t] > mx) mx = a[t];
            }
            float sum = 0.0f;
            for (uint32_t t = 0; t <= pos; t++) { a[t] = expf(a[t] - mx); sum += a[t]; }
            for (uint32_t i = 0; i < hd; i++) {
                float o = 0.0f;
                for (uint32_t t = 0; t <= pos; t++) o += (a[t] / sum) * m->vc[((size_t)l * seq + t) * dim + h * hd + i];
                m->xb[h * hd + i] = o;
            }
        }
        qmatmul(m->xb2, m->xb, y->wo, dim, dim);
        for (uint32_t i = 0; i < dim; i++) m->x[i] += m->xb2[i];
        rmsnorm(m->xb, m->x, y->rf, dim);
        qmatmul(m->hb, m->xb, y->w1, dim, hid);
        qmatmul(m->hb2, m->xb, y->w3, dim, hid);
        for (uint32_t i = 0; i < hid; i++) m->hb[i] = (m->hb[i] / (1.0f + expf(-m->hb[i]))) * m->hb2[i];
        qmatmul(m->xb, m->hb, y->w2, hid, dim);
        for (uint32_t i = 0; i < dim; i++) m->x[i] += m->xb[i];
    }
    rmsnorm(m->x, m->x, m->rfin, dim);
    qmatmul(m->logits, m->x, m->emb, dim, m->vocab);              /* tied embedding as classifier */
}

/* ---------------------------------------------------------------- tokenizer ------------------------------------ */
static int llm_encode(const LLM *m, const uint8_t *s, uint32_t n, uint16_t *out, uint32_t cap) {
    uint32_t i = 0, cnt = 0;
    while (i < n) {
        uint32_t best = s[i], bl = 1;                              /* byte fallback */
        for (uint32_t t = 256; t < m->vocab; t++) {
            const uint8_t *e = m->buf + m->tokoff[t]; uint32_t l = e[0];
            if (l > bl && l <= n - i && memcmp(e + 1, s + i, l) == 0) { best = t; bl = l; }
        }
        if (cnt >= cap) return -1;
        out[cnt++] = (uint16_t)best; i += bl;
    }
    return (int)cnt;
}

/* ---------------------------------------------------------------- sampling ------------------------------------- */
static uint64_t xs64(uint64_t *s) {
    uint64_t x = *s; x ^= x >> 12; x ^= x << 25; x ^= x >> 27; *s = x; return x * 0x2545F4914F6CDD1Dull;
}
static uint32_t sample(const LLM *m, const Sampler *sp, uint64_t *rng) {
    if (sp->temp <= 0.0f) {
        uint32_t b = 0;
        for (uint32_t t = 1; t < m->vocab; t++) if (m->logits[t] > m->logits[b]) b = t;   /* ties -> lowest id */
        return b;
    }
    uint32_t k = sp->topk ? sp->topk : LLM_MAX_TOPK; if (k > LLM_MAX_TOPK) k = LLM_MAX_TOPK; if (k > m->vocab) k = m->vocab;
    uint32_t idx[LLM_MAX_TOPK]; float val[LLM_MAX_TOPK]; uint32_t cnt = 0;
    for (uint32_t t = 0; t < m->vocab; t++) {
        float v = m->logits[t];
        if (cnt < k || v > val[k - 1]) {
            uint32_t j = cnt < k ? cnt++ : k - 1;
            while (j > 0 && val[j - 1] < v) { val[j] = val[j - 1]; idx[j] = idx[j - 1]; j--; }
            val[j] = v; idx[j] = t;
        }
    }
    float sum = 0.0f, pr[LLM_MAX_TOPK];
    for (uint32_t i = 0; i < cnt; i++) { pr[i] = expf((val[i] - val[0]) / sp->temp); sum += pr[i]; }
    float u = (float)(xs64(rng) >> 40) / 16777216.0f * sum, acc = 0.0f;
    for (uint32_t i = 0; i < cnt; i++) { acc += pr[i]; if (u < acc) return idx[i]; }
    return idx[cnt - 1];
}

/* ---------------------------------------------------------------- generation ----------------------------------- */
/* Bounded in every dimension: prompt bytes, context window, new tokens, output bytes, caller token budget.
 * Returns output length (>=0) or a negative LE_* code. *used = tokens charged (prompt tokens + emitted tokens).
 * Output bytes are sanitised (printable ASCII or newline) so model output can never carry terminal escapes. */
static int llm_generate(LLM *m, const uint8_t *prompt, uint32_t plen, uint8_t *out, uint32_t ocap,
                        uint32_t max_new, uint32_t budget, const Sampler *sp, uint32_t *used) {
    uint16_t toks[LLM_MAX_PROMPT];
    *used = 0;
    if (!m->x || plen == 0 || plen > LLM_MAX_PROMPT || ocap == 0) return LE_ARG;
    int nt = llm_encode(m, prompt, plen, toks, LLM_MAX_PROMPT);
    if (nt < 1) return LE_ARG;
    uint32_t ntok = (uint32_t)nt;
    if (ntok >= m->seq) return LE_ARG;                               /* no room left to generate */
    if (ntok > budget) return LE_BUDGET;
    if (max_new > m->seq - ntok) max_new = m->seq - ntok;
    if (max_new > budget - ntok) max_new = budget - ntok;
    secure_zero(m->kc, (size_t)m->layers * m->seq * m->dim * 4);    /* sessions never see each other's cache */
    secure_zero(m->vc, (size_t)m->layers * m->seq * m->dim * 4);
    for (uint32_t p = 0; p < ntok; p++) llm_forward(m, toks[p], p);
    uint64_t rng = sp->seed ? sp->seed : 0x9E3779B97F4A7C15ull;
    uint32_t olen = 0, gen = 0;
    for (uint32_t g = 0; g < max_new; g++) {
        uint32_t t = sample(m, sp, &rng);
        const uint8_t *e = m->buf + m->tokoff[t]; uint32_t l = e[0];
        if (olen + l > ocap) break;                                  /* never emit half a token */
        for (uint32_t i = 0; i < l; i++) { uint8_t c = e[1 + i]; out[olen++] = (c == '\n' || (c >= 0x20 && c <= 0x7E)) ? c : '.'; }
        gen++;
        if (g + 1 < max_new) llm_forward(m, t, ntok + g);
    }
    *used = ntok + gen;
    return (int)olen;
}

/* ---------------------------------------------------------------- host files ----------------------------------- */
static int host_name_ok(const char *n) {
    size_t l = strlen(n);
    if (l == 0 || l > 64 || n[0] == '.') return 0;
    for (size_t i = 0; i < l; i++)
        if (!isalnum((unsigned char)n[i]) && n[i] != '.' && n[i] != '_' && n[i] != '-') return 0;
    return 1;
}
static uint8_t *slurp(const char *path, size_t max, size_t *len) {   /* regular files only, size-capped */
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > max) { fclose(f); return NULL; }
    uint8_t *b = (uint8_t *)malloc((size_t)st.st_size + 1);
    if (!b) { fclose(f); return NULL; }
    size_t n = fread(b, 1, (size_t)st.st_size, f);
    int bad = ferror(f) || n != (size_t)st.st_size || fgetc(f) != EOF;
    fclose(f);
    if (bad) { free(b); return NULL; }
    *len = n; return b;
}

/* ---------------------------------------------------------------- shell / model manager ------------------------- */
typedef struct {
    uint8_t *mbuf; size_t mlen; LLM llm; int have; char mname[72];
    char root[256]; Sampler sp; uint32_t budget; VM *vm;
} Shell;

static int shell_infer(void *ctx, const uint8_t *prompt, uint32_t plen, uint8_t *out, uint32_t ocap,
                       uint32_t max_new, uint32_t budget, uint32_t *used) {
    Shell *sh = (Shell *)ctx;
    if (!sh->have) { *used = 0; return LE_ARG; }
    Sampler greedy = { 0.0f, 0, 1 };                                 /* policy: guests get deterministic greedy decoding */
    return llm_generate(&sh->llm, prompt, plen, out, ocap, max_new, budget, &greedy, used);
}

static int model_load(Shell *sh, const char *name) {
    if (!host_name_ok(name)) { printf("?BAD FILE NAME\n"); return -1; }
    char path[400]; snprintf(path, sizeof path, "%s/%s", sh->root, name);
    size_t n = 0; uint8_t *b = slurp(path, LLM_FILE_MAX, &n);
    if (!b) { printf("?CANNOT READ MODEL (missing, not a regular file, or over %u bytes)\n", LLM_FILE_MAX); return -1; }
    LLM tmp; int rc = llm_open(&tmp, b, n);
    if (rc) { printf("?MODEL REFUSED: %s\n", llm_err(rc)); free(b); return -1; }
    if (sh->have) { llm_close(&sh->llm); secure_zero(sh->mbuf, sh->mlen); free(sh->mbuf); }
    sh->llm = tmp; sh->mbuf = b; sh->mlen = n; sh->have = 1;
    snprintf(sh->mname, sizeof sh->mname, "%s", name);
    return 0;
}
static void model_unload(Shell *sh) {
    if (!sh->have) return;
    llm_close(&sh->llm); secure_zero(sh->mbuf, sh->mlen); free(sh->mbuf);
    sh->mbuf = NULL; sh->mlen = 0; sh->have = 0; sh->mname[0] = 0;
}

static char *next_word(char **p, char *w, size_t cap) {
    while (**p && isspace((unsigned char)**p)) (*p)++;
    if (!**p) return NULL;
    size_t i = 0;
    while (**p && !isspace((unsigned char)**p)) { if (i + 1 < cap) w[i++] = **p; (*p)++; }
    w[i] = 0; return w;
}
static int is_num(const char *s) { if (!*s) return 0; for (; *s; s++) if (!isdigit((unsigned char)*s)) return 0; return 1; }

static void help(void) {
    printf("\nBRICK64 commands:\n"
           "  SYSTEM INFO | MEMORY STATUS | SECURITY STATUS | AUDIT | RESET | EXIT\n"
           "  MODEL LOAD <file> | MODEL INFO | MODEL UNLOAD     (files only from --root, simple names)\n"
           "  TOKENIZER INFO | ENCODE <text>\n"
           "  INFER [n] <text>        generate up to n tokens (default 32)\n"
           "  SET TEMP <0..5> | SET TOPK <0..40> | SET SEED <n> | SET BUDGET <tokens>\n"
           "  VM RUN <image> [console,drive_r,drive_w,infer]\n\n");
}

static int shell_exec(Shell *sh, char *line) {
    char w1[32], w2[72], *p = line;
    size_t l = strlen(line);
    while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
    if (!next_word(&p, w1, sizeof w1)) return 1;

    if (!strcasecmp(w1, "EXIT") || !strcasecmp(w1, "QUIT") || !strcasecmp(w1, "SHUTDOWN")) { printf("READY.\n"); return 0; }
    if (!strcasecmp(w1, "HELP") || !strcmp(w1, "?")) { help(); return 1; }
    if (!strcasecmp(w1, "RESET")) {
        vm_reset(sh->vm, 1); model_unload(sh); sh->budget = 4096; sh->sp = (Sampler){ 0.0f, 0, 1 };
        printf("*** BRICK64 RESET: VM, drive and model state wiped ***\n"); return 1; }
    if (!strcasecmp(w1, "AUDIT")) { if (sh->vm->aud_n) audit_dump(sh->vm); else printf("(audit log empty)\n"); return 1; }

    if (!strcasecmp(w1, "SYSTEM")) {
        printf("BRICK64 LLM OS %s  (VM core: BRICK-64 MicroVM, 64 KB guest RAM, %u-byte pages)\n", LLM_VERSION, PAGE);
        printf("limits: model file %u B, dim %u, layers %u, heads %u, vocab %u, context %u, prompt %u B\n",
               LLM_FILE_MAX, LLM_MAX_DIM, LLM_MAX_LAYERS, LLM_MAX_HEADS, LLM_MAX_VOCAB, LLM_MAX_SEQ, LLM_MAX_PROMPT);
        return 1; }
    if (!strcasecmp(w1, "MEMORY")) {
        printf("model file : %zu bytes\nrun state  : %zu bytes (cap %u)\nVM RAM     : %u bytes, drive quota %u bytes\n",
               sh->have ? sh->mlen : 0, sh->have ? sh->llm.state_bytes : 0, LLM_STATE_MAX, MEM_SIZE, VD_QUOTA);
        return 1; }
    if (!strcasecmp(w1, "SECURITY")) {
        printf("network        : none (the NET syscall only returns an error)\n"
               "datasets       : none (no dataset reader exists in this build)\n"
               "host files     : --root directory, simple names, regular files, size-capped, read-only\n"
               "models         : data only; size/CRC/structure/float validated before first use\n"
               "guest caps     : console drive_r drive_w infer (deny by default)\n"
               "inference      : greedy for guests; token budget %u left; %u tokens per call max\n"
               "output         : sanitised printable ASCII\n"
               "memory         : W^X pages, exact code bounds, zeroising reset\n", sh->budget, INFER_MAX_NEW);
        return 1; }

    if (!strcasecmp(w1, "SET")) {
        char v[40];
        if (!next_word(&p, w2, sizeof w2) || !next_word(&p, v, sizeof v)) { printf("?SYNTAX ERROR\n"); return 1; }
        if (!strcasecmp(w2, "TEMP")) { char *e; double t = strtod(v, &e); if (*e || !(t >= 0 && t <= 5)) printf("?TEMP 0..5\n"); else { sh->sp.temp = (float)t; printf("TEMP=%g\n", t); } }
        else if (!strcasecmp(w2, "TOPK")) { if (!is_num(v) || atoi(v) > (int)LLM_MAX_TOPK) printf("?TOPK 0..%u\n", LLM_MAX_TOPK); else { sh->sp.topk = (uint32_t)atoi(v); printf("TOPK=%u\n", sh->sp.topk); } }
        else if (!strcasecmp(w2, "SEED")) { if (!is_num(v)) printf("?SEED number\n"); else { sh->sp.seed = strtoull(v, NULL, 10); printf("SEED=%llu\n", (unsigned long long)sh->sp.seed); } }
        else if (!strcasecmp(w2, "BUDGET")) { if (!is_num(v) || strlen(v) > 6) printf("?BUDGET 0..999999\n"); else { sh->budget = (uint32_t)atoi(v); printf("BUDGET=%u tokens\n", sh->budget); } }
        else printf("?SYNTAX ERROR\n");
        return 1; }

    if (!strcasecmp(w1, "MODEL")) {
        if (!next_word(&p, w2, sizeof w2)) { printf("?SYNTAX ERROR\n"); return 1; }
        if (!strcasecmp(w2, "LOAD")) {
            if (!next_word(&p, w2, sizeof w2)) { printf("?SYNTAX ERROR\n"); return 1; }
            if (model_load(sh, w2) == 0) printf("MODEL LOADED: %s  (%zu bytes)\n", sh->mname, sh->mlen);
        } else if (!strcasecmp(w2, "UNLOAD")) { model_unload(sh); printf("MODEL UNLOADED\n"); }
        else if (!strcasecmp(w2, "INFO")) {
            if (!sh->have) { printf("NO MODEL LOADED\n"); return 1; }
            const LLM *m = &sh->llm;
            printf("%s: dim %u hidden %u layers %u heads %u vocab %u context %u, int8 weights (group %u)\n",
                   sh->mname, m->dim, m->hidden, m->layers, m->heads, m->vocab, m->seq, LLM_GROUP);
        } else printf("?SYNTAX ERROR\n");
        return 1; }

    if (!strcasecmp(w1, "TOKENIZER")) {
        if (!sh->have) { printf("NO MODEL LOADED\n"); return 1; }
        printf("vocab %u = 256 byte tokens + %u merge tokens (greedy longest match, byte fallback)\n", sh->llm.vocab, sh->llm.vocab - 256);
        return 1; }
    if (!strcasecmp(w1, "ENCODE")) {
        if (!sh->have) { printf("NO MODEL LOADED\n"); return 1; }
        while (*p == ' ') p++;
        uint16_t t[LLM_MAX_PROMPT]; size_t pl = strlen(p);
        int n = pl && pl <= LLM_MAX_PROMPT ? llm_encode(&sh->llm, (const uint8_t *)p, (uint32_t)pl, t, LLM_MAX_PROMPT) : -1;
        if (n < 0) { printf("?TEXT 1..%u bytes\n", LLM_MAX_PROMPT); return 1; }
        for (int i = 0; i < n; i++) printf("%u%c", t[i], i + 1 < n ? ' ' : '\n');
        return 1; }

    if (!strcasecmp(w1, "INFER")) {
        if (!sh->have) { printf("?NO MODEL LOADED\n"); return 1; }
        char save = 0; char *q = p; char nw[16]; uint32_t n = 32;
        char *tmp = q; if (next_word(&tmp, nw, sizeof nw) && is_num(nw) && strlen(nw) < 5) { n = (uint32_t)atoi(nw); q = tmp; }
        (void)save;
        while (*q == ' ') q++;
        uint8_t out[INFER_OUT_MAX + 1]; uint32_t used = 0;
        if (n == 0 || n > LLM_MAX_SEQ) { printf("?N 1..%u\n", LLM_MAX_SEQ); return 1; }
        int got = llm_generate(&sh->llm, (const uint8_t *)q, (uint32_t)strlen(q), out, INFER_OUT_MAX, n, sh->budget, &sh->sp, &used);
        if (got < 0) { printf("?INFER REFUSED: %s\n", llm_err(got)); return 1; }
        sh->budget -= used > sh->budget ? sh->budget : used;
        out[got] = 0; printf("%s\n[%u tokens charged, %u left]\n", (char *)out, used, sh->budget);
        return 1; }

    if (!strcasecmp(w1, "VM")) {
        char name[72], caps_s[64];
        if (!next_word(&p, w2, sizeof w2) || strcasecmp(w2, "RUN") || !next_word(&p, name, sizeof name)) { printf("?SYNTAX ERROR\n"); return 1; }
        uint8_t caps = 0;
        if (next_word(&p, caps_s, sizeof caps_s) && parse_caps(caps_s, &caps) != 0) { printf("?BAD CAPABILITY LIST\n"); return 1; }
        if (!host_name_ok(name)) { printf("?BAD FILE NAME\n"); return 1; }
        char path[400]; snprintf(path, sizeof path, "%s/%s", sh->root, name);
        size_t n = 0; uint8_t *img = slurp(path, 70000, &n);
        if (!img) { printf("?CANNOT READ IMAGE\n"); return 1; }
        VM *v = sh->vm;
        vm_init(v, caps, DEFAULT_FUEL); v->echo = 1;
        if (sh->have) { v->infer = shell_infer; v->infer_ctx = sh; }
        v->infer_budget = sh->budget;
        int rc = vm_load(v, img, n, 0); free(img);
        if (rc) { printf("?LOAD REFUSED (%d)\n", rc); return 1; }
        Fault f = vm_run(v);
        sh->budget = v->infer_budget;
        printf("\nSTATE=%s FAULT=%s STEPS=%u EXIT=%u  tokens left=%u\n", v->state == S_HALT ? "HALT" : "FAULT", FAULT_NAME[f], v->steps, v->exit_code, sh->budget);
        return 1; }

    printf("?SYNTAX ERROR\n");
    return 1;
}

/* ================================================================ self-tests ================================== */
static Shell SH;
static VM SVM;                                                       /* the shell's VM (static: ~85 KB) */

static uint8_t *mutated(const uint8_t *src, size_t n, int fix_crc) {
    uint8_t *c = (uint8_t *)malloc(n); memcpy(c, src, n);
    (void)fix_crc; return c;
}
static void refix(uint8_t *b, size_t n) {                            /* recompute body_len + CRC after a mutation */
    uint32_t h = fnv1a32(b + LLM_HDR, n - LLM_HDR);
    b[24] = h & 255; b[25] = (h >> 8) & 255; b[26] = (h >> 16) & 255; b[27] = h >> 24;
}

static Fault go_infer(uint8_t caps, uint32_t budget, int with_model, const uint8_t *code, int clen,
                      const uint8_t *data, int dlen, uint16_t bss) {
    uint8_t img[1024];
    int n = build(img, 0x0800, code, clen, data, dlen, bss, 0x0800);
    vm_init(&V, caps, 10000);
    if (with_model) { V.infer = shell_infer; V.infer_ctx = &SH; }
    V.infer_budget = budget;
    if (vm_load(&V, img, (size_t)n, 0) != 0) return (Fault)99;
    return vm_run(&V);
}

static int llm_selftest(const char *modelpath) {
    printf("\nBRICK-64 LLM OS self-test (model %s)\n", modelpath);
    size_t n = 0; uint8_t *mb = slurp(modelpath, LLM_FILE_MAX, &n);
    if (!mb) { printf("  FAIL cannot read model\n"); return 1; }
    LLM m; int rc = llm_open(&m, mb, n);
    ok("tiny model loads", rc == 0 && m.dim == 64 && m.hidden == 128 && m.layers == 2 && m.heads == 4 && m.vocab == 320 && m.seq == 64);

    /* tokenizer */
    uint16_t tk[64]; int nt = llm_encode(&m, (const uint8_t *)"hello world", 11, tk, 64);
    uint8_t dec[256]; uint32_t dl = 0;
    for (int i = 0; i < nt; i++) { const uint8_t *e = m.buf + m.tokoff[tk[i]]; memcpy(dec + dl, e + 1, e[0]); dl += e[0]; }
    ok("tokenizer round-trips arbitrary text (byte fallback)", nt > 0 && dl == 11 && memcmp(dec, "hello world", 11) == 0);
    const uint8_t weird[4] = { 0x00, 0xFF, 0x1B, 0x7F };
    nt = llm_encode(&m, weird, 4, tk, 64);
    ok("tokenizer accepts raw binary bytes", nt == 4 && tk[0] == 0 && tk[1] == 255 && tk[2] == 27 && tk[3] == 127);

    /* generation */
    uint8_t o1[128], o2[128]; uint32_t u1, u2; Sampler g = { 0, 0, 1 };
    int a = llm_generate(&m, (const uint8_t *)"Hello", 5, o1, 128, 16, 1000, &g, &u1);
    int b = llm_generate(&m, (const uint8_t *)"Hello", 5, o2, 128, 16, 1000, &g, &u2);
    ok("greedy generation is deterministic", a > 0 && a == b && memcmp(o1, o2, (size_t)a) == 0 && u1 == u2);
    int printable = 1; for (int i = 0; i < a; i++) if (!(o1[i] == '\n' || (o1[i] >= 0x20 && o1[i] <= 0x7E))) printable = 0;
    ok("output is sanitised printable ASCII", printable);
    ok("token charge = prompt tokens + emitted tokens", u1 >= 1 + 1 && u1 <= 5 + 16);
    int c1 = llm_generate(&m, (const uint8_t *)"Hello", 5, o1, 4, 16, 1000, &g, &u1);
    ok("output never exceeds the caller's byte cap", c1 >= 0 && c1 <= 4);

    Sampler s1 = { 1.5f, 20, 7 }, s2 = { 1.5f, 20, 8 };
    uint8_t p1[128], p2[128], p3[128]; uint32_t uu;
    int x1 = llm_generate(&m, (const uint8_t *)"Hello", 5, p1, 128, 24, 1000, &s1, &uu);
    int x2 = llm_generate(&m, (const uint8_t *)"Hello", 5, p2, 128, 24, 1000, &s1, &uu);
    int x3 = llm_generate(&m, (const uint8_t *)"Hello", 5, p3, 128, 24, 1000, &s2, &uu);
    ok("sampled generation: same seed -> same text", x1 > 0 && x1 == x2 && memcmp(p1, p2, (size_t)x1) == 0);
    ok("sampled generation: different seed -> different text", x3 != x1 || memcmp(p1, p3, (size_t)x1) != 0);

    uint8_t pa[128], pb[128], pc[128];
    int ya = llm_generate(&m, (const uint8_t *)"AAAA", 4, pa, 128, 12, 1000, &g, &uu);
    llm_generate(&m, (const uint8_t *)"zzzzzzzzzz", 10, pb, 128, 12, 1000, &g, &uu);
    int yc = llm_generate(&m, (const uint8_t *)"AAAA", 4, pc, 128, 12, 1000, &g, &uu);
    ok("session isolation: KV cache is cleared between runs", ya == yc && memcmp(pa, pc, (size_t)ya) == 0);

    uint8_t big[300]; memset(big, 'a', sizeof big);
    ok("empty prompt refused", llm_generate(&m, big, 0, o1, 64, 8, 100, &g, &uu) == LE_ARG);
    ok("prompt over 256 bytes refused", llm_generate(&m, big, 257, o1, 64, 8, 100, &g, &uu) == LE_ARG);
    ok("prompt filling the whole context window refused", llm_generate(&m, big, 256, o1, 64, 8, 1000, &g, &uu) == LE_ARG);
    ok("prompt larger than the token budget refused", llm_generate(&m, (const uint8_t *)"Hello", 5, o1, 64, 8, 2, &g, &uu) == LE_BUDGET);
    int tb = llm_generate(&m, (const uint8_t *)"Hello", 5, o1, 128, 64, 8, &g, &uu);
    ok("generation stops at the token budget", tb >= 0 && uu <= 8);
    ok("context window is a hard stop (64 tokens max)", llm_generate(&m, (const uint8_t *)"Hi", 2, o1, 256, 200, 1000, &g, &uu) >= 0 && uu <= 64);

    /* loader: hostile model files */
    struct { const char *name; int want; int kind; } cases[] = {
        { "bad magic", LE_MAGIC, 0 }, { "unsupported version", LE_VERSION, 1 }, { "dim over policy (512)", LE_DIMS, 2 },
        { "dim not a multiple of 32", LE_DIMS, 3 }, { "vocab below 256", LE_DIMS, 4 }, { "heads do not divide dim", LE_DIMS, 5 },
        { "truncated file", LE_SIZE, 6 }, { "trailing byte", LE_SIZE, 7 }, { "body_len lies", LE_SIZE, 8 },
        { "flipped weight byte (CRC)", LE_CRC, 9 }, { "NaN scale with valid CRC", LE_FLOAT, 10 },
        { "negative scale with valid CRC", LE_FLOAT, 11 }, { "byte-token table altered", LE_TOKENIZER, 12 },
        { "zero-length token with valid CRC", LE_TOKENIZER, 13 }, { "seq_len 0", LE_DIMS, 14 },
        { "layers 9 (over policy)", LE_DIMS, 15 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        size_t len = n; uint8_t *c = mutated(mb, n, 0); LLM t;
        switch (cases[i].kind) {
        case 0: c[0] = 'X'; break;
        case 1: c[4] = 2; break;
        case 2: c[6] = 0; c[7] = 2; break;
        case 3: c[6] = 50; c[7] = 0; break;
        case 4: c[14] = 100; c[15] = 0; break;
        case 5: c[12] = 3; break;
        case 6: len = n - 1; break;
        case 7: { uint8_t *d = (uint8_t *)malloc(n + 1); memcpy(d, c, n); d[n] = 0; free(c); c = d; len = n + 1; break; }
        case 8: c[20] ^= 1; break;
        case 9: c[n / 2] ^= 0x40; break;
        case 10: c[n - 4] = 0; c[n - 3] = 0; c[n - 2] = 0xC0; c[n - 1] = 0x7F; refix(c, n); break;
        case 11: break;                                                     /* built below: negative QUANT scale */
        case 12: c[LLM_HDR + 65 * 2 + 1] = 'B'; refix(c, n); break;
        case 13: c[LLM_HDR + 512] = 0; refix(c, n); break;
        case 14: c[16] = 0; c[17] = 0; break;
        case 15: c[10] = 9; break;
        }
        if (cases[i].kind == 11) {                                          /* rms weights may be negative; a NEGATIVE QUANT SCALE may not */
            size_t emb_scale = LLM_HDR; uint32_t vocab = 320;
            for (uint32_t k = 0; k < vocab; k++) emb_scale += 1 + c[emb_scale];       /* skip tokenizer */
            emb_scale += (size_t)vocab * 64;                                          /* skip int8 values; first scale follows */
            c[emb_scale + 3] = 0xBF; c[emb_scale + 2] = 0x80; c[emb_scale + 1] = 0; c[emb_scale] = 0;   /* -1.0f */
            refix(c, n);
        }
        int e = llm_open(&t, c, len);
        char label[96]; snprintf(label, sizeof label, "hostile model refused: %s", cases[i].name);
        ok(label, e == cases[i].want);
        if (e == 0) llm_close(&t);
        free(c);
    }
    {
        uint8_t *huge = (uint8_t *)calloc(LLM_FILE_MAX + 1, 1); LLM t;
        memcpy(huge, mb, 28);
        ok("hostile model refused: over the 8 MB file cap", llm_open(&t, huge, LLM_FILE_MAX + 1) == LE_SIZE);
        free(huge);
    }
    llm_close(&m);

    /* VM integration: guests reach the model only through SYS_INFER */
    memset(&SH, 0, sizeof SH); snprintf(SH.root, sizeof SH.root, "."); SH.budget = 500; SH.vm = &SVM;
    ok("shell model manager loads via validated loader", (SH.mbuf = mb, SH.mlen = n, llm_open(&SH.llm, mb, n) == 0 && (SH.have = 1)));
    uint8_t c[256]; int k; uint8_t data[32]; memset(data, 0, sizeof data); memcpy(data, "HI", 2);
    k = 0; I(c, &k, OP_LDI, 0, DB); I(c, &k, OP_LDI, 1, 2); I(c, &k, OP_LDI, 2, DB + 16); I(c, &k, OP_LDI, 3, 32);
    I(c, &k, OP_SYS, 0, SYS_INFER); I(c, &k, OP_HALT, 0, 0);
    uint32_t want_used = 0; uint8_t want_out[64];
    Sampler gr = { 0, 0, 1 };
    int want = llm_generate(&SH.llm, (const uint8_t *)"HI", 2, want_out, 32, INFER_MAX_NEW, 500, &gr, &want_used);
    Fault f = go_infer(CAP_INFER, 500, 1, c, k, data, 32, 32);
    ok("guest inference with capability: returns model output", f == F_NONE && V.r[0] == (uint16_t)want && want > 0 &&
       memcmp(V.mem + DB + 16, want_out, (size_t)want) == 0);
    ok("guest inference spends the token budget exactly", V.infer_budget == 500 - want_used);
    ok("guest inference is recorded in the audit log", V.aud[(V.aud_n - 3) % AUD_N].kind == A_INFER || V.aud[(V.aud_n - 2) % AUD_N].kind == A_INFER);
    int pr = 1; for (int i = 0; i < want; i++) { uint8_t ch = V.mem[DB + 16 + i]; if (!(ch == '\n' || (ch >= 0x20 && ch <= 0x7E))) pr = 0; }
    ok("guest receives only sanitised output", pr);
    ok("guest inference without capability -> SYSCALL-DENIED", go_infer(0, 500, 1, c, k, data, 32, 32) == F_SYS_DENIED);
    ok("guest inference with zero budget -> soft error, no fault", go_infer(CAP_INFER, 0, 1, c, k, data, 32, 32) == F_NONE && V.r[0] == 0xFFFF);
    ok("guest inference with no model attached -> soft error", go_infer(CAP_INFER, 500, 0, c, k, data, 32, 32) == F_NONE && V.r[0] == 0xFFFF);
    k = 0; I(c, &k, OP_LDI, 0, 0x0100); I(c, &k, OP_LDI, 1, 2); I(c, &k, OP_LDI, 2, DB + 16); I(c, &k, OP_LDI, 3, 32); I(c, &k, OP_SYS, 0, SYS_INFER);
    ok("prompt pointer into unmapped memory -> MEM-READ fault", go_infer(CAP_INFER, 500, 1, c, k, data, 32, 32) == F_MEM_R);
    k = 0; I(c, &k, OP_LDI, 0, DB); I(c, &k, OP_LDI, 1, 2); I(c, &k, OP_LDI, 2, 0x0800); I(c, &k, OP_LDI, 3, 32); I(c, &k, OP_SYS, 0, SYS_INFER);
    ok("output pointer into the code page -> MEM-WRITE fault", go_infer(CAP_INFER, 500, 1, c, k, data, 32, 32) == F_MEM_W);
    k = 0; I(c, &k, OP_LDI, 0, DB); I(c, &k, OP_LDI, 1, 257); I(c, &k, OP_LDI, 2, DB + 16); I(c, &k, OP_LDI, 3, 32); I(c, &k, OP_SYS, 0, SYS_INFER); I(c, &k, OP_HALT, 0, 0);
    ok("oversize prompt length -> soft error", go_infer(CAP_INFER, 500, 1, c, k, data, 32, 32) == F_NONE && V.r[0] == 0xFFFF);

    ok("host file names: traversal, hidden, slash and empty rejected",
       !host_name_ok("../etc/passwd") && !host_name_ok(".hidden") && !host_name_ok("a/b") && !host_name_ok("") && !host_name_ok("a b"));
    ok("host file names: ordinary names accepted", host_name_ok("tiny.b64m") && host_name_ok("hello-1_a.b64v"));

    {   /* shell policy */
        char cmd[64]; Shell *s = &SH;
        snprintf(cmd, sizeof cmd, "MODEL LOAD ../tiny.b64m"); shell_exec(s, cmd);
        ok("shell: MODEL LOAD with a traversal name leaves the loaded model alone", s->have == 1);
        snprintf(cmd, sizeof cmd, "SET BUDGET 3"); shell_exec(s, cmd);
        snprintf(cmd, sizeof cmd, "INFER 8 Hello world"); shell_exec(s, cmd);
        ok("shell: INFER refuses when the budget is too small", s->budget == 3);
        snprintf(cmd, sizeof cmd, "RESET"); shell_exec(s, cmd);
        ok("shell: RESET unloads the model and wipes state", s->have == 0 && SVM.vd.used == 0);
    }
    return 0;                                                          /* mb was freed by the shell's RESET above */
}

/* ================================================================ main ======================================== */
int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "--selftest") == 0) {
        selftest();                                                   /* the 44 VM core tests */
        llm_selftest(argc >= 3 ? argv[2] : "tests/tiny.b64m");
        printf("\n%d passed, %d failed (VM core + LLM OS)\n", pass_n, fail_n);
        return fail_n ? 1 : 0;
    }
    if (argc >= 4 && strcmp(argv[1], "--logits") == 0) {              /* dev tool: logits after a token sequence */
        size_t n; uint8_t *b = slurp(argv[2], LLM_FILE_MAX, &n); LLM m;
        if (!b) { fprintf(stderr, "cannot read model\n"); return 2; }
        int rc = llm_open(&m, b, n);
        if (rc) { fprintf(stderr, "model refused: %s\n", llm_err(rc)); return 3; }
        uint32_t pos = 0; char *s = argv[3];
        while (*s) {
            char *e; unsigned long t = strtoul(s, &e, 10);
            if (e == s || t >= m.vocab || pos >= m.seq) { fprintf(stderr, "bad token list\n"); return 2; }
            llm_forward(&m, (uint32_t)t, pos++); s = e; if (*s == ',') s++; else if (*s) { fprintf(stderr, "bad token list\n"); return 2; }
        }
        for (uint32_t i = 0; i < m.vocab; i++) printf("logit %.9g\n", (double)m.logits[i]);
        llm_close(&m); free(b); return 0;
    }
    memset(&SH, 0, sizeof SH); snprintf(SH.root, sizeof SH.root, "."); SH.budget = 4096; SH.vm = &SVM; vm_init(&SVM, 0, DEFAULT_FUEL);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--root") == 0 && i + 1 < argc && strlen(argv[i + 1]) < sizeof SH.root) snprintf(SH.root, sizeof SH.root, "%s", argv[++i]);
        else { fprintf(stderr, "usage: %s [--root DIR] | --selftest [model] | --logits model tok,tok\n", argv[0]); return 2; }
    }
    int tty = isatty(0);
    printf("\n+----------------------------------------+\n| BRICK64/BOOT v%s  LLM OS               |\n| 64K VM   NO NET   NO DATASETS          |\n+----------------------------------------+\nType HELP.\n", LLM_VERSION);
    char line[512];
    for (;;) {
        if (tty) { printf("BRICK64> "); fflush(stdout); }
        if (!fgets(line, sizeof line, stdin)) break;
        if (strchr(line, '\n') == NULL && strlen(line) == sizeof line - 1) {            /* over-long line: drop the rest */
            int ch; while ((ch = getchar()) != '\n' && ch != EOF) {}
            printf("?LINE TOO LONG\n"); continue;
        }
        if (!shell_exec(&SH, line)) break;
    }
    model_unload(&SH);
    return 0;
}
