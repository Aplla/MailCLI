# Compilação, instalação e releases

## Compilar e instalar separadamente

Requisitos de compilação: Linux, GCC ou Clang com C17, GNU Make, pkg-config e
headers/bibliotecas ncursesw, SQLCipher, libcurl com IMAP/SMTP e TLS, GLib, json-c,
OpenSSL, libsecret e libxml2. Python 3 é necessário apenas para empacotamento e seus testes.
Um provedor Secret Service, como gnome-keyring, é recomendado para migrar a
chave de caches cifrados antigos e reutilizar credenciais OAuth. Caches novos
usam uma senha mestra do MailCLI para proteger o arquivo de chave local.

O README contém os pacotes Debian/Ubuntu. Em outras distribuições, instale os
pacotes de desenvolvimento equivalentes e confira:

```sh
pkg-config --modversion ncursesw sqlcipher libcurl glib-2.0 json-c libsecret-1 libxml-2.0 openssl
make
make test
make integration-test
./build/mailcli --version
make install
```

`make` e `make build` apenas compilam. `make install` instala em `~/.local`,
incluindo executável, manual e documentação. `make install PREFIX=/usr/local`
escolhe outro prefixo e pode requerer privilégios; isso nunca é feito pelo build.
Para montar um pacote em área temporária sem tocar na instalação do usuário:

```sh
make install DESTDIR=/tmp/mailcli-stage PREFIX=/usr
```

`BINDIR`, `MANDIR` e `DOCDIR` são sobrescrevíveis. `make uninstall` remove os
arquivos instalados usando os mesmos valores; não remove contas ou cache.

## Artefatos locais

```sh
make dist       # build/dist/mailcli-VERSAO.tar.gz + SHA-256
make package    # build/dist/mailcli-VERSAO-linux-ARQUITETURA.tar.gz + SHA-256
make package-deb # pacote Debian local; requer dpkg-deb
```

`packaging/arch/PKGBUILD` prepara um build Arch a partir da tag `v<versão>`. O
`.deb` e o pacote Arch são artefatos locais; assinatura e publicação devem passar
pelo processo de release após revisão e conferência do hash. O manifesto Debian
declara as bibliotecas de runtime esperadas em Debian/Ubuntu; valide o pacote nas
versões dessas distribuições que serão suportadas.

O pacote fonte contém código, headers, fixtures, testes, documentos e ferramentas
necessários para construir fora de um checkout Git. O manifesto limita diretórios
e extensões e rejeita links simbólicos; revise os arquivos antes de distribuir.
Não inclui `.git`, `build`, banco ou credenciais de execução.

O pacote binário é um tarball com `bin/mailcli`, manual e documentação. Ele usa
bibliotecas dinâmicas do ambiente em que foi compilado: **não é um binário universal
para todas as distribuições**. Confira dependências
com `ldd bin/mailcli` no artefato de confiança ou compile o pacote fonte na
distribuição de destino. Não foram adicionados repositórios de pacotes do sistema.

Verifique o checksum ao lado do arquivo, por exemplo `sha256sum -c ARQUIVO.sha256`.
Os tarballs normalizam ordem, proprietário, permissões e timestamps; o padrão é
epoch zero. `SOURCE_DATE_EPOCH` permite registrar o timestamp do commit. Isso
torna o empacotamento reproduzível para entradas idênticas, sem prometer que
compiladores/distribuições diferentes gerem binários idênticos. SHA-256 detecta
alteração, mas não autentica o editor; não equivale a assinatura de release.

## Fluxo de release

A versão única do código fica em `include/version.h`. Atualize também changelog,
READMEs e notas da versão. A CI testa GCC/Clang em Ubuntu 22.04 e 24.04, além de sanitizers. O workflow
de artefatos roda manualmente ou com tags `v*`, confere a tag contra o header,
compila, testa protocolos locais, confere checksums e a versão/conteúdo do `.deb`,
e prepara tarballs/checksums como artifacts do
GitHub Actions. Ele não publica uma GitHub Release automaticamente.

Antes de publicar, revise as notas, execute os checks, baixe/verifique os
artefatos e teste a instalação na distribuição de destino. Criar tag, commit ou
publicar release fica a cargo do mantenedor. O ambiente local desta mudança
não substitui uma matriz real de instalações limpas em várias distribuições.
