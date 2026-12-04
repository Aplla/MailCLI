# Arquitetura MailCLI

## Estado atual

A árvore contém interface de linha de comando, TUI ncursesw, persistência SQLite para contas e até 300 mensagens recentes por pasta, detecção de provedores e transporte IMAP/SMTP por libcurl. A sessão ativa reutiliza a credencial durante atualização e envio. UIDVALIDITY, pasta e UID identificam a cópia local, que é atualizada em uma transação SQLite. A sincronização atualiza flags de mensagens já armazenadas e reutiliza seus corpos; cabeçalhos e corpos em cache não são baixados novamente, enquanto mensagens novas recebem cabeçalhos. A consulta periódica roda em thread e a TUI integra os resultados no laço principal. As mensagens têm categoria persistida: Gmail fornece rótulos via `X-GM-LABELS`, outros provedores usam regras locais de cabeçalhos. Há filtros locais sobre as mensagens carregadas, ações de marcação, arquivo, exclusão, resposta, encaminhamento, rascunhos e envio/recebimento MIME de anexos. A TUI navega com teclado e mouse.

## Camadas previstas

```text
TUI (ncursesw)
    ↓ eventos e modelos de apresentação
Aplicação (casos de uso, estado, coordenação assíncrona)
    ├── Portas de rede → adaptador IMAP / SMTP
    ├── Portas de armazenamento → SQLite / cache de corpos e anexos
    ├── Porta de segredos → libsecret / prompt
    └── MIME → parser próprio limitado, com suporte a `filename*` RFC 2231 e continuações codificadas
```

A TUI delega persistência e rede aos módulos correspondentes. Consultas de sincronização rodam em uma thread dedicada; apenas a thread principal atualiza ncurses e SQLite. Dados associados a mensagens remotas usam conta + mailbox + UIDVALIDITY + UID. Dados locais são versionados por migrações; escrita de cache ocorre em transação SQLite.

Cada resposta IMAP de sincronização é limitada a 2 MiB. Os `UID FETCH` são processados em lotes de até quatro respostas; a capacidade total dos buffers ativos por lote não excede 16 MiB. Os buffers são liberados antes do próximo lote. Se uma resposta ultrapassar o limite, a sincronização falha e o resultado não substitui o cache.

Ao trocar de conta ou encerrar a TUI, a thread sinaliza cancelamento à transferência libcurl, aguarda a resposta da thread com `pthread_join` e só então limpa os dados compartilhados. A thread de rede não toca em ncurses.

## Fluxos principais

- **Sincronização:** ler capacidades, conectar com TLS validado, autenticar, enumerar mailboxes, selecionar, comparar UIDVALIDITY/UIDNEXT, atualizar metadados e buscar corpo sob demanda. CONDSTORE/QRESYNC são otimizações opcionais.
- **Envio:** compor modelo MIME, validar destinatários/anexos e submeter via SMTP Submission com TLS e autenticação. Não há operação IMAP `APPEND` para salvar uma cópia em Enviados; a pasta depende do comportamento do servidor.
- **Busca:** filtros locais percorrem campos das mensagens já carregadas, incluindo somente o corpo presente no cache; não há índice FTS5.

## Fases

Concluídos: fundação, TUI, contas/provedores, OAuth, cópia local recente, atualização incremental, categorias, pastas e flags, respostas/encaminhamentos, rascunhos, busca e envio/recebimento de anexos. Caixa unificada não faz parte do escopo. Para comandos CLI e atalhos atuais, consulte [utilização](UTILIZACAO.md).
