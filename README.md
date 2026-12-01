# MailCLI

Cliente de e-mail para terminal Linux, desenvolvido em C17. O nome do projeto é **MailCLI**; seu comando executável é `mailcli`.

## Tecnologias

- Linguagem: C17.
- Build: GNU Make e compilador C (`cc`/GCC/Clang).
- Dependências atuais: ncursesw, SQLite3, libcurl, json-c, OpenSSL e libsecret/Secret Service via `pkg-config`.

## Compilação Linux

Requer Linux, compilador C17 compatível e GNU Make.

```sh
make
./build/mailcli --help
./build/mailcli --version
make test
```

`make` e `make all` compilam e instalam o comando em `~/.local/bin` por padrão; confirme que esse diretório está no `PATH`. Para escolher outro destino, use `make all PREFIX=/caminho`. A instalação do sistema pode usar `make all PREFIX=/usr/local`, com as permissões necessárias. `make debug` ativa símbolos e sanitizers; `make release` otimiza sem instalar.

## Estado do desenvolvimento

O cliente sincroniza, lista, abre, pesquisa e organiza mensagens por IMAP; envia, responde e encaminha por SMTP; mantém cache local SQLite; gerencia rascunhos e contatos recentes; e transfere anexos de até 10 MiB por arquivo. A TUI suporta teclado e mouse, múltiplas contas e sincronização em segundo plano. OAuth integrado cobre Gmail, Microsoft pessoal e Yandex. Caixa unificada não faz parte do escopo. O Proton Bridge foi excluído. Consulte [provedores e limitações de autorização](docs/PROVEDORES.md) e [atalhos e utilização](docs/UTILIZACAO.md).

O modo CLI também permite listar pastas e mensagens, filtrar por categoria e estado, pesquisar no servidor, ler mensagens completas, alterar sinalização/leitura, baixar anexos, enviar, responder, encaminhar e consultar ou salvar rascunhos. A ajuda fica em `mailcli --help` e `mailcli COMANDO --help`.

A interface começa em inglês. Para mudar o idioma, use `mailcli -l pt_BR` para português ou `mailcli -l es_ES` para espanhol; `mailcli -l en_US` restaura o inglês. A escolha é salva na configuração do usuário e vale para o CLI e a TUI. Esta versão é a 1.3, com endurecimento de validação de entradas, proteção do banco local, tratamento de credenciais e robustez de OAuth.

## Contribuição

Contribuições são bem-vindas. Antes de propor alterações, consulte `docs/` para decisões e escopo. Inclua descrição clara das mudanças e testes executados; não envie credenciais, mensagens ou bancos de dados pessoais.

## Documentação

Pesquisa de mercado, análise técnica, protocolos, comparação, provedores, arquitetura e utilização estão em `docs/`.

## Licença

O projeto está licenciado sob GNU GPL v3 ou posterior. Consulte [LICENSE](LICENSE). O marcador de titular de direitos autorais nos arquivos-fonte precisa ser preenchido antes da distribuição.
