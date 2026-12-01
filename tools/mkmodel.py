#!/usr/bin/env python3
"""mkmodel.py - write a B64M model file with SEEDED RANDOM weights.

No dataset is read, nothing is trained, nothing touches the network. The output is only useful for testing
the BRICK-64 inference engine: it produces deterministic noise, not language.

B64M v1 (little endian)
  0  "B64M"   4 u16 version=1   6 u16 dim  8 u16 hidden  10 u16 layers  12 u16 heads
  14 u16 vocab  16 u16 seq_len  18 u16 group(=32)  20 u32 body_len  24 u32 FNV-1a-32 of body
  28 body = tokenizer, then weights
tokenizer: vocab entries of [u8 len][bytes]; entries 0..255 are the single bytes 0..255; 256.. are merges (len 2..16)
weights  : tok_emb | per layer: rms_att wq wk wv wo rms_ffn w1 w2 w3 | rms_final
           quantised tensor = int8 values (row-major) followed by one float32 scale per 32 values; rms_* = float32
"""
import argparse, struct
import numpy as np

GROUP = 32

def fnv1a32(b):
    h = 0x811C9DC5
    for c in b:
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h

def quant(w):
    w = w.astype(np.float32).reshape(-1, GROUP)
    sc = np.maximum(np.abs(w).max(axis=1) / 127.0, 1e-8).astype(np.float32)
    q = np.clip(np.rint(w / sc[:, None]), -127, 127).astype(np.int8)
    return q.tobytes() + sc.astype('<f4').tobytes()

def build(dim, hidden, layers, heads, vocab, seq, seed):
    rng = np.random.RandomState(seed)
    tok = bytearray()
    for i in range(256):
        tok += bytes([1, i])
    alphabet = b"abcdefghijklmnopqrstuvwxyz  etaoinshrdlu"
    for _ in range(vocab - 256):
        n = int(rng.randint(2, 5))
        tok += bytes([n]) + bytes(int(alphabet[int(rng.randint(len(alphabet)))]) for _ in range(n))
    w = bytearray()
    w += quant(rng.normal(0, 0.3, (vocab, dim)))
    for _ in range(layers):
        w += (1 + 0.05 * rng.normal(size=dim)).astype('<f4').tobytes()
        for i in range(4):                      # wq wk wv wo; wo (i==3) is boosted so layers matter vs the raw embedding
            sd = (3.0 if i == 3 else 1.5) / np.sqrt(dim)
            w += quant(rng.normal(0, sd, (dim, dim)))
        w += (1 + 0.05 * rng.normal(size=dim)).astype('<f4').tobytes()
        w += quant(rng.normal(0, 0.8 / np.sqrt(dim), (hidden, dim)))
        w += quant(rng.normal(0, 3.0 / np.sqrt(hidden), (dim, hidden)))
        w += quant(rng.normal(0, 0.8 / np.sqrt(dim), (hidden, dim)))
    w += (1 + 0.05 * rng.normal(size=dim)).astype('<f4').tobytes()
    body = bytes(tok) + bytes(w)
    hdr = b"B64M" + struct.pack("<HHHHHHHH", 1, dim, hidden, layers, heads, vocab, seq, GROUP) \
        + struct.pack("<II", len(body), fnv1a32(body))
    return hdr + body

if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out"); ap.add_argument("--dim", type=int, default=64); ap.add_argument("--hidden", type=int, default=128)
    ap.add_argument("--layers", type=int, default=2); ap.add_argument("--heads", type=int, default=4)
    ap.add_argument("--vocab", type=int, default=320); ap.add_argument("--seq", type=int, default=64)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    assert a.dim % GROUP == 0 and a.hidden % GROUP == 0 and a.dim % a.heads == 0 and (a.dim // a.heads) % 2 == 0
    data = build(a.dim, a.hidden, a.layers, a.heads, a.vocab, a.seq, a.seed)
    open(a.out, "wb").write(data)
    print(f"wrote {a.out}: {len(data)} bytes")
