CC ?= cc
PKG_CONFIG ?= pkg-config
CPPFLAGS += -Iinclude $(shell $(PKG_CONFIG) --cflags ncursesw sqlite3 libcurl json-c libsecret-1 openssl)
CFLAGS ?= -O2
CFLAGS += -std=c17 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2
LDFLAGS ?=
LDLIBS ?= $(shell $(PKG_CONFIG) --libs ncursesw sqlite3 libcurl json-c libsecret-1 openssl)
LDLIBS += -pthread
TARGET := build/mailcli
SOURCES := src/main.c src/cli.c src/ui.c src/storage.c src/provider.c src/network.c src/oauth.c src/i18n.c
OBJECTS := $(SOURCES:src/%.c=build/%.o)
DEPFILES := $(OBJECTS:.o=.d)
TEST_TARGET := build/test_storage
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin

.PHONY: all clean debug release test install uninstall
all: install

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -MF $(@:.o=.d) -c -o $@ $<

-include $(DEPFILES)

debug: CFLAGS := -O0 -g3 -std=c17 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2 -fsanitize=address,undefined
debug: LDFLAGS += -fsanitize=address,undefined
debug: clean $(TARGET)

release: CFLAGS := -O2 -DNDEBUG -std=c17 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2
release: clean $(TARGET)

$(TEST_TARGET): tests/unit/test_storage.c tests/unit/test_provider.c tests/unit/test_network.c src/storage.c src/provider.c src/network.c include/storage.h include/provider.h include/network.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/unit/test_storage.c tests/unit/test_provider.c tests/unit/test_network.c src/storage.c src/provider.c src/network.c $(LDLIBS)

test: $(TEST_TARGET) $(TARGET)
	./$(TEST_TARGET)
	./$(TARGET) --help >/dev/null
	./$(TARGET) -h >/dev/null
	./$(TARGET) --version >/dev/null
	./$(TARGET) accounts --help >/dev/null
	./$(TARGET) account-add --help >/dev/null
	./$(TARGET) oauth-client --help >/dev/null
	./$(TARGET) login --help >/dev/null
	./$(TARGET) folders --help >/dev/null
	./$(TARGET) contacts --help >/dev/null
	./$(TARGET) inbox --help >/dev/null
	./$(TARGET) search --help >/dev/null
	./$(TARGET) read --help >/dev/null
	./$(TARGET) act --help >/dev/null
	./$(TARGET) attachments --help >/dev/null
	./$(TARGET) send --help >/dev/null
	./$(TARGET) reply --help >/dev/null
	./$(TARGET) forward --help >/dev/null
	./$(TARGET) draft --help >/dev/null

install: $(TARGET)
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 0755 "$(TARGET)" "$(DESTDIR)$(BINDIR)/mailcli"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/mailcli"

clean:
	rm -rf build
