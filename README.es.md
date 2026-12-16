<div align="center">

# MailCLI

### Correo electrónico en la terminal, con línea de comandos e interfaz interactiva

![C17](https://img.shields.io/badge/C-C17-A8B9CC?logo=c&logoColor=white)
![IMAP](https://img.shields.io/badge/recepción-IMAP-246BCE)
![SMTP](https://img.shields.io/badge/envío-SMTP-0B7285)
![Versión](https://img.shields.io/badge/versión-2.4.0-2F9E44)

[English](README.md) · [Português](README.pt-BR.md) · [Español](README.es.md)

[Primeros pasos](#primeros-pasos) · [Funciones](#funciones) · [Comandos](#comandos-principales) · [TUI](#interfaz-interactiva) · [Seguridad](#seguridad-y-privacidad) · [Documentación](#documentación)

</div>

---

## Acerca del proyecto

MailCLI es un cliente de correo electrónico para Linux, escrito en C17. Ofrece una interfaz interactiva de terminal (TUI) y comandos para leer, organizar y enviar mensajes. El ejecutable instalado se llama `mailcli`.

El programa se conecta a servidores IMAP y SMTP, mantiene una caché local para leer y sincronizar mensajes, y permite usar la contraseña del proveedor o OAuth, según la cuenta. La interfaz y los mensajes del programa están disponibles en inglés, portugués y español. El inglés es el idioma predeterminado.

## Funciones

| Área | Funciones |
| --- | --- |
| Cuentas | Varias cuentas, configuración de servidores, comprobación de conexión y autenticación OAuth. |
| Bandeja de entrada | Categorías Principal, Social, Promociones, Actualizaciones, Foros y Compras; filtros por remitente, asunto, fecha, lectura y marca. |
| Mensajes | Leer, buscar local y remotamente, responder, reenviar, marcar, archivar y eliminar mensajes. |
| Envío | Mensajes SMTP, archivos adjuntos, borradores, firmas, plantillas y envíos programados. |
| Organización | Carpetas IMAP, contactos recientes, conversaciones, aplazamiento y operaciones por lotes. |
| Exportación | Listas CSV/JSON, mensajes EML y copias cifradas de la configuración y las cuentas. |
| Interfaz | Uso con teclado y ratón, varias cuentas, actualización en segundo plano y atajos configurables. |
| Idiomas | Inglés (`en_US`), portugués (`pt_BR`) y español (`es_ES`) en CLI y TUI. |

MailCLI 2.4.0 mejora las pruebas de recuperación de la caché cifrada, la lectura de mensajes HTML, el estado de la caché sin conexión, la navegación en la TUI y la salida estructurada de la CLI. Consulta el [changelog](CHANGELOG.md#240).

MailCLI 2.2.0 comparte servicios de buzón entre CLI y TUI, ejecuta tareas de red en una cola limitada de workers y separa los módulos IMAP, SMTP y MIME. También mantiene checkpoints UIDNEXT por buzón y conserva la caché anterior cuando la sincronización queda incompleta. Consulta el [changelog](CHANGELOG.md#220).

MailCLI 2.0.0 añade un formato JSON común en la CLI, disponibilidad visible de la caché, IMAP APPEND opcional por cuenta para Enviados y paquetes locales de fuentes/binarios. Un fallo de copia después de la aceptación SMTP tiene un resultado separado para evitar reenvíos. Consulta [notas y limitaciones](docs/RELEASE_2.0.0.md), [JSON para scripts](docs/CLI_JSON.md) y [configuración de Enviados](docs/ENVIADOS.md).

## Estructura del proyecto

```text
MailCLI/
├── include/             # Interfaces de los módulos C
├── src/                 # CLI, TUI, almacenamiento, red y OAuth
├── tests/unit/          # Pruebas unitarias
├── docs/                # Guías, arquitectura y análisis
├── Makefile             # Compilación, instalación y pruebas
├── LICENSE              # GNU GPL v3 o posterior
└── README.md
```

## Primeros pasos

### Requisitos

Linux, un compilador C17 (GCC o Clang), GNU Make y `pkg-config`. Las dependencias de desarrollo son ncursesw, SQLCipher, libcurl, json-c, OpenSSL, libsecret (Secret Service) y libxml2. Un proveedor Secret Service activo, como gnome-keyring, es necesario para migrar claves antiguas y acceder a credenciales OAuth guardadas.

En Debian y Ubuntu, instala las dependencias y compila:

```sh
sudo apt update
sudo apt install -y build-essential pkg-config libncurses-dev libsqlcipher-dev \
  libcurl4-openssl-dev libglib2.0-dev libjson-c-dev libssl-dev libsecret-1-dev libxml2-dev

git clone https://github.com/Aplla/MailCLI.git
cd MailCLI
make
make install
```

`make` solo compila. Ejecuta `make install` para instalar el ejecutable, manual y documentación en `~/.local`; añade `~/.local/bin` al `PATH`. Usa `make install PREFIX=/usr/local` para otro destino (puede requerir privilegios). Consulta [distribución y paquetes locales](docs/DISTRIBUICAO.md).

```sh
mailcli --help
mailcli --version
mailcli --tui
```

También puedes ejecutar directamente el binario de desarrollo: `./build/mailcli --help`.

### Primer acceso

Añade una cuenta y comprueba la conexión. En la primera autenticación, el programa solicita la contraseña del proveedor sin mostrarla o inicia el flujo OAuth:

```sh
mailcli account-add persona@gmail.com
mailcli login persona@gmail.com
```

Algunos proveedores requieren una contraseña específica para aplicaciones. Para usar OAuth, registra una aplicación con el proveedor y asocia su identificador de cliente a la cuenta:

```sh
mailcli oauth-client persona@gmail.com TU_CLIENT_ID
mailcli login persona@gmail.com --oauth2
```

Hay flujos OAuth disponibles para Gmail, cuentas personales de Microsoft y Yandex; cada uno depende de los permisos y las políticas del proveedor. Consulta la [configuración de proveedores](docs/PROVEDORES.md).

## Comandos principales

| Tarea | Comando |
| --- | --- |
| Mostrar la ayuda | `mailcli --help` |
| Abrir la interfaz interactiva | `mailcli --tui` |
| Listar, añadir o eliminar cuentas | `mailcli accounts` · `mailcli account-add EMAIL` · `mailcli account-remove EMAIL` |
| Listar carpetas y contactos | `mailcli folders EMAIL` · `mailcli contacts EMAIL` |
| Ver la bandeja Principal | `mailcli inbox EMAIL -m` |
| Filtrar por categoría | `mailcli inbox EMAIL -s` (Social), `-o` (Promociones), `-u` (Actualizaciones), `-f` (Foros) |
| Buscar mensajes | `mailcli search EMAIL TÉRMINO` |
| Leer o cambiar un mensaje | `mailcli read EMAIL UID` · `mailcli act EMAIL UID ACCIÓN` |
| Enviar un mensaje | `mailcli send EMAIL --to DESTINATARIO --subject "Asunto" --body "Texto"` |
| Responder o reenviar | `mailcli reply EMAIL UID --body "Gracias por tu mensaje."` · `mailcli forward EMAIL UID DESTINATARIO --body "Te lo envío."` |
| Descargar archivos adjuntos o exportar EML | `mailcli attachments EMAIL UID` · `mailcli export EMAIL UID` |
| Cambiar el idioma | `mailcli -l en_US` · `mailcli -l pt_BR` · `mailcli -l es_ES` |

`mailcli inbox EMAIL` muestra la categoría Principal de forma predeterminada. Selecciona Compras con `--category compras`. Para ver las opciones y ejemplos de cada comando, ejecuta `mailcli COMANDO --help` o consulta la [guía de uso](docs/UTILIZACAO.md).

## Interfaz interactiva

Inicia la TUI con `mailcli --tui`. Selecciona una cuenta con las flechas y Enter; pulsa `O` para abrir la caché local sin conexión o `A` para añadir una cuenta. El modo sin conexión no autentica ni conecta, muestra las carpetas guardadas en caché y desactiva las acciones que dependen del servidor. Muestra hasta 300 mensajes recientes por carpeta, con cuerpos limitados a 4 KiB; la caché no es un archivo completo del correo. La barra lateral incluye carpetas como Entrada, Destacados, Pospuestos, Enviados, Borradores, Compras, Importantes, Programados, Spam y Papelera, según lo que ofrezca el servidor.

En la bandeja de entrada, las teclas `1` a `6` alternan entre Principal, Social, Promociones, Actualizaciones, Foros y Compras. Enter abre el mensaje seleccionado; `C` redacta un mensaje; `F` selecciona una carpeta; `/` filtra localmente y `G` busca en el servidor. `U` filtra los mensajes no leídos, `V` filtra los destacados, `L` actualiza, `M` abre más funciones y `Q` sale. Pulsa `H` para abrir la ayuda de la TUI; `Esc` cierra los menús. Al salir de la cuenta o del programa, la sincronización en segundo plano recibe una señal de cancelación y la TUI espera a que termine el hilo.

La TUI también permite navegar con el ratón. La sincronización en segundo plano obtiene los encabezados; el cuerpo completo se carga al abrir cada mensaje. Consulta la [guía de uso y atajos](docs/UTILIZACAO.md) para más detalles.

En la lectura, arrastra para seleccionar y copiar texto con el terminal. El editor de mensajes admite varias líneas: Enter añade una línea, Shift+Enter envía, F2 programa el envío y Esc guarda el borrador. F4 también envía en terminales que no distinguen Shift+Enter de Enter.

## Seguridad y privacidad

- Las conexiones IMAP, SMTP y OAuth usan TLS con validación de certificados.
- Las contraseñas, los secretos OAuth y los tokens de renovación se guardan en el almacén de credenciales del sistema cuando Secret Service está disponible. Sin ese almacén, las credenciales OAuth no se guardan en texto plano.
- La base de datos y la caché de mensajes se guardan en `~/.local/share/mailcli/` (o en `$XDG_DATA_HOME/mailcli/`) con permisos privados y cifrado SQLCipher. Una contraseña maestra de MailCLI protege la clave aleatoria en un archivo `.key` privado. Para migrar claves antiguas, se necesita acceder una vez a Secret Service. Perder la contraseña o el archivo `.key` impide recuperar la caché. Consulta [seguridad y retención](docs/CACHE_SECURITY.md).
- `mailcli config export` crea una copia de seguridad cifrada con AES-256-GCM y protegida por una contraseña propia. Guárdala bien: es necesaria para importar la copia.
- No compartas la base de datos local, las copias de seguridad, las contraseñas ni los tokens. MailCLI no envía credenciales a este repositorio.

Consulta [proveedores y limitaciones](docs/PROVEDORES.md) y la [guía de arquitectura](docs/ARQUITETURA.md) para más detalles técnicos.

## Desarrollo

```sh
make          # Compila sin instalar
make install  # Instala en ~/.local/bin
make test     # Ejecuta pruebas de almacenamiento, proveedores, red, CLI/TUI sin conexión y ayuda
make integration-test # Prueba IMAP/SMTP con servidores TLS locales simulados
make asan-ubsan-test # Ejecuta pruebas con AddressSanitizer y UndefinedBehaviorSanitizer
make debug    # Compila con símbolos de depuración y sanitizadores
make release  # Compilación optimizada sin instalar
make clean    # Elimina los archivos generados
```

Antes de contribuir, consulta las guías de `docs/`. Describe los cambios y las pruebas realizadas; nunca incluyas credenciales, mensajes personales, bases de datos ni copias de seguridad.

## Documentación

- [Uso y atajos](docs/UTILIZACAO.md)
- [Proveedores y OAuth](docs/PROVEDORES.md)
- [Arquitectura](docs/ARQUITETURA.md)
- [Protocolos de correo electrónico](docs/PROTOCOLOS_EMAIL.md)
- [Análisis técnico](docs/ANALISE_TECNICA.md)
- [Análisis comparativo](docs/ANALISE_COMPARATIVA.md)
- [Investigación de mercado](docs/PESQUISA_MERCADO.md)

## Licencia

MailCLI se distribuye bajo la Licencia Pública General de GNU, versión 3 o, a tu elección, cualquier versión posterior. Consulta [LICENSE](LICENSE).

---

<div align="center">
  Correo bajo tu control, directamente en la terminal.
</div>
