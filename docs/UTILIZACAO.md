# Utilização atual

## Compilar e iniciar

Dependências: compilador C17, GNU Make, pkg-config, ncursesw, SQLCipher, libcurl, json-c, OpenSSL, libsecret e libxml2. Um provedor Secret Service, como gnome-keyring, é necessário para migrar chaves antigas e reutilizar credenciais OAuth.

```sh
make
./build/mailcli --help
./build/mailcli --tui
```

`make` e `make build` compilam sem instalar. Use `make install` para instalar `mailcli` em `~/.local/bin`; esse diretório precisa estar no `PATH`. Para escolher outro destino, use `make install PREFIX=/caminho`.

## Uso pela linha de comando

`mailcli --help` mostra os comandos e `mailcli COMANDO --help` mostra as opções de cada operação. O CLI reutiliza as contas e credenciais protegidas que já foram configuradas para a TUI; na primeira utilização, solicita a senha ou conclui o OAuth no terminal/navegador.

Na primeira abertura, crie uma senha mestra de pelo menos 12 caracteres. O
MailCLI pede essa senha ao executar um comando que abre o cache, inclusive a
TUI, e a mantém apenas em memória durante a execução. A chave aleatória do
SQLCipher fica protegida por AES-256-GCM em `mailcli.sqlite3.key`, com
PBKDF2-HMAC-SHA256 e salt aleatório. Preserve o banco **e** o arquivo `.key`
em backups. O arquivo não permite recuperar a senha mestra perdida.

Se você já usa um cache cifrado por uma versão anterior, a primeira abertura
precisa acessar a chave antiga no Secret Service. Ative o serviço
`org.freedesktop.secrets` e desbloqueie o cofre uma vez para concluir a
migração; depois o cache usa a senha mestra do MailCLI. A mensagem “The name is
not activatable” indica ausência desse serviço na sessão D-Bus.

Em terminais UTF-8, as saídas legíveis dos comandos usam molduras Unicode, como em `mailcli accounts`. Em terminais sem UTF-8, o CLI mantém a saída simples. JSON e CSV permanecem sem molduras para uso em scripts.

`mailcli inbox EMAIL` mostra Principal por padrão. Use `-m` para Principal, `-s` para Social, `-o` para Promoções, `-u` para Atualizações ou `-f` para Fóruns. A categoria Compras continua disponível com `--category compras`.

```sh
mailcli folders pessoa@gmail.com
mailcli contacts pessoa@gmail.com
mailcli inbox pessoa@gmail.com --category principal --limit 50
mailcli inbox pessoa@gmail.com --offline
mailcli search pessoa@gmail.com fatura --folder INBOX
mailcli read pessoa@gmail.com 12345 --folder INBOX
mailcli act pessoa@gmail.com 12345 sinalizar
mailcli attachments pessoa@gmail.com 12345 --output ~/Downloads
mailcli export pessoa@gmail.com 12345 --output ~/Downloads
mailcli send pessoa@gmail.com --to destino@example.net --subject "Assunto" --body "Texto"
mailcli send pessoa@gmail.com --to destino@example.net --subject "Assunto" --body-file mensagem.txt --attachment arquivo.pdf
mailcli reply pessoa@gmail.com 12345 --body "Obrigado pelo retorno."
mailcli forward pessoa@gmail.com 12345 destino@example.net --body "Segue a mensagem."
mailcli draft pessoa@gmail.com show
mailcli draft pessoa@gmail.com send
mailcli draft pessoa@gmail.com save destino@example.net "Assunto" "Texto do rascunho" arquivo.pdf
mailcli draft pessoa@gmail.com send
mailcli draft pessoa@gmail.com save destino@example.net "Assunto" "Texto do rascunho" arquivo.pdf
```

O corpo pode vir de `--body-file -` para ser lido da entrada padrão. `--local-search TERMO` filtra o cache já baixado; `search` executa uma busca remota na pasta indicada. Se a rede falhar durante `inbox`, o CLI tenta exibir a cópia local disponível. As ações aceitas por `act` são `ler`, `nao-lida`, `sinalizar`, `dessinalizar`, `excluir` e `arquivar`.

`mailcli inbox EMAIL --offline` abre somente o banco local: não solicita credenciais, inicia OAuth nem conecta ao IMAP. Exibe até 300 mensagens recentes por pasta, com corpos em cache limitados a 4 KiB; o cache não é um arquivo completo de e-mails. Use `--local-search TERMO` para filtrar o conteúdo já carregado. Sem cache para a pasta, o comando informa o problema e termina com código 1. `search` é sempre remoto e rejeita `--offline`.

Na TUI, escolha uma conta e pressione `O` para abrir usando apenas o cache, sem autenticação nem sincronização de rede. A tela identifica o modo offline e permite ler e filtrar mensagens e escolher pastas que já tenham cópia local; ações que exigem o servidor, como atualizar, buscar remotamente, alterar mensagens e enviar, ficam indisponíveis. Corpos não presentes no cache não são baixados.

Na leitura de mensagens, arraste o mouse para selecionar texto com o recurso de cópia do próprio terminal. A rolagem do corpo usa `↑`/`↓` ou `PgUp`/`PgDn`; o mouse fica disponível para seleção nessa tela.

