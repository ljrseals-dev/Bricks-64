# BRICK-64 LLM OS v0.1.0 (draft)

Native-hosted LLM environment on the BRICK-64 MicroVM core. No network, no datasets, no host code execution.

    shell -> model manager -> int8 transformer engine -> tokenizer      (brickllm.c)
                  \-> BRICK-64 MicroVM (brickvm.c): guests reach the model only via SYS_INFER + CAP_INFER + token budget

## Build and test
    make          # hardened build: PIE, full RELRO, noexec stack, stack protector, FORTIFY
    make test     # 44 VM tests + 49 LLM/shell tests, numpy reference check, shell smoke test

## Use
    ./brick64 --root DIR          # shell: HELP, MODEL LOAD x.b64m, INFER 32 text, VM RUN prog.b64v console,infer, AUDIT ...
    python3 tools/mkmodel.py out.b64m     # SEEDED RANDOM test weights (noise, not language). No dataset is read.

## What is and is not here
- Real: int8 (group 32) decoder-only transformer, RoPE, KV cache, greedy/top-k sampling, byte-fallback tokenizer,
  strict model loader (size cap, CRC, structure, finite-float checks), per-VM token budget, audit log.
- Verified: C logits match an independent float32 numpy implementation to ~5e-6. Clean under ASan/UBSan.
- NOT here: trained weights, a converter from other model formats, GPU, 6502 mode, networking, fuzzing, external review.
- Size policy: model file <= 8 MB, dim <= 256, <= 8 layers, vocab <= 2048, context <= 256. This runs tiny models.
  It cannot load a multi-billion-parameter model; that would need new limits, mmap loading and a faster matmul.

## exhume_skills/
Python package supplied by the user: structured copies of the Exhume Claude skill prompts
(source: https://github.com/abedegno/Exhume, MIT). It only embeds text (`list_skills()`, `get_skill(name)`);
it is not wired into the C code and has no network, subprocess or file-deletion calls.
