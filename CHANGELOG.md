# Changelog

## 2.4.6

- Use an ASCII separator between inbox columns when the terminal locale does not support UTF-8.

## 2.4.5

- Avoid emitting Unicode box-drawing characters in the plain non-UTF-8 inbox heading; retain the localized message count in ASCII-compatible output.

## 2.4.4

- Frame human-readable CLI output in UTF-8 environments regardless of redirection; keep non-UTF-8 terminals and machine-readable JSON/CSV plain.
- Cancel encrypted backup export when the credential vault reports an access error instead of silently omitting credentials, and report credential cleanup failures after unsuccessful imports.
- Release SMTP attachment buffers through the shared cleanup path after early errors.
- Encode UTF-8 subjects with RFC 2047 and text bodies as MIME Base64 so SMTP delivery does not depend on 8BITMIME.

## 2.4.0

- Exercise the real master-passphrase key-file path with disposable caches: wrong passphrase, missing key file, interrupted plaintext migration and recovery; document consistent backup and restore of the database, key file and WAL.
- Improve HTML-to-text list, table and preformatted-line rendering; request the full message body when opening a message online because a short cached preview cannot prove completeness.
- Make offline cache limits visible in CLI and TUI, fix scrolled conversation counts and clip narrow-screen help bars; parse message dates without changing the process-wide locale.
- Expose typed JSON data for filter and template lists and the version; prevent unrelated message text that resembles JSON from being treated as structured data.
- Test GCC and Clang on Ubuntu 22.04 and 24.04, verify release checksums and Debian payload, and correct the installed manual's cache-encryption description.

- Complete English, Portuguese, and Spanish translations for CLI and TUI messages, JSON diagnostics, cache and OAuth prompts, and network errors; add automatic catalog and three-language CLI checks.
- Rework the TUI mailbox sidebar as a continuous panel with grouped navigation, clearer selection and account controls anchored at the bottom; align mouse hit testing with the displayed sidebar width.
- Parse HTML message parts with libxml2 and remove leaked conditional-comment markers from plain-text and entity-escaped content; update build and package dependencies without changing the release version.
- Allow native terminal text selection in the message reader and replace line-by-line composition with a multiline editor, draft autosave, and Shift+Enter to send; retain F4 as a terminal compatibility shortcut and F2 for scheduling.
- Apply Unicode frames consistently to human-readable CLI lines, notices, errors, message bodies, and cache-open failures; keep JSON/CSV output unframed for scripts.
- Ask for a MailCLI master passphrase when opening the cache, wrap its random SQLCipher key in a private authenticated `.key` file, and migrate existing Secret Service keys on first access. Keep gnome-keyring optional for legacy keys and OAuth credentials.
- Preserve SQLite `user_version` while exporting plaintext caches to SQLCipher and recover the schema version of encrypted caches already exported without that metadata.

- Report the specific Secret Service, missing-key, filesystem, or SQLCipher migration error when the encrypted cache cannot be opened, without falling back to plaintext.

- Remove invisible HTML formatting controls from converted message bodies while preserving emoji joiners, decode common HTML symbols, and wrap displayed message text at word boundaries.
- Improve message reading hierarchy with a prominent subject, aligned sender/date fields, a divider, and a wider body margin.

- Refine the TUI inbox layout with a narrower sidebar, cleaner sender labels, less crowded message rows, compact cache markers, and shorter status/help bars.

## 2.3.0

- Add local FTS5 search over cached sender, subject, date, and available body text; expose typed JSON arrays for account, contact, folder, inbox, and search results.
- Encrypt the SQLite cache, FTS5 index, WAL, and journals with SQLCipher; keep a random per-database key in Secret Service and migrate plaintext databases through an atomic encrypted export.
- Discover the Sent mailbox through IMAP SPECIAL-USE with standard LIST fallback, including modified UTF-7 mailbox names.
- Add Arch PKGBUILD metadata and a local Debian package target; release CI builds the Debian artifact while signing and publication remain a separate release operation.
- Persist HIGHESTMODSEQ and use CONDSTORE CHANGEDSINCE for existing message flags when advertised; fall back to full flag fetch when unsupported or rejected. QRESYNC/VANISHED remains unsupported.
- Validate cache encryption/migration, FTS, CONDSTORE fallback, sent-folder discovery, typed JSON, package manifests, and source distribution with local tests.

