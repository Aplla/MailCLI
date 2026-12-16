CC ?= cc
PKG_CONFIG ?= pkg-config
CPPFLAGS += -Iinclude $(shell $(PKG_CONFIG) --cflags ncursesw sqlcipher libcurl glib-2.0 json-c libsecret-1 libxml-2.0 openssl)
CFLAGS ?= -O2
CFLAGS += -std=c17 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2
LDFLAGS ?=
LDLIBS ?= $(shell $(PKG_CONFIG) --libs ncursesw sqlcipher libcurl glib-2.0 json-c libsecret-1 libxml-2.0 openssl)
LDLIBS += -pthread
TARGET := build/mailcli
SOURCES := src/main.c src/cli.c src/backup.c src/cli_output.c src/ui.c src/mail_tasks.c src/mail_session.c src/auth_task.c src/task_queue.c src/application.c src/mailbox_service.c src/storage.c src/provider.c src/network.c src/imap.c src/smtp.c src/mime.c src/oauth.c src/i18n.c
OBJECTS := $(SOURCES:src/%.c=build/%.o)
DEPFILES := $(OBJECTS:.o=.d)
TEST_TARGET := build/test_storage
TEST_CLI_TARGET := build/test_cli_offline
TEST_TUI_TARGET := build/test_tui_offline
TEST_PROTOCOL_TARGET := build/test_protocol_tls
TEST_OUTPUT_TARGET := build/test_cli_output
TEST_AUTH_TARGET := build/test_auth_task
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
MANDIR ?= $(PREFIX)/share/man
DOCDIR ?= $(PREFIX)/share/doc/mailcli
PYTHON ?= python3
ALLOW_PROTOCOL_SKIP ?= 0
FUZZ_CC ?= clang

.PHONY: all build clean debug release test integration-test asan-ubsan-test install uninstall benchmark-backup-kdf dist package package-deb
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

$(TEST_TARGET): tests/unit/test_storage.c tests/unit/test_storage_failures.c tests/unit/test_provider.c tests/unit/test_network.c tests/unit/test_application.c src/application.c src/mailbox_service.c src/storage.c src/provider.c src/network.c src/imap.c src/smtp.c src/mime.c src/i18n.c include/application.h include/storage.h include/provider.h include/network.h include/i18n.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DMAILCLI_TESTING $(CFLAGS) -o $@ tests/unit/test_storage.c tests/unit/test_storage_failures.c tests/unit/test_provider.c tests/unit/test_network.c tests/unit/test_application.c src/application.c src/mailbox_service.c src/storage.c src/provider.c src/network.c src/imap.c src/smtp.c src/mime.c src/i18n.c $(LDLIBS)

$(TEST_CLI_TARGET): tests/unit/test_cli_offline.c src/cli.c src/backup.c src/cli_output.c src/auth_task.c src/task_queue.c src/application.c src/mailbox_service.c src/storage.c src/provider.c src/network.c src/imap.c src/smtp.c src/mime.c src/oauth.c src/i18n.c include/cli.h include/cli_output.h include/version.h include/application.h include/storage.h include/provider.h include/network.h include/oauth.h include/i18n.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DMAILCLI_TESTING $(CFLAGS) -o $@ tests/unit/test_cli_offline.c src/cli.c src/backup.c src/cli_output.c src/auth_task.c src/task_queue.c src/application.c src/mailbox_service.c src/storage.c src/provider.c src/network.c src/imap.c src/smtp.c src/mime.c src/oauth.c src/i18n.c $(LDLIBS) -lutil \
		-Wl,--wrap=oauth_login_mode_load -Wl,--wrap=oauth_password_load \
		-Wl,--wrap=oauth_has_refresh_token -Wl,--wrap=oauth_authorize_with_client_secret \
		-Wl,--wrap=oauth_login_mode_store -Wl,--wrap=oauth_credential_export \
		-Wl,--wrap=oauth_credential_import -Wl,--wrap=oauth_forget \
		-Wl,--wrap=network_imap_authenticate \
		-Wl,--wrap=network_imap_list_mailboxes_cancelable \
		-Wl,--wrap=network_imap_find_sent_mailbox \
		-Wl,--wrap=network_imap_sync_checkpoint_modseq -Wl,--wrap=network_smtp_send_with_copy

$(TEST_TUI_TARGET): include/version.h include/cli_output.h include/auth_task.h include/oauth.h include/network.h include/application.h tests/unit/test_tui_offline.c src/ui.c src/mail_tasks.c src/mail_session.c src/cli.c src/backup.c src/cli_output.c src/auth_task.c src/task_queue.c src/application.c src/mailbox_service.c src/storage.c src/provider.c src/network.c src/imap.c src/smtp.c src/mime.c src/oauth.c src/i18n.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DMAILCLI_TESTING $(CFLAGS) -o $@ tests/unit/test_tui_offline.c src/mail_tasks.c src/mail_session.c src/cli.c src/backup.c src/cli_output.c src/auth_task.c src/task_queue.c src/application.c src/mailbox_service.c src/storage.c src/provider.c src/network.c src/imap.c src/smtp.c src/mime.c src/oauth.c src/i18n.c $(LDLIBS) -lutil \
		-Wl,--wrap=oauth_login_mode_load -Wl,--wrap=oauth_password_load \
		-Wl,--wrap=oauth_has_refresh_token -Wl,--wrap=oauth_authorize \
		-Wl,--wrap=network_imap_authenticate -Wl,--wrap=network_imap_authenticate_cancelable -Wl,--wrap=mail_application_apply_action_cancelable -Wl,--wrap=network_imap_fetch_message_full_cancelable -Wl,--wrap=network_imap_search_mailbox_cancelable -Wl,--wrap=network_imap_download_attachments_cancelable -Wl,--wrap=network_imap_export_message_eml_cancelable -Wl,--wrap=network_imap_sync_checkpoint_modseq -Wl,--wrap=network_smtp_send_with_copy

