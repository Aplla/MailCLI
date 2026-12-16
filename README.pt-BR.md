<div align="center">

# MailCLI

### E-mail no terminal, com linha de comando e interface interativa

![C17](https://img.shields.io/badge/C-C17-A8B9CC?logo=c&logoColor=white)
![IMAP](https://img.shields.io/badge/recebimento-IMAP-246BCE)
![SMTP](https://img.shields.io/badge/envio-SMTP-0B7285)
![Versão](https://img.shields.io/badge/versão-2.4.0-2F9E44)

[English](README.md) · [Português](README.pt-BR.md) · [Español](README.es.md)

[Começar](#começar) · [Recursos](#recursos) · [Comandos](#comandos-principais) · [TUI](#interface-interativa) · [Segurança](#segurança-e-privacidade) · [Documentação](#documentação)

</div>

---

## Sobre o projeto

MailCLI é um cliente de e-mail para Linux, escrito em C17. Ele oferece uma interface de terminal interativa (TUI) e comandos para consultar, organizar e enviar mensagens. O executável instalado chama-se `mailcli`.

O programa se conecta a servidores IMAP e SMTP, mantém um cache local para leitura e sincronização e pode usar senha do provedor ou OAuth, conforme a conta. A interface e as mensagens do programa estão disponíveis em inglês, português e espanhol. O inglês é o idioma inicial.

## Recursos

| Área | Recursos |
| --- | --- |
| Contas | Várias contas, configuração de servidores, teste de conexão e autenticação OAuth. |
| Caixa de entrada | Categorias Principal, Social, Promoções, Atualizações, Fóruns e Compras; filtros por remetente, assunto, data, leitura e sinalização. |
| Mensagens | Leitura, busca local e remota, respostas, encaminhamento, sinalização, arquivamento e exclusão. |
| Envio | Mensagens SMTP, anexos, rascunhos, assinaturas, modelos e agendamento. |
| Organização | Pastas IMAP, contatos recentes, conversas, adiamento e operações em lote. |
| Exportação | Listas em CSV/JSON, mensagens EML e backup cifrado de configurações e contas. |
| Interface | TUI com teclado e mouse, múltiplas contas, atualização em segundo plano e atalhos configuráveis. |
| Idiomas | Inglês (`en_US`), português (`pt_BR`) e espanhol (`es_ES`), no CLI e na TUI. |

O MailCLI 2.4.0 melhora os testes de recuperação do cache cifrado, a leitura de mensagens HTML, a indicação do cache offline, a navegação na TUI e a saída estruturada da CLI. Consulte o [changelog](CHANGELOG.md#240).

O MailCLI 2.2.0 compartilha serviços de caixa postal entre CLI e TUI, executa tarefas de rede em uma fila limitada de workers e separa os módulos IMAP, SMTP e MIME. Também mantém checkpoints UIDNEXT por pasta e preserva o cache anterior quando a sincronização fica incompleta. Consulte o [changelog](CHANGELOG.md#220).

O MailCLI 2.0.0 adiciona um envelope JSON comum na CLI, indicação de disponibilidade do cache, IMAP APPEND opcional por conta para Enviados e pacotes locais de fonte/binário. Falha da cópia após aceitação SMTP tem resultado próprio para evitar reenvio. Consulte [notas da versão e limitações restantes](docs/RELEASE_2.0.0.md), [JSON para scripts](docs/CLI_JSON.md) e [configuração de Enviados](docs/ENVIADOS.md).

## Estrutura

```text
MailCLI/
├── include/             # Interfaces dos módulos C
├── src/                 # CLI, TUI, armazenamento, rede e OAuth
├── tests/unit/          # Testes unitários
├── docs/                # Guias, arquitetura e análises
├── Makefile             # Compilação, instalação e testes
├── LICENSE              # GNU GPL v3 ou posterior
└── README.md
```

## Começar

### Requisitos

Linux, compilador C17 (GCC ou Clang), GNU Make e `pkg-config`. As dependências de desenvolvimento são ncursesw, SQLCipher, libcurl, json-c, OpenSSL, libsecret e libxml2. Um provedor Secret Service ativo, como gnome-keyring, é necessário para migrar chaves antigas e acessar credenciais OAuth salvas.

Em Debian e Ubuntu, instale as dependências e compile assim:

```sh
sudo apt update
sudo apt install -y build-essential pkg-config libncurses-dev libsqlcipher-dev \
  libcurl4-openssl-dev libglib2.0-dev libjson-c-dev libssl-dev libsecret-1-dev libxml2-dev

git clone https://github.com/Aplla/MailCLI.git
cd MailCLI
make
make install
```

`make` apenas compila. Execute `make install` para instalar executável, manual e documentação em `~/.local`; adicione `~/.local/bin` ao `PATH`. Use `make install PREFIX=/usr/local` para outro prefixo (pode exigir permissões administrativas). Consulte [distribuição e pacotes locais](docs/DISTRIBUICAO.md).

```sh
mailcli --help
mailcli --version
mailcli --tui
```

Também é possível executar diretamente o binário de desenvolvimento: `./build/mailcli --help`.

### Primeiro acesso

Cadastre uma conta e teste a conexão. Na primeira autenticação, o programa solicita a senha do provedor sem exibi-la ou inicia o fluxo OAuth:

```sh
mailcli account-add pessoa@gmail.com
mailcli login pessoa@gmail.com
```

Alguns provedores exigem senha específica de aplicativo. Para configurar OAuth, registre um aplicativo no provedor e associe seu identificador:

```sh
mailcli oauth-client pessoa@gmail.com SEU_CLIENT_ID
mailcli login pessoa@gmail.com --oauth2
```

Os fluxos OAuth disponíveis são Gmail, contas Microsoft pessoais e Yandex; cada um depende das permissões e políticas do provedor. Veja [configuração de provedores](docs/PROVEDORES.md).

## Comandos principais

| Objetivo | Comando |
| --- | --- |
| Ver a ajuda | `mailcli --help` |
| Abrir a interface interativa | `mailcli --tui` |
| Listar, cadastrar ou remover contas | `mailcli accounts` · `mailcli account-add EMAIL` · `mailcli account-remove EMAIL` |
| Listar pastas e contatos | `mailcli folders EMAIL` · `mailcli contacts EMAIL` |
| Ver a caixa Principal | `mailcli inbox EMAIL -m` |
| Filtrar por categoria | `mailcli inbox EMAIL -s` (Social), `-o` (Promoções), `-u` (Atualizações), `-f` (Fóruns) |
| Pesquisar mensagens | `mailcli search EMAIL TERMO` |
| Ler ou alterar uma mensagem | `mailcli read EMAIL UID` · `mailcli act EMAIL UID AÇÃO` |
| Enviar mensagem | `mailcli send EMAIL --to DESTINO --subject "Assunto" --body "Texto"` |
| Responder ou encaminhar | `mailcli reply EMAIL UID --body "Texto"` · `mailcli forward EMAIL UID DESTINO --body "Texto"` |
| Baixar anexos ou exportar EML | `mailcli attachments EMAIL UID` · `mailcli export EMAIL UID` |
| Trocar o idioma | `mailcli -l en_US` · `mailcli -l pt_BR` · `mailcli -l es_ES` |

`mailcli inbox EMAIL` mostra Principal por padrão. A categoria Compras também pode ser selecionada com `--category compras`. Para ver parâmetros, filtros e exemplos de cada operação, execute `mailcli COMANDO --help` ou consulte o [guia de utilização](docs/UTILIZACAO.md).

## Interface interativa

Inicie a TUI com `mailcli --tui`. Selecione uma conta com as setas e Enter; `O` abre o cache local sem conexão, e `A` adiciona uma conta. O modo offline não autentica nem conecta, lista as pastas em cache e desativa ações que dependem do servidor. Exibe até 300 mensagens recentes por pasta, com corpos limitados a 4 KiB; o cache não é um arquivo completo de e-mails. A barra lateral reúne pastas como Caixa de entrada, Sinalizados, Adiados, Enviados, Rascunhos, Compras, Importantes, Programados, Spam e Lixeira, conforme o que o servidor disponibiliza.

Na caixa de entrada, as teclas `1` a `6` alternam entre Principal, Social, Promoções, Atualizações, Fóruns e Compras. Enter abre a mensagem selecionada; `C` compõe uma mensagem; `F` escolhe uma pasta; `/` filtra localmente e `G` pesquisa no servidor. `U` filtra não lidas, `V` filtra sinalizadas, `L` atualiza, `M` abre recursos adicionais e `Q` sai. A tecla `H` abre a ajuda da TUI; `Esc` fecha menus. Ao sair da conta ou do programa, a sincronização em segundo plano recebe um sinal de cancelamento e a TUI aguarda o fim da thread.

A TUI também oferece navegação por mouse. A sincronização busca cabeçalhos em segundo plano; o conteúdo completo é carregado ao abrir cada mensagem. Consulte [atalhos e fluxo de utilização](docs/UTILIZACAO.md) para detalhes e demais ações.

Na leitura, arraste para selecionar e copiar texto pelo terminal. Na composição, o corpo é um editor de várias linhas: `Enter` cria uma linha, `Shift+Enter` envia, `F2` agenda e `Esc` salva o rascunho. `F4` é uma alternativa para enviar em terminais sem suporte ao atalho modificado.

## Segurança e privacidade

- As conexões IMAP, SMTP e OAuth usam TLS com validação de certificado.
- Senhas, segredos OAuth e tokens de renovação são guardados no cofre de credenciais do sistema quando o Secret Service está disponível. Sem o cofre, credenciais OAuth não são persistidas em texto puro.
- O banco e o cache de mensagens ficam em `~/.local/share/mailcli/` (ou em `$XDG_DATA_HOME/mailcli/`) com permissões privadas e criptografia SQLCipher; a senha mestra do MailCLI protege a chave aleatória em um arquivo `.key` privado. Chaves antigas do Secret Service precisam ser acessadas uma vez para migração. Perder a senha impede recuperar o cache. Consulte [segurança e retenção](docs/CACHE_SECURITY.md).
- `mailcli config export` cria um backup cifrado com AES-256-GCM e senha própria. Guarde essa senha com segurança: ela é necessária para importar o backup.
- Não compartilhe o banco local, arquivos de backup, senhas ou tokens. O MailCLI não envia credenciais para este repositório.

Consulte [provedores e limitações](docs/PROVEDORES.md) e [arquitetura](docs/ARQUITETURA.md) para os detalhes técnicos.

## Desenvolvimento

```sh
make          # Compila sem instalar
make install  # Instala em ~/.local/bin
make test     # Executa testes de armazenamento, provedores, rede, CLI/TUI offline e ajuda
make integration-test # Testa IMAP/SMTP com servidores TLS locais simulados
make asan-ubsan-test # Executa testes com AddressSanitizer e UndefinedBehaviorSanitizer
make debug    # Compila com símbolos e sanitizers
make release  # Compila otimizado, sem instalar
make clean    # Remove os arquivos gerados
```

Antes de contribuir, consulte os guias em `docs/`. Descreva as alterações e os testes executados; nunca inclua credenciais, mensagens pessoais, bancos de dados ou backups.

## Documentação

- [Utilização e atalhos](docs/UTILIZACAO.md)
- [Provedores e OAuth](docs/PROVEDORES.md)
- [Arquitetura](docs/ARQUITETURA.md)
- [Protocolos de e-mail](docs/PROTOCOLOS_EMAIL.md)
- [Análise técnica](docs/ANALISE_TECNICA.md)
- [Análise comparativa](docs/ANALISE_COMPARATIVA.md)
- [Pesquisa de mercado](docs/PESQUISA_MERCADO.md)

## Licença

MailCLI está disponível sob a licença GNU GPL versão 3 ou, a seu critério, qualquer versão posterior. Consulte o arquivo [LICENSE](LICENSE).

---

<div align="center">
  E-mail sob seu controle, direto no terminal.
</div>
