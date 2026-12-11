# Arquitetura MailCLI

## Estado atual

A árvore contém interface de linha de comando, TUI ncursesw, persistência SQLite para contas e até 300 mensagens recentes por pasta, detecção de provedores e transporte IMAP/SMTP por libcurl. A sessão ativa reutiliza a credencial durante atualização e envio. Conta, mailbox, UIDVALIDITY e UID identificam a cópia local, que é atualizada em uma transação SQLite; UIDNEXT por conta/pasta orienta a descoberta de UIDs novos, enquanto a reconciliação de membros atualiza flags e detecta remoções. Quando o servidor anuncia CONDSTORE, o MailCLI persiste HIGHESTMODSEQ por pasta e usa `UID FETCH ... CHANGEDSINCE` para buscar alterações de flags, mantendo a reconciliação de membros e o fallback tradicional. A TUI executa tarefas de rede em uma fila limitada de workers e integra os resultados no laço principal. As mensagens têm categoria persistida: Gmail fornece rótulos via `X-GM-LABELS`, outros provedores usam regras locais de cabeçalhos. A busca offline usa FTS5 sobre remetente, assunto, data e corpo em cache. Há filtros locais sobre as mensagens carregadas, ações de marcação, arquivo, exclusão, resposta, encaminhamento, rascunhos e envio/recebimento MIME de anexos. A TUI navega com teclado e mouse.

## Camadas implementadas

```text
CLI / TUI
    ↓ casos de uso compartilhados
`application.c` e `mailbox_service.c`
    ├── `task_queue.c` → fila FIFO limitada usada pelas tarefas da TUI e autenticação
    ├── `mail_session.c` / `mail_tasks.c` → sessão e integração dos resultados no chamador
    ├── `backup.c` → exportação/importação criptografada, sem dependência da CLI
    └── `network.c` → transporte libcurl e interface interna
          ├── `imap.c` → comandos e sincronização IMAP
          ├── `smtp.c` → envio SMTP
          └── `mime.c` → parser MIME limitado
`storage.c` → SQLite, migrações, cache, FTS5 e checkpoints UIDNEXT/HIGHESTMODSEQ
`auth_task.c` / `oauth.c` → tarefas de autenticação, OAuth e libsecret
```

A CLI e a TUI compartilham os casos de uso de envio, alteração, pastas, sincronização, busca, leitura e backup pelas interfaces de `application.h`, `mailbox_service.h` e `backup.h`. A fila FIFO tem quatro workers e aceita até dezesseis handles pendentes; payloads pertencem ao chamador até `join`. Os callbacks de rede não chamam ncurses nem escrevem no SQLite. A thread da TUI consome resultados, verifica conta/mailbox antes de aplicar resultados que podem ficar obsoletos e persiste mudanças locais. Cancelamento é cooperativo e o encerramento aguarda tarefas antes de liberar estado. Ações em lote verificam cancelamento entre UIDs, preservando a identificação das operações já confirmadas. A autenticação IMAP e a autorização/renovação OAuth também submetem o trabalho à fila; o diálogo modal mantém progresso, redimensionamento, código de confirmação e cancelamento por Esc. Dados associados a mensagens remotas usam conta + mailbox + UIDVALIDITY + UID. Dados locais são versionados por migrações; escrita de cache ocorre em transação SQLite.

Na sincronização e na busca remota, cada resposta de cabeçalho IMAP é limitada a 2 MiB. Os `UID FETCH` são processados em lotes de até quatro respostas; a capacidade total dos buffers de resposta ativos por tarefa não excede 16 MiB, e os buffers são liberados antes do próximo lote. O orçamento cobre esses buffers, não toda a memória do processo, de libcurl/TLS ou das estruturas de mensagens. A resposta inicial de SEARCH também é limitada a 2 MiB e liberada antes dos FETCH.

Somente uma consulta completa publica mensagens. Respostas SEARCH ausentes ou com UIDs inválidos falham; não são interpretadas como caixa vazia. Falha de FETCH, limite excedido ou falha de alocação descarta o resultado em preparação. A sincronização retorna `MAIL_SYNC_COMPLETE` (0), `MAIL_SYNC_ERROR` (-1) ou `MAIL_SYNC_INCOMPLETE` (-2, quando a lista de UIDs foi obtida mas o snapshot não foi concluído). Nos dois casos de falha, contagem e UIDVALIDITY de saída são zero e o chamador deve ignorar o array de saída; o cache anterior não é substituído, inclusive quando o servidor mudou UIDVALIDITY. A busca remota também retorna contagem zero em caso de falha. Uma caixa legitimamente vazia continua sendo um resultado completo.

A CLI pode exibir a cópia anterior com aviso em stderr e código 0 quando há cache; isso indica sucesso da consulta com fallback local, não sincronização remota bem-sucedida. Sem cache, retorna falha. A TUI mantém as mensagens anteriores e apresenta aviso. Nenhuma interface mescla os dados de uma sincronização incompleta com os dados persistidos. Essa política é conservadora: mesmo uma única mensagem removida durante FETCH exige uma nova consulta para atualizar a lista.

