CC ?= cc
PKG_CONFIG ?= pkg-config
CPPFLAGS += -Iinclude $(shell $(PKG_CONFIG) --cflags ncursesw sqlite3 libcurl json-c libsecret-1 openssl)
CFLAGS ?= -O2
CFLAGS += -std=c17 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2
LDFLAGS ?=
LDLIBS ?= $(shell $(PKG_CONFIG) --libs ncursesw sqlite3 libcurl json-c libsecret-1 openssl)
LDLIBS += -pthread
TARGET := build/mailcli
SOURCES := src/main.c src/cli.c src/ui.c src/application.c src/storage.c src/provider.c src/network.c src/oauth.c src/i18n.c
OBJECTS := $(SOURCES:src/%.c=build/%.o)
DEPFILES := $(OBJECTS:.o=.d)
TEST_TARGET := build/test_storage
TEST_CLI_TARGET := build/test_cli_offline
TEST_TUI_TARGET := build/test_tui_offline
TEST_PROTOCOL_TARGET := build/test_protocol_tls
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin

.PHONY: all build clean debug release test integration-test asan-ubsan-test install uninstall benchmark-backup-kdf
all: $(TARGET)
build: $(TARGET)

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

$(TEST_TARGET): tests/unit/test_storage.c tests/unit/test_provider.c tests/unit/test_network.c tests/unit/test_application.c src/application.c src/storage.c src/provider.c src/network.c include/application.h include/storage.h include/provider.h include/network.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DMAILCLI_TESTING $(CFLAGS) -o $@ tests/unit/test_storage.c tests/unit/test_provider.c tests/unit/test_network.c tests/unit/test_application.c src/application.c src/storage.c src/provider.c src/network.c $(LDLIBS)

$(TEST_CLI_TARGET): tests/unit/test_cli_offline.c src/cli.c src/application.c src/storage.c src/provider.c src/network.c src/oauth.c src/i18n.c include/cli.h include/application.h include/storage.h include/provider.h include/network.h include/oauth.h include/i18n.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/unit/test_cli_offline.c src/cli.c src/application.c src/storage.c src/provider.c src/network.c src/oauth.c src/i18n.c $(LDLIBS) -lutil \
		-Wl,--wrap=oauth_login_mode_load -Wl,--wrap=oauth_password_load \
		-Wl,--wrap=oauth_has_refresh_token -Wl,--wrap=oauth_authorize_with_client_secret \
		-Wl,--wrap=oauth_login_mode_store -Wl,--wrap=oauth_credential_export \
		-Wl,--wrap=oauth_credential_import -Wl,--wrap=oauth_forget \
		-Wl,--wrap=network_imap_authenticate \
		-Wl,--wrap=network_imap_fetch_mailbox_cached

$(TEST_TUI_TARGET): tests/unit/test_tui_offline.c src/ui.c src/cli.c src/application.c src/storage.c src/provider.c src/network.c src/oauth.c src/i18n.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/unit/test_tui_offline.c src/cli.c src/application.c src/storage.c src/provider.c src/network.c src/oauth.c src/i18n.c $(LDLIBS) -lutil \
		-Wl,--wrap=oauth_login_mode_load -Wl,--wrap=oauth_password_load \
		-Wl,--wrap=oauth_has_refresh_token -Wl,--wrap=oauth_authorize \
		-Wl,--wrap=network_imap_authenticate -Wl,--wrap=network_imap_fetch_mailbox_cached_cancelable

$(TEST_PROTOCOL_TARGET): tests/integration/test_protocol_tls.c src/provider.c src/network.c include/network.h include/provider.h include/storage.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DMAILCLI_PROTOCOL_TESTING $(CFLAGS) -o $@ tests/integration/test_protocol_tls.c src/provider.c src/network.c $(LDLIBS)

build/benchmark_backup_kdf: tests/benchmark/backup_kdf.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $< $(LDLIBS)

benchmark-backup-kdf: build/benchmark_backup_kdf
	./build/benchmark_backup_kdf

test: $(TEST_TARGET) $(TEST_CLI_TARGET) $(TEST_TUI_TARGET) $(TARGET)
	./$(TEST_TARGET)
	./$(TEST_CLI_TARGET)
	./$(TEST_TUI_TARGET)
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

integration-test: $(TEST_PROTOCOL_TARGET)
	@./$(TEST_PROTOCOL_TARGET); result=$$?; \
	if [ $$result -eq 77 ]; then \
		echo "Protocol integration tests skipped: loopback sockets are unavailable"; \
	elif [ $$result -ne 0 ]; then \
		exit $$result; \
	fi

asan-ubsan-test: CFLAGS := -O1 -g3 -std=c17 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2 -fsanitize=address,undefined -fno-omit-frame-pointer
asan-ubsan-test: LDFLAGS += -fsanitize=address,undefined
asan-ubsan-test: clean test

install: $(TARGET)
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 0755 "$(TARGET)" "$(DESTDIR)$(BINDIR)/mailcli"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/mailcli"

clean:
	rm -rf build