$(TEST_PROTOCOL_TARGET): tests/integration/oauth_mock.h tests/integration/test_protocol_tls.c src/provider.c src/network.c src/imap.c src/smtp.c src/mime.c src/oauth.c src/i18n.c include/oauth.h include/network.h include/provider.h include/storage.h include/i18n.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DMAILCLI_PROTOCOL_TESTING -DMAILCLI_OAUTH_TESTING $(CFLAGS) -o $@ tests/integration/test_protocol_tls.c src/provider.c src/network.c src/imap.c src/smtp.c src/mime.c src/oauth.c src/i18n.c $(LDLIBS) -Wl,--wrap=secret_password_lookup_sync -Wl,--wrap=secret_password_store_sync

build/benchmark_backup_kdf: tests/benchmark/backup_kdf.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $< $(LDLIBS)

benchmark-backup-kdf: build/benchmark_backup_kdf
	./build/benchmark_backup_kdf

$(TEST_OUTPUT_TARGET): tests/unit/test_cli_output.c src/cli_output.c src/i18n.c include/cli_output.h include/i18n.h include/version.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/unit/test_cli_output.c src/cli_output.c src/i18n.c $(LDLIBS)

$(TEST_AUTH_TARGET): tests/unit/test_auth_task.c src/auth_task.c src/task_queue.c src/oauth.c src/network.c src/imap.c src/smtp.c src/mime.c src/provider.c src/i18n.c include/auth_task.h include/oauth.h include/network.h include/i18n.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -DMAILCLI_OAUTH_TESTING $(CFLAGS) -o $@ tests/unit/test_auth_task.c src/auth_task.c src/task_queue.c src/oauth.c src/network.c src/imap.c src/smtp.c src/mime.c src/provider.c src/i18n.c $(LDLIBS) \
		-Wl,--wrap=oauth_authorize_ex -Wl,--wrap=network_imap_authenticate_cancelable

test: build/test_task_queue $(TEST_TARGET) $(TEST_CLI_TARGET) $(TEST_TUI_TARGET) $(TEST_OUTPUT_TARGET) $(TEST_AUTH_TARGET) $(TARGET)
	$(PYTHON) tests/unit/test_i18n_catalog.py
	./build/test_task_queue
	./$(TEST_TARGET)
	./$(TEST_CLI_TARGET)
	./$(TEST_TUI_TARGET)
	./$(TEST_OUTPUT_TARGET)
	./$(TEST_AUTH_TARGET)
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
	if [ $$result -eq 77 ] && [ "$(ALLOW_PROTOCOL_SKIP)" = 1 ]; then \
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
	install -d "$(DESTDIR)$(MANDIR)/man1" "$(DESTDIR)$(DOCDIR)"
	install -m 0644 packaging/mailcli.1 "$(DESTDIR)$(MANDIR)/man1/mailcli.1"
	install -m 0644 LICENSE CHANGELOG.md README.md docs/*.md "$(DESTDIR)$(DOCDIR)/"

dist:
	$(PYTHON) scripts/package.py source

package: $(TARGET)
	$(PYTHON) scripts/package.py binary

package-deb: $(TARGET)
	$(PYTHON) scripts/package_deb.py

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/mailcli"
	rm -f "$(DESTDIR)$(MANDIR)/man1/mailcli.1"
	@for file in LICENSE CHANGELOG.md README.md docs/*.md; do \
		rm -f "$(DESTDIR)$(DOCDIR)/$${file##*/}"; \
	done

clean:
	rm -rf build

# Keep fuzz instrumentation separate from the application build.
build/fuzz_mime: tests/fuzz/mime_fuzz.c src/mime.c src/network_internal.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -DMAILCLI_FUZZ_STANDALONE -o $@ tests/fuzz/mime_fuzz.c src/mime.c $(LDLIBS)

fuzz-smoke: build/fuzz_mime
	./build/fuzz_mime tests/fixtures/mime/*.eml

fuzz-libfuzzer:
	@mkdir -p build
	$(FUZZ_CC) $(CPPFLAGS) -O1 -g -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -o build/fuzz_mime_libfuzzer tests/fuzz/mime_fuzz.c src/mime.c $(LDLIBS)

protocol-sanitizers:
	$(MAKE) integration-test TEST_PROTOCOL_TARGET=build/test_protocol_sanitized CFLAGS='-O1 -g3 -std=c17 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2 -fsanitize=address,undefined -fno-omit-frame-pointer'

.PHONY: fuzz-smoke fuzz-libfuzzer protocol-sanitizers

build/test_task_queue: tests/unit/test_task_queue.c src/task_queue.c include/task_queue.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/unit/test_task_queue.c src/task_queue.c $(LDLIBS)
