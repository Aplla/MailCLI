# Arquitetura MAILCLI

## Estado atual

A árvore contém interface de linha de comando, TUI ncursesw, persistência SQLite para contas e até 300 mensagens recentes por pasta, detecção de provedores e transporte IMAP/SMTP por libcurl. A sessão ativa reutiliza a credencial durante atualização e envio. UIDVALIDITY, pasta e UID identificam a cópia local, que é atualizada em uma transação SQLite. A atualização incremental reutiliza corpos em cache e baixa apenas UIDs novos; a consulta periódica roda em thread e a TUI integra os resultados no laço principal. As mensagens têm categoria persistida: Gmail fornece rótulos via `X-GM-LABELS`, outros provedores usam regras locais de cabeçalhos. Há busca local, ações de marcação, arquivo, exclusão, resposta, encaminhamento, rascunhos e envio/recebimento MIME de anexos. A TUI navega com teclado e mouse.

## Camadas previstas

```text
TUI (ncursesw)
    ↓ eventos e modelos de apresentação
Aplicação (casos de uso, estado, coordenação assíncrona)
    ├── Portas de rede → adaptador IMAP / SMTP
    ├── Portas de armazenamento → SQLite / cache de corpos e anexos
    ├── Porta de segredos → libsecret / prompt
    └── MIME → biblioteca madura
```

A TUI delega persistência e rede aos módulos correspondentes. Consultas de sincronização rodam em uma thread dedicada; apenas a thread principal atualiza ncurses e SQLite. Dados associados a mensagens remotas usam conta + mailbox + UIDVALIDITY + UID. Dados locais são versionados por migrações; escrita de cache ocorre em transação SQLite.

## Fluxos principais

- **Sincronização:** ler capacidades, conectar com TLS validado, autenticar, enumerar mailboxes, selecionar, comparar UIDVALIDITY/UIDNEXT, atualizar metadados e buscar corpo sob demanda. CONDSTORE/QRESYNC são otimizações opcionais.
- **Envio:** compor modelo MIME, validar destinatários/anexos, submeter via SMTP Submission com TLS e autenticação, registrar resultado e salvar cópia enviada conforme configuração do servidor.
- **Busca:** combinar filtros estruturados sobre metadados e FTS5 para conteúdos locais; expor claramente se o corpo está no cache.

## Fases

Concluídos: fundação, TUI, contas/provedores, OAuth, cópia local recente, atualização incremental, categorias, pastas e flags, respostas/encaminhamentos, rascunhos, busca e envio/recebimento de anexos. Caixa unificada não faz parte do escopo. Para comandos CLI e atalhos atuais, consulte [utilização](UTILIZACAO.md).
