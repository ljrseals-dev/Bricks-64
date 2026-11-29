# BRICK-64 / C64-DOS
# Builds on Linux and macOS (Apple Silicon & Intel)

CC      = cc
CFLAGS  = -Wall -Wextra -O2 -std=c99
TARGET  = c64dos
SRC     = src/c64dos.c

.PHONY: all clean demo install python-demo

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $(TARGET) $(SRC)

demo: $(TARGET)
	./$(TARGET) --demo

clean:
	rm -f $(TARGET)

install: $(TARGET)
	install -m 755 $(TARGET) /usr/local/bin/$(TARGET)

# Python fallback (works everywhere, including macOS)
python-demo:
	python3 src/c64dos.py --demo
