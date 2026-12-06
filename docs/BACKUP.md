# Encrypted configuration backup format

`mailcli config export` writes a binary encrypted backup with mode `0600`, exclusive creation, and no symlink following. New exports use `MCLIBK02`; the importer also accepts the previous `MCLIBK01` format. The plaintext is JSON (`mailcli-config-v1`) and is never written as a temporary file.

All integer fields are unsigned big-endian. Offsets below are zero-based.

## Version 2 (`MCLIBK02`)

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | ASCII magic `MCLIBK02` |
| 8 | 1 | KDF identifier: `0x01` = PBKDF2-HMAC-SHA256 |
| 9 | 4 | PBKDF2 iteration count; exports use 600,000. Import accepts 100,000–2,000,000. |
| 13 | 16 | Random salt from OpenSSL `RAND_bytes` |
| 29 | 12 | Random AES-GCM nonce from OpenSSL `RAND_bytes` |
| 41 | 4 | Ciphertext length, in bytes |
| 45 | 16 | AES-256-GCM authentication tag |
| 61 | variable | Ciphertext; the maximum accepted size is 4 MiB |

The AES-256 key is derived from the backup passphrase using PBKDF2-HMAC-SHA256 and the stored salt/iteration count. The 45 bytes from offsets 0–44 are authenticated as GCM additional authenticated data. The tag authenticates the ciphertext and header together. The importer rejects unknown KDF identifiers, out-of-range work factors, empty/oversized/truncated ciphertext, trailing bytes, and failed authentication before parsing or importing the JSON.

## Version 1 (`MCLIBK01`)

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | ASCII magic `MCLIBK01` |
| 8 | 16 | Salt |
| 24 | 12 | AES-GCM nonce |
| 36 | 16 | Authentication tag |
| 52 | 4 | Ciphertext length, in bytes |
| 56 | variable | Ciphertext |

The legacy format uses PBKDF2-HMAC-SHA256 with 310,000 iterations and authenticates the 8-byte magic as AAD. Version 1 is import-only; new exports always use version 2. Keep an independent copy of the passphrase: the file does not contain a recovery key, and losing the passphrase makes the backup unrecoverable.

## Measuring passphrase derivation cost

Run `make benchmark-backup-kdf` on the target machine. It performs three PBKDF2 runs for the legacy and current work factors using synthetic inputs, then reports the median duration. The benchmark does not open account data or create a backup. Re-run it on lower-powered systems before changing the work factor; preserve the versioned parameters and legacy importer when evolving the format.

Reference run for MailCLI 1.10.7: Intel Core i5-3337U at 1.80 GHz (2 cores/4 threads), x86_64, OpenSSL 4.1.0; median of three runs was 0.217 s at 310,000 iterations and 0.433 s at 600,000 iterations. These are local observations, not a performance guarantee; power state and virtualization can affect the measurement.
