<div align="center">

# MailCLI

### Email in your terminal, with a command line and an interactive interface

![C17](https://img.shields.io/badge/C-C17-A8B9CC?logo=c&logoColor=white)
![IMAP](https://img.shields.io/badge/incoming-IMAP-246BCE)
![SMTP](https://img.shields.io/badge/outgoing-SMTP-0B7285)
![Version](https://img.shields.io/badge/version-2.4.0-2F9E44)

[English](README.md) · [Português](README.pt-BR.md) · [Español](README.es.md)

[Getting started](#getting-started) · [Features](#features) · [Commands](#key-commands) · [TUI](#interactive-interface) · [Security](#security-and-privacy) · [Documentation](#documentation)

</div>

---

## About

MailCLI is an email client for Linux, written in C17. It provides an interactive terminal interface (TUI) and commands to read, organize, and send messages. The installed executable is named `mailcli`.

The program connects to IMAP and SMTP servers, keeps a local cache for reading and synchronization, and supports provider passwords or OAuth, depending on the account. The interface and program messages are available in English, Portuguese, and Spanish. English is the default language.

## Features

| Area | Features |
| --- | --- |
| Accounts | Multiple accounts, server settings, connection checks, and OAuth authentication. |
| Inbox | Primary, Social, Promotions, Updates, Forums, and Purchases categories; filters by sender, subject, date, read status, and flag. |
| Messages | Read, search locally and remotely, reply, forward, flag, archive, and delete messages. |
| Sending | SMTP messages, attachments, drafts, signatures, templates, and scheduled sends. |
| Organization | IMAP folders, recent contacts, conversations, snoozing, and batch operations. |
| Export | CSV/JSON lists, EML messages, and encrypted backups of settings and accounts. |
| Interface | Keyboard and mouse support, multiple accounts, background refresh, and configurable shortcuts. |
| Languages | English (`en_US`), Portuguese (`pt_BR`), and Spanish (`es_ES`) in the CLI and TUI. |

MailCLI 2.4.0 improves encrypted-cache recovery tests, HTML message reading, offline-cache status, TUI navigation and structured CLI output. See the [changelog](CHANGELOG.md#240).

MailCLI 2.2.0 shares mailbox services between CLI and TUI, runs network tasks through a bounded worker queue, and separates IMAP, SMTP and MIME modules. It stores per-mailbox UIDNEXT checkpoints and retains the previous cache when synchronization is incomplete. See the [changelog](CHANGELOG.md#220).

MailCLI 2.0.0 adds a common CLI JSON envelope, visible cache availability, optional per-account IMAP APPEND for Sent copies, and local source/binary packages. A copy failure after SMTP acceptance is reported separately to prevent resending. See [release notes and remaining limitations](docs/RELEASE_2.0.0.md), [JSON scripting](docs/CLI_JSON.md) and [Sent configuration](docs/ENVIADOS.md).

## Project layout

```text
MailCLI/
├── include/             # C module interfaces
├── src/                 # CLI, TUI, storage, networking, and OAuth
├── tests/unit/          # Unit tests
├── docs/                # Guides, architecture, and reviews
├── Makefile             # Build, install, and test targets
├── LICENSE              # GNU GPL v3 or later
└── README.md
```

## Getting started

### Requirements

Linux, a C17 compiler (GCC or Clang), GNU Make, and `pkg-config`. Development dependencies are ncursesw, SQLCipher, libcurl, json-c, OpenSSL, libsecret, and libxml2. An active Secret Service provider such as gnome-keyring is needed to migrate existing cache keys and access saved OAuth credentials.

On Debian and Ubuntu, install the dependencies and build:

```sh
sudo apt update
sudo apt install -y build-essential pkg-config libncurses-dev libsqlcipher-dev \
  libcurl4-openssl-dev libglib2.0-dev libjson-c-dev libssl-dev libsecret-1-dev libxml2-dev

git clone https://github.com/Aplla/MailCLI.git
cd MailCLI
make
make install
```

`make` only builds the program. Run `make install` to install the executable, manual and documentation under `~/.local`; add `~/.local/bin` to your `PATH`. Use `make install PREFIX=/usr/local` for another prefix (which may require administrator privileges). See [distribution and local packages](docs/DISTRIBUICAO.md).

```sh
mailcli --help
mailcli --version
mailcli --tui
```

You can also run the development binary directly: `./build/mailcli --help`.

### First sign-in

Add an account and check the connection. On first authentication, the program prompts for the provider password without displaying it, or starts the OAuth flow:

```sh
mailcli account-add person@gmail.com
mailcli login person@gmail.com
```

Some providers require an app-specific password. To use OAuth, register an application with the provider and associate its client ID with the account:

```sh
mailcli oauth-client person@gmail.com YOUR_CLIENT_ID
mailcli login person@gmail.com --oauth2
```

OAuth flows are available for Gmail, personal Microsoft accounts, and Yandex; each depends on the provider's permissions and policies. See [provider setup](docs/PROVEDORES.md).

## Key commands

| Task | Command |
| --- | --- |
| Show help | `mailcli --help` |
| Open the interactive interface | `mailcli --tui` |
| List, add, or remove accounts | `mailcli accounts` · `mailcli account-add EMAIL` · `mailcli account-remove EMAIL` |
| List folders and contacts | `mailcli folders EMAIL` · `mailcli contacts EMAIL` |
| View the Primary inbox | `mailcli inbox EMAIL -m` |
| Filter by category | `mailcli inbox EMAIL -s` (Social), `-o` (Promotions), `-u` (Updates), `-f` (Forums) |
| Search messages | `mailcli search EMAIL TERM` |
| Read or change a message | `mailcli read EMAIL UID` · `mailcli act EMAIL UID ACTION` |
| Send a message | `mailcli send EMAIL --to RECIPIENT --subject "Subject" --body "Text"` |
| Reply or forward | `mailcli reply EMAIL UID --body "Thanks for your message."` · `mailcli forward EMAIL UID RECIPIENT --body "See below."` |
| Download attachments or export EML | `mailcli attachments EMAIL UID` · `mailcli export EMAIL UID` |
| Change the language | `mailcli -l en_US` · `mailcli -l pt_BR` · `mailcli -l es_ES` |

`mailcli inbox EMAIL` shows the Primary category by default. Select Purchases with `--category compras`. For command options and examples, run `mailcli COMMAND --help` or read the [usage guide](docs/UTILIZACAO.md).

## Interactive interface

Start the TUI with `mailcli --tui`. Select an account with the arrow keys and Enter; press `O` to open its local cache offline, or `A` to add an account. Offline mode does not authenticate or connect and disables server actions. It lists cached folders and reads up to 300 recent messages per folder; cached bodies are limited to 4 KiB, so this is not a complete mail archive. The sidebar includes folders such as Inbox, Starred, Snoozed, Sent, Drafts, Purchases, Important, Scheduled, Spam, and Trash, depending on what the server provides.

In the inbox, keys `1` through `6` switch between Primary, Social, Promotions, Updates, Forums, and Purchases. Enter opens the selected message; `C` composes a message; `F` selects a folder; `/` filters locally and `G` searches the server. `U` filters unread messages, `V` filters starred messages, `L` refreshes, `M` opens additional features, and `Q` exits. Press `H` to open TUI help; `Esc` closes menus. Leaving an account or exiting signals cancellation to the background inbox sync and waits for its worker to finish.

The TUI also supports mouse navigation. Background synchronization fetches message headers; the full message body is loaded when you open a message. See the [usage and shortcuts guide](docs/UTILIZACAO.md) for more details.

In the message view, drag to select and copy text with your terminal. The composer provides a multiline editor: Enter inserts a line, Shift+Enter sends, F2 schedules, and Esc saves the draft. F4 also sends on terminals that cannot distinguish Shift+Enter from Enter.

## Security and privacy

- IMAP, SMTP, and OAuth connections use TLS with certificate validation.
- Passwords, OAuth secrets, and refresh tokens are stored in the system credential vault when Secret Service is available. Without the vault, OAuth credentials are not persisted in plaintext.
- The local SQLite cache is encrypted with SQLCipher; a MailCLI master passphrase protects its random database key in a private `.key` file. Existing Secret Service keys require one-time access for migration. See [cache security](docs/CACHE_SECURITY.md).
- The database and message cache are stored in `~/.local/share/mailcli/` (or `$XDG_DATA_HOME/mailcli/`) with private permissions. Encryption does not protect data while MailCLI is running; losing the master passphrase or `.key` file prevents cache recovery.
- `mailcli config export` creates an AES-256-GCM encrypted backup protected by its own password. Keep that password safe; it is required to import the backup.
- Do not share the local database, backup files, passwords, or tokens. MailCLI does not send credentials to this repository.

See [providers and limitations](docs/PROVEDORES.md) and the [architecture guide](docs/ARQUITETURA.md) for technical details.

## Development

```sh
make          # Build only
make install  # Install in ~/.local/bin
make test     # Run storage, provider, network, offline CLI/TUI, and help tests
make integration-test # Run local TLS-simulated IMAP/SMTP authentication tests
make asan-ubsan-test # Run tests with AddressSanitizer and UndefinedBehaviorSanitizer
make debug    # Build with debug symbols and sanitizers
make release  # Optimized build without installing
make clean    # Remove generated files
```

Before contributing, read the guides in `docs/`. Describe your changes and tests; never include credentials, personal messages, databases, or backups.

## Documentation

- [Usage and shortcuts](docs/UTILIZACAO.md)
- [Providers and OAuth](docs/PROVEDORES.md)
- [Architecture](docs/ARQUITETURA.md)
- [Email protocols](docs/PROTOCOLOS_EMAIL.md)
- [Technical review](docs/ANALISE_TECNICA.md)
- [Comparative review](docs/ANALISE_COMPARATIVA.md)
- [Market research](docs/PESQUISA_MERCADO.md)

## License

MailCLI is distributed under the GNU General Public License, version 3 or, at your option, any later version. See [LICENSE](LICENSE).

---

<div align="center">
  Email under your control, right in the terminal.
</div>