## 2.2.0

- Extract mailbox synchronization, search, read and cache operations into a shared service used by CLI and TUI; extract encrypted backup processing into a UI-independent service.
- Replace per-operation TUI/auth pthread creation with a bounded FIFO worker pool, explicit payload ownership, cancellation, stale-context checks and orderly shutdown.
- Split network transport, IMAP, SMTP and MIME implementation behind a private internal interface.
- Store UIDNEXT checkpoints per mailbox and discover newly allocated UIDs from that checkpoint while reconciling mailbox membership, removals and flags; retain full search fallback when UIDNEXT is absent or UIDVALIDITY changes.
- Evaluate GMime and libetpan integration tradeoffs, expand malformed MIME fixtures, and add deterministic mutation smoke tests plus an optional libFuzzer target.
- Extend local TLS tests for STARTTLS, XOAUTH2, OAuth refresh/rotation, device-code flow, browser PKCE, invalid state and credential-vault failure.
- Exercise active worker cancellation and stale results, SQLite contention, SQLITE_FULL, interrupted writes and transactional migration recovery.
- Require protocol integration to run in CI, add protocol ASan/UBSan and MIME mutation jobs, and validate source packaging/staged installation on the Arch Linux build environment.
- Upgrade SQLite schema to 13 with transactional UIDNEXT migration; encrypted backup formats remain compatible.

## 2.1.0

- Bound remote IMAP search to four concurrent header responses, with a 2 MiB response limit and a 16 MiB aggregate buffer-capacity budget; release buffers between batches.
- Reject incomplete searches and synchronization snapshots instead of publishing partial message lists. Preserve the previous cache and distinguish incomplete synchronization from complete results and other errors.
- Reject missing or malformed IMAP SEARCH results instead of interpreting them as an empty mailbox or a truncated UID list.
- Report incomplete synchronization in CLI/TUI; retain the CLI's explicit cached fallback when a local copy exists, and return failure when it does not.
- Add simulated TLS coverage for multiple batches, response/budget limits, injected allocation failures, rejected/disconnected FETCH, malformed SEARCH, and UIDVALIDITY changes; test cache preservation in both interfaces.
- Complete cooperative cancellation for remote search, message bodies, attachments, EML export and message actions; stop remaining UIDs after cancellation and join workers before clearing state.
- Run IMAP authentication and OAuth authorization/renewal in an owned worker, with a responsive modal TUI for progress, resize, cancellation and confirmation codes; keep ncurses and SQLite out of the worker.
- Make OAuth HTTP requests, callback waits, device polling and credential-service calls cancelable; derive token renewal deadlines from `expires_in` with a safety margin and conservative fallback.
- Invalidate access tokens after recognized authentication rejections for subsequent renewal without automatically repeating sends/actions. Fix device-code notices reading JSON strings after freeing their owner.
- Test worker lifecycle, cancellation during live TLS transfers/HTTP token requests, OAuth timeout/expiry, confirmation-code cancellation, TUI escape/resize and cancellation between message actions.

## 2.0.0

- Add a common `--json` result envelope for CLI commands, bounded in-memory output capture, normalized exit codes and noninteractive authentication behavior.
- Expose per-message cache availability in CLI/TUI and CSV/JSON exports; document retention, plaintext local data and the evaluated threat/key model for future optional encryption.
- Add per-account `sent-folder` preferences and optional IMAP APPEND of the exact MIME message after SMTP acceptance, with TLS/CA validation and cancellation.
- Distinguish accepted SMTP delivery from unconfirmed Sent copies (CLI exit 3); remove accepted scheduled sends and surface schedule/watch failures without automatically resending.
- Add source/binary tarballs with SHA-256, deterministic packaging, staged installation of manuals/docs, and a release-artifact workflow; correct installation instructions in all READMEs.
- Centralize the program/package version in `include/version.h`; retain SQLite schema 12 and existing backup compatibility.
- Test JSON encoding/large concurrent streams, cache status, CLI/TUI send bookkeeping, local TLS APPEND failures and clean source-package builds.
- Compatibility: CSV adds `body_availability`; JSON list records add cache metadata. See [release notes](docs/RELEASE_2.0.0.md) for retained P2 limitations and scripting changes.

