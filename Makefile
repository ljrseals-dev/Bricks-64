CC      ?= cc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wformat=2 -Wformat-security -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS ?= -pie -Wl,-z,relro,-z,now,-z,noexecstack
all: brick64
brick64: brickllm.c brickvm.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ brickllm.c -lm
brickvm: brickvm.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ brickvm.c
tests/tiny.b64m: tools/mkmodel.py
	python3 tools/mkmodel.py $@
test: brick64 tests/tiny.b64m
	./brick64 --selftest tests/tiny.b64m
	python3 tests/check_logits.py ./brick64 tests/tiny.b64m
	sh tests/smoke.sh
clean:
	rm -f brick64 brickvm