Na composição da TUI, preencha destinatário, assunto e anexo e edite o corpo como um bloco de notas. `Enter` insere uma nova linha; setas, `Home`, `End`, `Backspace` e `Delete` permitem editar o texto. `Shift+Enter` envia, `F2` agenda e `Esc` salva o rascunho e volta. `F4` também envia em terminais que não distinguem `Shift+Enter` de `Enter`. O corpo aceita até 8 KiB e é salvo automaticamente durante pausas na digitação. O envio só ocorre após o atalho de envio; uma linha vazia continua sendo parte do texto.

## Recursos do MailCLI 2.0.0

As buscas do inbox aceitam `--from`, `--subject`, `--after AAAA-MM-DD` e `--before AAAA-MM-DD`. Salve esses critérios com `mailcli filter save EMAIL NOME ...` e aplique-os com `mailcli inbox EMAIL --filter NOME`. Use `--format csv` ou `--format json` para exportar os resultados da listagem. `mailcli read` mostra o corpo da mensagem como texto; `mailcli attachments` salva anexos e `mailcli export EMAIL UID` salva a mensagem completa no formato EML, sem sobrescrever arquivos existentes.

`mailcli batch EMAIL AÇÃO` aplica operações em várias mensagens após um critério explícito (`--all`, `--unread`, `--starred` ou `--category`). Ações destrutivas pedem confirmação no terminal; `--yes` confirma explicitamente. Para adiar uma mensagem até uma data, use `mailcli snooze EMAIL UID AAAA-MM-DD` e consulte ou remova adiamentos com `mailcli snooze EMAIL --list` e `--unsnooze UID`. `mailcli threads EMAIL` agrupa mensagens por assunto. `mailcli watch EMAIL` acompanha novas mensagens; `--once` faz uma única consulta e `--interval SEGUNDOS` ajusta o intervalo.

Configure uma assinatura com `mailcli signature EMAIL set "Nome"` e modelos com `mailcli template EMAIL save resposta --subject "Assunto" --body "Texto"`. Use `mailcli send ... --template resposta` para reutilizar um modelo, `--no-signature` para omitir a assinatura ou `--at "AAAA-MM-DD HH:MM"` para agendar o envio. No modo interativo, o envio pede confirmação; em execução sem terminal, informe `--yes`. A fila é executada por `mailcli schedule EMAIL run` ou enquanto `mailcli watch` estiver em execução; use `list` e `cancel ID` para gerenciá-la.

`mailcli keys list` mostra as ações configuráveis da TUI; `mailcli keys set AÇÃO TECLA` altera uma tecla e `mailcli keys reset` restaura os padrões. Para migrar contas e credenciais entre instalações, use `mailcli config export ARQUIVO` e `mailcli config import ARQUIVO`. Backups novos usam AES-256-GCM e PBKDF2-HMAC-SHA256 com parâmetros versionados e autenticados; o importador continua aceitando o formato anterior. Use uma senha de backup exclusiva, pois ela protege todos os segredos exportados. Segredos importados voltam ao cofre de credenciais do sistema. O layout binário e o benchmark dos parâmetros estão descritos em [BACKUP.md](BACKUP.md). A leitura de texto e anexos MIME valida as codificações suportadas; veja a [matriz de suporte e limitações](MIME.md).

## Aparência

A TUI usa por padrão a paleta escura Ukiyo-e das configurações locais do TFM e do Neovim. Para usar a paleta Mahiro, inicie com `MAILCLI_THEME=mahiro mailcli`; `MAILCLI_THEME=ukiyoe` seleciona explicitamente a paleta padrão. As cores são aproximadas para a paleta disponível no terminal.

## Contas

```sh
mailcli account-add pessoa@gmail.com
mailcli accounts
mailcli login pessoa@gmail.com
mailcli account-remove pessoa@gmail.com
```