## 1.10.8

- Extract shared application use cases for SMTP sending, mailbox listing, and message actions; use them from CLI and TUI.
- Keep SMTP composition responsive by returning to the TUI event loop while sends run in the background; process contacts, drafts, scheduled-send records, and notices on the UI thread.
- Run remote mailbox listing in a cancelable worker and cancel/join mailbox-list and SMTP tasks during shutdown.
- Add cancelable SMTP and mailbox-list network APIs and validation tests for the shared application boundary.

## 1.10.7

- Validate MIME boundary placement and Base64/quoted-printable data; reject unsupported transfer encodings instead of silently truncating or copying them.
- Preserve binary attachment bytes, including embedded NUL and terminal CR/LF, and add simulated IMAP coverage for boundary-like payload data.
- Add simulated IMAP/SMTP timeout and malformed-response tests while keeping production timeout values unchanged.
- Document MIME support limits and the byte-level encrypted backup formats; add a synthetic PBKDF2 benchmark and record its reference measurement.

## 1.10.6

- Exercise SMTP message delivery against the local TLS server, including successful delivery and explicit recipient/DATA rejection.
- Verify the transmitted message headers, normalized body, multipart attachment headers, and Base64 attachment content.

## 1.10.5

- Process the first MIME part in multipart bodies and attachment lists instead of skipping to the following boundary.
- Propagate attachment write failures and remove files created by the same download operation when any attachment fails.
- Extend the local IMAP/TLS integration server to verify multipart attachment downloads and rollback when a destination filename already exists.

## 1.10.4

- Treat protocol integration tests that return 77 because loopback sockets are unavailable as skipped, while preserving failures for other nonzero results.
- Export EML messages from the TUI in a background worker and report completion or failure without blocking navigation.

## 1.10.3

- Run manual SMTP sends from the TUI composition flow in a worker and show progress while waiting for the result.
- Keep contact and draft updates on the UI thread after delivery succeeds or fails.

## 1.10.2

- Download message attachments in a background worker while leaving the message view interactive.
- Report download completion or failure in the TUI after the worker finishes.

## 1.10.1

- Run batch IMAP message actions in a worker instead of blocking the TUI for each message.
- Apply successful per-message results to the local view and cache after the worker completes.

## 1.10

- Run single-message IMAP actions in a worker and apply successful changes to the UI cache on the main thread.
- Prevent conflicting refresh, search, and message-action operations from running at the same time.

## 1.9

- Fetch full message bodies in a worker while keeping rendering, cache updates, and SQLite writes on the TUI thread.
- Show cached content while refreshing and discard worker-owned results when the message view closes.

## 1.8

- Run TUI remote IMAP searches in a background worker and apply results on the UI thread.
- Discard stale results when the account, mailbox, or search query changes.

## 1.7

- Bound MIME multipart boundary and separator searches to the supplied payload lengths, including attachment parsing.
- Add valid and malformed MIME fixture coverage using buffers without NUL terminators.
- Reject HTML conversion lengths that cannot be represented by GLib's signed length parameter.

## 1.6

- Add unit coverage for IMAP response-size limits and shared buffer-budget rejection.
- Add a simulated oversized `FETCH FLAGS` response that must fail without returning partial messages.

## 1.5

- Keep remotely refreshed read/starred flags when a later cached-message header fetch fails.
- Add simulated IMAP coverage for read/unread and starred/unstarred flag refresh.

## 1.4

- Added offline inbox access in the CLI and TUI.
- Refresh cached read and starred flags during synchronization.
- Bound IMAP synchronization response and batch memory use.
- Coordinate cancellation and shutdown of the inbox background sync thread.
- Introduced a versioned encrypted backup format while retaining legacy import.
- Expanded MIME fixtures and support for RFC 2231 attachment filenames.
- Separated building from installation and added CI workflows for GCC, Clang, sanitizers, and local protocol tests.

### Known validation limits

- Local IMAP/SMTP integration tests require loopback sockets, which are unavailable in some restricted environments; the CI job runs these tests on GitHub-hosted runners.
- MIME handling remains a limited in-project parser and is not full MIME conformance.