Ao trocar de conta ou encerrar a TUI, as tarefas de rede recebem cancelamento cooperativo; a fila conclui as tarefas e os handles são aguardados antes de limpar dados compartilhados. A thread de rede não toca em ncurses. Operações já confirmadas pelo servidor não podem ser revertidas pelo cancelamento.

## Fluxos principais

- **Sincronização:** conectar com TLS validado, autenticar, consultar capacidades, comparar UIDVALIDITY, atualizar metadados e buscar corpo sob demanda. UIDNEXT é armazenado por conta/pasta (esquema 13) e usado para descobrir UIDs novos sem pressupor sequência; a listagem de membros ainda é reconciliada para detectar remoções e undelete. HIGHESTMODSEQ passou a ser armazenado no esquema 15; com CONDSTORE, flags de mensagens existentes usam CHANGEDSINCE e, sem suporte ou após rejeição, usam FETCH FLAGS completo. QRESYNC ainda não é utilizado.
- **Envio:** `mail_application_send` valida a solicitação e delega composição/transporte MIME a libcurl SMTP Submission com TLS e autenticação. No modo TUI, a tarefa retorna ao laço principal enquanto o envio continua; o resultado atualiza contato/rascunho na thread principal. Por padrão, a cópia em Enviados depende do provedor. A preferência por conta `sent-folder` habilita IMAP `APPEND` dos mesmos bytes MIME após aceitação SMTP. Falha da cópia é um resultado distinto e não provoca reenvio; veja [Enviados](ENVIADOS.md).
- **Busca:** a busca local FTS5 opera sobre os campos armazenados e limita-se ao corpo presente no cache; busca remota continua usando critérios IMAP do servidor.

## Fases

Concluídos: fundação, TUI, contas/provedores, OAuth, cópia local recente, atualização incremental, categorias, pastas e flags, respostas/encaminhamentos, rascunhos, busca e envio/recebimento de anexos. Caixa unificada não faz parte do escopo. Para comandos CLI e atalhos atuais, consulte [utilização](UTILIZACAO.md).

## Contratos de apresentação e distribuição

`cli_output.c` implementa o envelope JSON, com captura limitada em memória e
códigos de saída normalizados. O comando é executado em um processo filho;
stdout/stderr são consumidos simultaneamente para evitar bloqueio de pipe.
`application.c` também centraliza a leitura da preferência de Enviados e a
classificação conservadora da disponibilidade do corpo no cache.
`include/version.h` é a fonte de versão para o executável e para os tarballs.

A P1 foi concluída na versão 2.1.0. A versão 2.2.0 extraiu serviços compartilhados de caixa, leitura, busca e backup; migrou tarefas de rede e autenticação para a fila limitada; separou transporte, IMAP, SMTP e MIME; e adicionou checkpoint UIDNEXT. A versão 2.3.0 adiciona FTS5, SQLCipher, busca JSON tipada, descoberta de Enviados por SPECIAL-USE/UTF-7, pacotes locais Debian/Arch e atualização de flags com CONDSTORE. QRESYNC não está implementado; detalhes da chave e migração do cache estão em [segurança e retenção](CACHE_SECURITY.md). O diálogo de autenticação continua modal.

## Autenticação e cancelamento em 2.1.0

`auth_task.c` não acessa SQLite nem ncurses. A thread principal recebe avisos e
solicitações de código; resultados só são copiados depois de `pthread_join`.
Acesso ao cofre durante autorização OAuth usa `GCancellable`. A seleção inicial
do modo de login e as consultas locais de credenciais ainda usam os auxiliares
síncronos do cofre; a rede de autenticação/autorização é executada no worker.

HTTP OAuth usa cancelamento na transferência; callback do navegador e espera
entre consultas de device-code verificam cancelamento em intervalos de até
100 ms. Transferências IMAP observam o sinal cooperativo via libcurl; não se
promete interrupção instantânea em todas as fases de resolução/TLS/sistema.
Timeouts continuam limitando operações que não consigam observar o sinal de
imediato. Não há `pthread_cancel` nem liberação de estado antes do join.

A validade do acesso vem de `expires_in`, com margem de 10% limitada a 60 s.
Sem esse campo, a política conservadora usa 300 s; durações maiores são limitadas
a 24 h para renovação, e valores presentes inválidos são rejeitados. O prazo é
calculado ao receber o token. Renovação da TUI não inicia silenciosamente um
novo consentimento: se falhar, pede nova entrada. O token obtido é validado por
IMAP antes de publicação. Rejeições de autenticação reconhecidas invalidam o
prazo para a próxima operação, sem repetir automaticamente envio ou ações.

Cancelamento de ações não desfaz comandos já confirmados pelo servidor; perda
de resposta pode deixar resultado remoto ambíguo. A próxima sincronização
reconcilia flags. Cancelamento de anexos/exportação remove arquivos incompletos
criados pela operação quando detectado durante a gravação; arquivos preexistentes
não são sobrescritos. Os testes usam somente serviços locais simulados.
