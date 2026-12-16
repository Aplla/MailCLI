# MIME support and limits

MailCLI includes a bounded, in-process MIME reader for displaying text and saving attachments. It is intentionally a small subset parser; it is not a complete RFC 2045/2046/2231 implementation.

The integration review compared GMime 3/4 and libetpan. GMime offers a dedicated MIME object model, streaming parser and codec support, but adds GLib-level API/ownership learning, a separate LGPL-2.1-or-later dependency and cross-version API considerations. libetpan covers mail protocols as well as MIME, which would overlap existing libcurl transport and expand the migration surface; it uses a permissive BSD-style license with additional notices. The current Makefile, CI and package manifests do not install either library, and `pkg-config` on the verified Arch Linux host found neither development package. For this release, MailCLI keeps its bounded subset parser to preserve its small dependency and deployment footprint. This is a documented cost decision, not a claim that the parser matches the standards coverage or maturity of either library. Reassess if MIME support grows beyond the listed subset.

| Part or encoding | Current behavior |
| --- | --- |
| `text/plain` | Displayed; UTF-8 and US-ASCII are accepted directly; other named charsets are converted with GLib when supported, with the original decoded bytes used if conversion fails. Outlook-style conditional markers are removed without treating other literal tags as HTML. |
| `text/html` | libxml2 parses the markup, comments, and character entities; a bounded text walker emits readable paragraph, table-row, list-item and preformatted-line breaks and omits `head`, `style`, `script`, `template`, and SVG content. Used when no usable plain-text alternative is available. CSS layout is not rendered. |
| `multipart/*` | Recurses through parts up to 8 levels. Boundary markers must occur at line starts and have a valid line-ending/closing suffix. |
| `7bit`, `8bit`, `binary` | Copied as-is within the input's existing size limits. |
| `base64` | Ignores MIME whitespace; requires complete, correctly padded quartets and rejects invalid characters or output overflow. |
| `quoted-printable` | Decodes hex escapes and soft line breaks; malformed escapes and output overflow are rejected. |
| Attachment names | Basic disposition/content-type parameters and RFC 2231 encoded/continued names are supported and sanitized before file creation. |

Unknown transfer encodings, malformed Base64/quoted-printable data, incomplete multipart bodies, and unsupported text encodings are not fully decoded. For malformed encoded text, display extraction returns no body; attachment download fails rather than writing a silently truncated file. A message body is bounded by the existing IMAP response limits. Each saved attachment is limited to 10 MiB decoded data; the complete fetched message is limited to 14 MiB.

The parser does not currently implement all RFC 2231 parameter combinations, RFC 2047 encoded words in arbitrary MIME header fields, `message/rfc822` semantics, binary-to-text charset conversion, or full HTML rendering. These cases should be treated as unsupported/limited, not as a claim of full MIME conformance. The test corpus is under `tests/fixtures/mime/`; the simulated IMAP TLS test also exercises binary attachment bytes and boundary-like text.

When opening a message online, the TUI requests the full body even when a short
preview is cached. The cache format cannot prove that a preview is complete;
offline reading remains limited to the stored text and its visible availability
marker.

## Corpus and fuzzing

The fixture corpus includes empty and duplicate headers, invalid charset/transfer data, binary NUL bytes, malformed RFC 2231 continuations and multipart nesting beyond the supported depth. `make fuzz-smoke` runs the standalone deterministic mutation harness over fixtures, bounded to 64 KiB per input and fixed 2,000 mutations per fixture. `make fuzz-libfuzzer` builds the same entry point with Clang libFuzzer, AddressSanitizer and UndefinedBehaviorSanitizer; pass a writable corpus directory to the resulting binary. The smoke target checks reproducible basic robustness; sustained fuzz campaigns and saved crash regressions remain maintainer work.
