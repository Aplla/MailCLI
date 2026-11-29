# mailcli

Cliente de e-mail CLI/TUI para terminal Linux, desenvolvido em C17. O executável e comando do projeto são `mailcli`. Inclui TUI inicial, cadastro de contas, preenchimento automático de servidores conhecidos e teste de autenticação IMAP/SMTP.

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

Pesquisa técnica, TUI, cadastro automático de provedores, banco SQLite e autenticação IMAP/SMTP estão implementados. A autorização integrada cobre Gmail, Microsoft pessoal e Yandex. A TUI mantém até 300 mensagens recentes por pasta, mostra até 50 por categoria, tem seis categorias e uma barra lateral com navegação por pastas e filtros. A interface aceita cliques e roda do mouse, atualiza UIDs novos em segundo plano, oferece busca local, ações de mensagens, resposta/encaminhamento, rascunhos automáticos, contatos recentes e envio/recebimento de anexos de até 10 MiB por arquivo. A sincronização periódica avisa quando chegam mensagens. Caixa unificada não faz parte do escopo. A ponte Proton foi excluída. Consulte [provedores e limitações de autorização](docs/PROVEDORES.md) e [atalhos e utilização](docs/UTILIZACAO.md).

## Contribuição

Contribuições são bem-vindas. Antes de propor alterações, consulte `docs/` para decisões e escopo. Inclua descrição clara das mudanças e testes executados; não envie credenciais, mensagens ou bancos de dados pessoais.

## Documentação

Pesquisa de mercado, análise técnica, protocolos, comparação, provedores, arquitetura e utilização estão em `docs/`.

## Licença

O projeto está licenciado sob GNU GPL v3 ou posterior. Consulte [LICENSE](LICENSE). O marcador de titular de direitos autorais nos arquivos-fonte precisa ser preenchido antes da distribuição.
