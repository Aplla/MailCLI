# Arquitetura MailCLI

## Estado atual

A árvore contém interface de linha de comando, TUI ncursesw, persistência SQLite para contas e até 300 mensagens recentes por pasta, detecção de provedores e transporte IMAP/SMTP por libcurl. A sessão ativa reutiliza a credencial durante atualização e envio. UIDVALIDITY, pasta e UID identificam a cópia local, que é atualizada em uma transação SQLite. A sincronização atualiza flags de mensagens já armazenadas e reutiliza seus corpos; cabeçalhos e corpos em cache não são baixados novamente, enquanto mensagens novas recebem cabeçalhos. A consulta periódica roda em thread e a TUI integra os resultados no laço principal. As mensagens têm categoria persistida: Gmail fornece rótulos via `X-GM-LABELS`, outros provedores usam regras locais de cabeçalhos. Há filtros locais sobre as mensagens carregadas, ações de marcação, arquivo, exclusão, resposta, encaminhamento, rascunhos e envio/recebimento MIME de anexos. A TUI navega com teclado e mouse.

## Camadas implementadas

```text
TUI (ncursesw)
    ↓ eventos e modelos de apresentação
Aplicação (`src/application.c`: envio, ações de mensagem e listagem de pastas)
    ├── Portas de rede → adaptador IMAP / SMTP
    ├── Portas de armazenamento → SQLite / cache de corpos e anexos
    ├── Porta de segredos → libsecret / prompt
    └── MIME → parser próprio limitado, com suporte a `filename*` RFC 2231 e continuações codificadas
```

A CLI e a TUI chamam os mesmos casos de uso de envio SMTP, alteração de mensagens e listagem de pastas por `application.h`; esse módulo valida os argumentos de operação e delega transporte a `network.c`. A TUI executa sincronização, busca, alteração, listagem de pastas, busca de corpo, download/exportação e envio em workers. Workers não chamam ncurses nem escrevem no SQLite; a thread principal consome seus resultados e persiste as mudanças. Ao encerrar, sincronização, listagem e envio recebem cancelamento cooperativo, e suas threads são aguardadas com `pthread_join` antes de limpar estruturas compartilhadas. O fluxo inicial de autenticação/OAuth continua síncrono. Dados associados a mensagens remotas usam conta + mailbox + UIDVALIDITY + UID. Dados locais são versionados por migrações; escrita de cache ocorre em transação SQLite.

Cada resposta IMAP de sincronização é limitada a 2 MiB. Os `UID FETCH` são processados em lotes de até quatro respostas; a capacidade total dos buffers ativos por lote não excede 16 MiB. Os buffers são liberados antes do próximo lote. Se uma resposta ultrapassar o limite, a sincronização falha e o resultado não substitui o cache.

Ao trocar de conta ou encerrar a TUI, a thread sinaliza cancelamento à transferência libcurl, aguarda a resposta da thread com `pthread_join` e só então limpa os dados compartilhados. A thread de rede não toca em ncurses.

## Fluxos principais

- **Sincronização:** ler capacidades, conectar com TLS validado, autenticar, enumerar mailboxes, selecionar, comparar UIDVALIDITY/UIDNEXT, atualizar metadados e buscar corpo sob demanda. CONDSTORE/QRESYNC são otimizações opcionais.
- **Envio:** `mail_application_send` valida a solicitação e delega composição/transporte MIME a libcurl SMTP Submission com TLS e autenticação. No modo TUI, a tarefa retorna ao laço principal enquanto o envio continua; o resultado atualiza contato/rascunho na thread principal. Por padrão, a cópia em Enviados depende do provedor. A preferência por conta `sent-folder` habilita IMAP `APPEND` dos mesmos bytes MIME após aceitação SMTP. Falha da cópia é um resultado distinto e não provoca reenvio; veja [Enviados](ENVIADOS.md).
- **Busca:** filtros locais percorrem campos das mensagens já carregadas, incluindo somente o corpo presente no cache; não há índice FTS5.

## Fases

Concluídos: fundação, TUI, contas/provedores, OAuth, cópia local recente, atualização incremental, categorias, pastas e flags, respostas/encaminhamentos, rascunhos, busca e envio/recebimento de anexos. Caixa unificada não faz parte do escopo. Para comandos CLI e atalhos atuais, consulte [utilização](UTILIZACAO.md).

## Contratos de apresentação e distribuição

`cli_output.c` implementa o envelope JSON, com captura limitada em memória e
códigos de saída normalizados. O comando é executado em um processo filho;
stdout/stderr são consumidos simultaneamente para evitar bloqueio de pipe.
`application.c` também centraliza a leitura da preferência de Enviados e a
classificação conservadora da disponibilidade do corpo no cache.
`include/version.h` é a fonte de versão para o executável e para os tarballs.

A P2 continua com pendências: autenticação inicial e renovação OAuth síncronas
na TUI, fila unificada de tarefas e divisão adicional dos módulos grandes.
A versão 2.0.0 não declara essas refatorações concluídas.
