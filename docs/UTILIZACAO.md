# Utilização atual

## Compilar e iniciar

Dependências: compilador C17, GNU Make, pkg-config, ncursesw, SQLite3, libcurl, json-c, OpenSSL e libsecret.

```sh
make
./build/mailcli --help
./build/mailcli --tui
```

`make` e `make all` compilam e instalam `mailcli` em `~/.local/bin`. Esse diretório precisa estar no `PATH`. Para escolher outro destino, use `make all PREFIX=/caminho`.

## Aparência

A TUI usa por padrão a paleta escura Ukiyo-e das configurações locais do TFM e do Neovim. Para usar a paleta Mahiro, inicie com `MAILCLI_THEME=mahiro mailcli`; `MAILCLI_THEME=ukiyoe` seleciona explicitamente a paleta padrão. As cores são aproximadas para a paleta disponível no terminal.

## Contas

```sh
mailcli account-add pessoa@gmail.com
mailcli accounts
mailcli login pessoa@gmail.com
mailcli account-remove pessoa@gmail.com
```

Ao iniciar a TUI, selecione uma conta cadastrada com as setas e pressione Enter. Também é possível clicar uma vez na conta e duas vezes para entrar. Na primeira entrada, digite a senha; após a autenticação, o mailcli tenta guardá-la no cofre criptografado do sistema. Nas próximas execuções, basta selecionar a conta. Para contas OAuth, o token de renovação guardado no cofre atualiza o acesso sem abrir o navegador novamente. `A` cadastra uma conta. A barra lateral oferece Caixa de entrada, Sinalizados, Adiados, Enviados, Rascunhos, Compras, Importantes, Programados, Todos os e-mails, Spam e Lixeira. Pastas dependem dos nomes e recursos anunciados pelo servidor; Adiados e Programados aparecem quando a conta os fornece. Rascunhos locais abrem no editor. As categorias `1` a `6` alternam entre Principal, Social, Promoções, Atualizações, Fóruns e Compras; cada categoria mostra até 50 mensagens recentes. A sincronização baixa cabeçalhos primeiro; o corpo da mensagem é carregado ao abri-la. Compras é classificada pelos rótulos do Gmail ou por palavras de pedido no assunto. Nos demais provedores, as categorias usam regras locais de cabeçalhos e remetente. Clique na barra lateral para navegar, clique numa mensagem para selecioná-la e dê dois cliques para abrir. A roda do mouse move a seleção. Na lista, `/` filtra remetentes, assuntos, datas e corpos já carregados; depois pressione `G` para pesquisar no servidor IMAP pelo texto e mostrar até 300 resultados recentes. `U` mostra somente não lidas e `V` somente sinalizadas (os filtros podem ser combinados); `F` escolhe uma pasta IMAP; `L` atualiza a lista ou repete a busca remota; Enter abre a mensagem; `C` escreve; `S` troca de conta e `Q` sai. A TUI também verifica novas mensagens a cada dois minutos enquanto está na lista normal. Senhas e segredos são digitados sem exibição e usam TLS com validação de certificado.

Na lista, `R` alterna lida/não lida, `*` sinaliza, `D` marca para exclusão e `E` arquiva. Na leitura, `R` responde, `F` encaminha e `A` baixa os anexos para uma pasta existente. Os nomes são sanitizados e os arquivos são criados sem sobrescrever itens existentes; cada anexo pode ter até 10 MiB. A composição salva automaticamente destinatário, assunto, texto e caminho de um anexo local; Esc guarda o rascunho. Atualmente, cada mensagem aceita um anexo. Tab completa contatos usados recentemente. A sincronização periódica roda em segundo plano e mostra um aviso temporário quando encontra novas mensagens.

## OAuth

Gmail, Microsoft pessoal e Yandex têm autorização interativa. Primeiro, registre seu aplicativo no portal do provedor e associe o identificador do aplicativo à conta:

```sh
mailcli oauth-client pessoa@gmail.com SEU_CLIENT_ID
mailcli login pessoa@gmail.com --oauth2
```

Durante `oauth-client`, o mailcli também permite informar o segredo do aplicativo sem exibi-lo; pressione Enter se o aplicativo não usa um. O identificador fica no SQLite local. Segredos e tokens de renovação ficam no cofre do sistema, nunca em arquivo de configuração, registro de eventos ou texto puro no banco. Se o cofre estiver indisponível, o token permanece apenas na memória até sair do programa; será preciso autorizar novamente na próxima execução. Com o cofre desbloqueado, o token é reutilizado e renova o acesso sem abrir o navegador novamente.

No Gmail, o mailcli abre o navegador padrão e escuta temporariamente apenas em `127.0.0.1` para receber o callback OAuth. O listener fecha após o consentimento ou em cinco minutos e não recebe mensagens. O aplicativo Google deve ser do tipo Desktop e ter acesso ao escopo completo de e-mail; a Google pode exigir verificação e consentimento do app.

No Microsoft pessoal, o mailcli mostra um código e URL; confirme o acesso em outro dispositivo. O fluxo não abre porta local. Microsoft 365 corporativo pode requerer consentimento do administrador, permissões de IMAP/SMTP e SMTP AUTH habilitado. As políticas do tenant podem impedir o uso. Para Yandex, configure `mail:imap_full` e `mail:smtp` no aplicativo registrado; após confirmar no navegador, digite o código de autorização mostrado.

Yahoo/AOL exige aprovação de acesso do desenvolvedor; Zoho requer Self-Client e configuração regional. Esses fluxos ainda não estão integrados. Proton não oferece IMAP direto com OAuth e o mailcli não usa Bridge. Mais detalhes e fontes em [provedores](PROVEDORES.md).

## Segurança e limites desta etapa

O banco e o cache local ficam em `$XDG_DATA_HOME/mailcli/mailcli.sqlite3` ou `~/.local/share/mailcli/mailcli.sqlite3`, com permissões privadas. Senhas, segredos OAuth e tokens de renovação ficam no cofre criptografado do sistema, fora do banco; se o cofre não estiver disponível, a senha é usada apenas durante a sessão atual. Cada pasta mantém localmente até 300 mensagens recentes, com o corpo em cache limitado a 4 KiB por mensagem. No Gmail, o mailcli consulta cada uma das seis categorias e baixa até 50 mensagens por categoria; nos demais provedores, classifica até 300 mensagens recentes e exibe no máximo 50 de cada categoria. A busca local examina o conteúdo baixado; a busca remota por `G` consulta o texto da pasta atual e traz até 300 cabeçalhos. Ao abrir um corpo que atingiu o limite do cache, o MailCLI o busca novamente e permite rolar até o limite de transferência de 2 MiB da resposta IMAP. A transferência de anexos recebidos e enviados limita cada arquivo a 10 MiB.

`make test` roda testes locais de armazenamento, migração, provedores e validação de parâmetros; não acessa contas reais.
