CC ?= cc
CFLAGS ?= -O2 -g -Wall -Wextra -Wpedantic -std=c11
CPPFLAGS += -Iinclude
MAC_LIBS = -framework IOKit -framework CoreFoundation

CORE_SRC = src/s5l.c src/zip.c src/inflate.c src/sha256.c src/crc32.c \
           src/plist.c src/ipsw.c src/util.c
CLI_SRC = src/main.c src/scsi_macos.c $(CORE_SRC)
BIN = ipod-shuffle-restore
TEST_BIN = tests/test_core
IPSW ?=

.PHONY: all cli test test-full app dmg clean

all: cli test

cli: $(BIN)

$(BIN): $(CLI_SRC) include/isr.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(CLI_SRC) $(MAC_LIBS)

$(TEST_BIN): tests/test_core.c $(CORE_SRC) include/isr.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ tests/test_core.c $(CORE_SRC)

test: $(TEST_BIN)
	./$(TEST_BIN) tests/fixtures/sample.zip

# Optional: make test-full IPSW=/path/to/iPod_134.1.0.1.ipsw
test-full: $(TEST_BIN)
	./$(TEST_BIN) tests/fixtures/sample.zip $(IPSW)

app:
	./scripts/build_app.sh

dmg: app

clean:
	rm -f $(BIN) $(TEST_BIN)
	rm -rf build dist
