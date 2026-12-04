# Changelog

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
