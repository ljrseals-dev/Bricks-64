#!/usr/bin/env python3
"""Independent reference check: parse a B64M file in numpy, run a float32 forward pass, and compare the
logits against the C engine (`brick64 --logits`). Written separately from the C code on purpose."""
import struct, subprocess, sys
import numpy as np

G = 32

def parse(b):
    assert b[:4] == b"B64M"
    ver, dim, hid, L, H, V, S, grp = struct.unpack_from("<HHHHHHHH", b, 4)
    assert ver == 1 and grp == G
    p = 28
    toks = []
    for _ in range(V):
        n = b[p]; toks.append(bytes(b[p + 1:p + 1 + n])); p += 1 + n
    def q(rows, cols):
        nonlocal p
        n = rows * cols
        qq = np.frombuffer(b, dtype=np.int8, count=n, offset=p).astype(np.float32); p += n
        sc = np.frombuffer(b, dtype="<f4", count=n // G, offset=p).astype(np.float32); p += 4 * (n // G)
        return (qq.reshape(-1, G) * sc[:, None]).reshape(rows, cols)
    def f(n):
        nonlocal p
        a = np.frombuffer(b, dtype="<f4", count=n, offset=p).astype(np.float32); p += 4 * n
        return a
    m = dict(dim=dim, hid=hid, L=L, H=H, V=V, S=S, toks=toks)
    m["emb"] = q(V, dim)
    m["layers"] = []
    for _ in range(L):
        d = {}
        d["ra"] = f(dim); d["wq"] = q(dim, dim); d["wk"] = q(dim, dim); d["wv"] = q(dim, dim); d["wo"] = q(dim, dim)
        d["rf"] = f(dim); d["w1"] = q(hid, dim); d["w2"] = q(dim, hid); d["w3"] = q(hid, dim)
        m["layers"].append(d)
    m["rfin"] = f(dim)
    assert p == len(b), (p, len(b))
    return m

def rms(x, w):
    return x * (1.0 / np.sqrt(np.mean(x * x) + 1e-5)) * w

def rope(v, pos, dim, hd):
    v = v.copy()
    for i in range(0, dim, 2):
        fr = 1.0 / (10000.0 ** ((i % hd) / hd)); a = pos * fr
        c, s = np.cos(a), np.sin(a)
        v0, v1 = v[i], v[i + 1]
        v[i] = v0 * c - v1 * s; v[i + 1] = v0 * s + v1 * c
    return v

def logits_for(m, tokens):
    dim, H = m["dim"], m["H"]; hd = dim // H
    kc = [[] for _ in range(m["L"])]; vc = [[] for _ in range(m["L"])]
    for pos, t in enumerate(tokens):
        x = m["emb"][t].copy()
        for l, d in enumerate(m["layers"]):
            xb = rms(x, d["ra"])
            q = rope(d["wq"] @ xb, pos, dim, hd); k = rope(d["wk"] @ xb, pos, dim, hd); v = d["wv"] @ xb
            kc[l].append(k); vc[l].append(v)
            out = np.zeros(dim, dtype=np.float32)
            for h in range(H):
                sl = slice(h * hd, (h + 1) * hd)
                sc = np.array([q[sl] @ kk[sl] for kk in kc[l]], dtype=np.float32) / np.sqrt(hd)
                sc = np.exp(sc - sc.max()); sc /= sc.sum()
                out[sl] = sum(sc[i] * vc[l][i][sl] for i in range(len(sc)))
            x = x + d["wo"] @ out
            xb = rms(x, d["rf"])
            h1 = d["w1"] @ xb; h3 = d["w3"] @ xb
            x = x + d["w2"] @ ((h1 / (1.0 + np.exp(-h1))) * h3)
        x = rms(x, m["rfin"])
    return m["emb"] @ x

def main():
    exe, model = sys.argv[1], sys.argv[2]
    m = parse(open(model, "rb").read())
    worst = 0.0
    for toks in ([65], [72, 101, 108, 108, 111], [3, 255, 0, 17, 300, 256, 319, 42, 7, 99, 1]):
        ref = logits_for(m, toks)
        out = subprocess.run([exe, "--logits", model, ",".join(map(str, toks))], capture_output=True, text=True, check=True).stdout
        got = np.array([float(l.split()[1]) for l in out.splitlines() if l.startswith("logit ")], dtype=np.float32)
        assert got.shape == ref.shape, (got.shape, ref.shape)
        diff = float(np.abs(got - ref).max()); worst = max(worst, diff)
        same_top = int(np.argmax(got)) == int(np.argmax(ref))
        print(f"tokens={len(toks):2d}  max|C-ref|={diff:.2e}  logit range [{ref.min():.2f}, {ref.max():.2f}]  argmax match={same_top}")
        assert same_top and diff < 2e-3 * max(1.0, float(np.abs(ref).max())), "C engine disagrees with the reference"
    print(f"reference check OK (worst diff {worst:.2e})")

if __name__ == "__main__":
    main()
