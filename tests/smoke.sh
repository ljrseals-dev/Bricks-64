#!/bin/sh
# End-to-end smoke test of the shell: model manager, inference, and a guest VM that calls the model.
set -e
EXE=./brick64
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cp tests/tiny.b64m "$T/"
python3 - "$T" <<'PY'
import struct, sys
T = sys.argv[1]
def ins(op, a, imm): return bytes([op, a, imm & 255, imm >> 8])
def image(code, data, bss):
    return b"B64V" + struct.pack("<HHHHH", 0x0800, len(code), len(data), bss, 0x0800) + code + data
# guest: ask the model about "HI", then print the reply on the console
code = b"".join([ins(1,0,0x0900), ins(1,1,2), ins(1,2,0x0910), ins(1,3,32), ins(9,0,6),
                 ins(6,1,0), ins(1,0,0x0910), ins(9,0,2), ins(9,0,0)])
open(T + "/ask.b64v", "wb").write(image(code, b"HI" + bytes(14), 32))
PY
OUT=$(printf '%s\n' \
  'SYSTEM INFO' 'MODEL LOAD tiny.b64m' 'MODEL INFO' 'TOKENIZER INFO' 'ENCODE hello' \
  'INFER 8 Hello there' 'MODEL LOAD ../tiny.b64m' 'SET BUDGET 100' \
  'VM RUN ask.b64v console,infer' 'AUDIT' 'VM RUN ask.b64v console' 'VM RUN ask.b64v console,net' \
  'SECURITY STATUS' 'RESET' 'MODEL INFO' 'EXIT' | $EXE --root "$T" 2>&1)
check() { echo "$OUT" | grep -q -- "$1" && echo "  PASS $2" || { echo "  FAIL $2"; echo "$OUT"; exit 1; }; }
echo "shell smoke test"
check 'BRICK64 LLM OS 0.1.0'            'banner / SYSTEM INFO'
check 'MODEL LOADED: tiny.b64m'         'MODEL LOAD'
check 'dim 64 hidden 128 layers 2'      'MODEL INFO'
check 'tokens charged'                  'INFER prints usage'
check '?BAD FILE NAME'                  'path traversal rejected by the shell'
check 'STATE=HALT FAULT=NONE'           'guest with infer cap runs to HALT'
check 'FAULT=SYSCALL-DENIED'            'guest without infer cap is denied'
check '?BAD CAPABILITY LIST'            'net is not grantable from the shell'
check 'INFER  info='                    'audit shows the inference call'
check 'no dataset reader'               'SECURITY STATUS states no datasets'
check 'NO MODEL LOADED'                 'RESET unloads the model'
echo "shell smoke test OK"