Ao iniciar a TUI, selecione uma conta cadastrada com as setas e pressione Enter. Também é possível clicar uma vez na conta e duas vezes para entrar. Cadastrar a conta não define uma senha do MailCLI: no primeiro acesso, informe a senha usada pelo provedor de e-mail (alguns exigem uma senha específica de aplicativo) ou configure OAuth. Depois de autenticar com senha, o MailCLI tenta guardá-la no cofre criptografado do sistema; nas próximas execuções, basta selecionar a conta. Para contas OAuth, o token de renovação guardado no cofre atualiza o acesso sem abrir o navegador novamente. `A` cadastra uma conta. A barra lateral oferece Caixa de entrada, Sinalizados, Adiados, Enviados, Rascunhos, Compras, Importantes, Programados, Todos os e-mails, Spam e Lixeira. Pastas dependem dos nomes e recursos anunciados pelo servidor; Adiados e Programados aparecem quando a conta os fornece. Rascunhos locais abrem no editor. As categorias `1` a `6` alternam entre Principal, Social, Promoções, Atualizações, Fóruns e Compras; cada categoria mostra até 50 mensagens recentes. A sincronização baixa cabeçalhos primeiro; o corpo da mensagem é carregado ao abri-la. Compras é classificada pelos rótulos do Gmail ou por palavras de pedido no assunto. Nos demais provedores, as categorias usam regras locais de cabeçalhos e remetente. Clique na barra lateral para navegar, clique numa mensagem para selecioná-la e dê dois cliques para abrir. A roda do mouse move a seleção. Na lista, `/` filtra remetentes, assuntos, datas e corpos já carregados; depois pressione `G` para pesquisar no servidor IMAP pelo texto e mostrar até 300 resultados recentes. `U` mostra somente não lidas e `V` somente sinalizadas (os filtros podem ser combinados); `F` escolhe uma pasta IMAP; `L` atualiza a lista ou repete a busca remota; `M` abre Mais recursos; Enter abre a mensagem; `C` escreve; `S` troca de conta e `Q` sai. O menu `M` inclui filtros avançados e salvos, ações em lote nas mensagens visíveis, exportação CSV/JSON/EML, gerenciamento de assinatura, modelos, agendamentos e backup cifrado. Envios agendados vencidos são enviados enquanto a TUI está aberta e autenticada na conta; para processar a fila fora da TUI, use `mailcli schedule EMAIL run` ou `mailcli watch EMAIL`. A TUI também verifica novas mensagens a cada dois minutos enquanto está na lista normal. Senhas e segredos são digitados sem exibição e usam TLS com validação de certificado.

Na lista, `R` alterna lida/não lida, `*` sinaliza, `D` marca para exclusão e `E` arquiva. Na leitura, `R` responde, `F` encaminha e `A` baixa os anexos para uma pasta existente. Os nomes são sanitizados e os arquivos são criados sem sobrescrever itens existentes; cada anexo pode ter até 10 MiB. Nomes de anexo em `filename*` RFC 2231, incluindo continuações segmentadas codificadas, são decodificados para UTF-8, além dos parâmetros simples. A composição salva automaticamente destinatário, assunto, texto e caminho de um anexo local; Esc guarda o rascunho. Atualmente, cada mensagem aceita um anexo. Tab completa contatos usados recentemente. A sincronização periódica roda em segundo plano e mostra um aviso temporário quando encontra novas mensagens.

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

O banco e o cache local ficam em `$XDG_DATA_HOME/mailcli/mailcli.sqlite3` ou `~/.local/share/mailcli/mailcli.sqlite3`, criptografados por SQLCipher e com permissões privadas. A chave aleatória do banco fica protegida pela senha mestra no arquivo `.key` ao lado do banco; senhas e tokens OAuth continuam no cofre do sistema. Sem a senha mestra, o cache não é aberto em texto puro. A perda da senha ou do arquivo `.key` impede recuperar o cache; veja [segurança e retenção](CACHE_SECURITY.md). Cada pasta mantém localmente até 300 mensagens recentes, com o corpo em cache limitado a 4 KiB por mensagem. No Gmail, o mailcli consulta cada uma das seis categorias e baixa até 50 mensagens por categoria; nos demais provedores, classifica até 300 mensagens recentes e exibe no máximo 50 de cada categoria. A busca local examina o conteúdo baixado; a busca remota por `G` consulta o texto da pasta atual e traz até 300 cabeçalhos. Ao abrir um corpo que atingiu o limite do cache, o MailCLI o busca novamente e permite rolar até o limite de transferência de 2 MiB da resposta IMAP. A transferência de anexos recebidos e enviados limita cada arquivo a 10 MiB.

`make test` roda testes locais de armazenamento, migração, provedores e validação de parâmetros; não acessa contas reais.

Durante a sincronização, cada resposta IMAP tem limite de 2 MiB. Os `UID FETCH` são processados em lotes de até quatro respostas, com buffers ativos limitados a 16 MiB e liberados entre lotes. Uma resposta acima do limite aborta a sincronização; o cache anterior é preservado.

## P3: scripts, cópia em Enviados e disponibilidade local

Use `mailcli --json COMANDO ...` para obter o envelope comum de resultado, com
códigos 0 (sucesso), 1 (falha), 2 (argumentos inválidos) e 3 (SMTP aceitou, mas
cópia IMAP não confirmada). [Contrato e limitações JSON](CLI_JSON.md).

`mailcli sent-folder EMAIL set PASTA` habilita a cópia IMAP APPEND por conta;
`show` consulta e `clear` restaura a cópia gerenciada pelo provedor.
Confira [Enviados](ENVIADOS.md) antes de ativar para evitar duplicatas.

Cada mensagem da lista TUI tem `[H]` (corpo vazio/indisponível), `[P]` (prévia) ou
`[!]` (limite de corpo atingido). A CLI e as exportações informam o mesmo estado.
Nenhum desses estados promete que o MIME completo está disponível offline.
Veja [retenção e segurança do cache](CACHE_SECURITY.md), incluindo a avaliação
que adia a criptografia opcional do SQLite.

`make dist` e `make package` preparam tarballs e checksums em `build/dist`.
O [guia de distribuição](DISTRIBUICAO.md) explica instalação com `DESTDIR`,
compatibilidade das bibliotecas dinâmicas e o workflow de artifacts.
