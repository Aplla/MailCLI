# MIME support and limits

MailCLI includes a bounded, in-process MIME reader for displaying text and saving attachments. It is intentionally a small subset parser; it is not a complete RFC 2045/2046/2231 implementation.

For this release, `pkg-config` checks in the build environment found no GMime 3.x/2.6 or libetpan development package. To avoid introducing a dependency that is unavailable to the current build and deployment setup, the project retains this bounded subset and documents unsupported input explicitly. Re-evaluate a mature parser before adding more MIME features.

| Part or encoding | Current behavior |
| --- | --- |
| `text/plain` | Displayed; UTF-8 and US-ASCII are accepted directly; other named charsets are converted with GLib when supported, with the original decoded bytes used if conversion fails. |
| `text/html` | A small HTML-to-text converter handles common block tags, a limited entity set, and removes `head`, `style`, and `script` content. Used when no usable plain-text alternative is available. |
| `multipart/*` | Recurses through parts up to 8 levels. Boundary markers must occur at line starts and have a valid line-ending/closing suffix. |
| `7bit`, `8bit`, `binary` | Copied as-is within the input's existing size limits. |
| `base64` | Ignores MIME whitespace; requires complete, correctly padded quartets and rejects invalid characters or output overflow. |
| `quoted-printable` | Decodes hex escapes and soft line breaks; malformed escapes and output overflow are rejected. |
| Attachment names | Basic disposition/content-type parameters and RFC 2231 encoded/continued names are supported and sanitized before file creation. |

Unknown transfer encodings, malformed Base64/quoted-printable data, incomplete multipart bodies, and unsupported text encodings are not fully decoded. For malformed encoded text, display extraction returns no body; attachment download fails rather than writing a silently truncated file. A message body is bounded by the existing IMAP response limits. Each saved attachment is limited to 10 MiB decoded data; the complete fetched message is limited to 14 MiB.

The parser does not currently implement all RFC 2231 parameter combinations, RFC 2047 encoded words in arbitrary MIME header fields, `message/rfc822` semantics, binary-to-text charset conversion, or full HTML rendering. These cases should be treated as unsupported/limited, not as a claim of full MIME conformance. The test corpus is under `tests/fixtures/mime/`; the simulated IMAP TLS test also exercises binary attachment bytes and boundary-like text.
