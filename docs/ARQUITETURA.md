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

A CLI e a TUI chamam os mesmos casos de uso de envio SMTP, alteração de mensagens e listagem de pastas por `application.h`; esse módulo valida os argumentos de operação e delega transporte a `network.c`. A TUI executa sincronização, busca, alteração, listagem de pastas, busca de corpo, download/exportação e envio em workers. Workers não chamam ncurses nem escrevem no SQLite; a thread principal consome seus resultados e persiste as mudanças. Ao encerrar, sincronização, listagem, envio, busca, corpo, anexos, exportação e ações recebem cancelamento cooperativo; suas threads são aguardadas com `pthread_join` antes de limpar estruturas compartilhadas. Ações em lote verificam cancelamento entre UIDs, preservando a identificação das operações já confirmadas. A autenticação IMAP e a autorização/renovação OAuth usam `auth_task.c`: o worker possui cópias das entradas e a thread da TUI mantém um diálogo de progresso, redimensionamento, código de confirmação e cancelamento por Esc. É um fluxo modal; a fila unificada de tarefas continua prevista para P2. Dados associados a mensagens remotas usam conta + mailbox + UIDVALIDITY + UID. Dados locais são versionados por migrações; escrita de cache ocorre em transação SQLite.

Na sincronização e na busca remota, cada resposta de cabeçalho IMAP é limitada a 2 MiB. Os `UID FETCH` são processados em lotes de até quatro respostas; a capacidade total dos buffers de resposta ativos por tarefa não excede 16 MiB, e os buffers são liberados antes do próximo lote. O orçamento cobre esses buffers, não toda a memória do processo, de libcurl/TLS ou das estruturas de mensagens. A resposta inicial de SEARCH também é limitada a 2 MiB e liberada antes dos FETCH.

Somente uma consulta completa publica mensagens. Respostas SEARCH ausentes ou com UIDs inválidos falham; não são interpretadas como caixa vazia. Falha de FETCH, limite excedido ou falha de alocação descarta o resultado em preparação. A sincronização retorna `MAIL_SYNC_COMPLETE` (0), `MAIL_SYNC_ERROR` (-1) ou `MAIL_SYNC_INCOMPLETE` (-2, quando a lista de UIDs foi obtida mas o snapshot não foi concluído). Nos dois casos de falha, contagem e UIDVALIDITY de saída são zero e o chamador deve ignorar o array de saída; o cache anterior não é substituído, inclusive quando o servidor mudou UIDVALIDITY. A busca remota também retorna contagem zero em caso de falha. Uma caixa legitimamente vazia continua sendo um resultado completo.

A CLI pode exibir a cópia anterior com aviso em stderr e código 0 quando há cache; isso indica sucesso da consulta com fallback local, não sincronização remota bem-sucedida. Sem cache, retorna falha. A TUI mantém as mensagens anteriores e apresenta aviso. Nenhuma interface mescla os dados de uma sincronização incompleta com os dados persistidos. Essa política é conservadora: mesmo uma única mensagem removida durante FETCH exige uma nova consulta para atualizar a lista.

Ao trocar de conta ou encerrar a TUI, a thread sinaliza cancelamento à transferência libcurl, aguarda a resposta da thread com `pthread_join` e só então limpa os dados compartilhados. A thread de rede não toca em ncurses.

## Fluxos principais

- **Sincronização:** ler capacidades, conectar com TLS validado, autenticar, enumerar mailboxes, selecionar, comparar UIDVALIDITY, atualizar metadados e buscar corpo sob demanda. UIDNEXT está previsto na P2; CONDSTORE/QRESYNC fazem parte da expansão planejada para P3.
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

A P1 está concluída na versão 2.1.0. A P2 continua com pendências: expansão
dos casos de uso compartilhados, fila unificada de tarefas e divisão adicional
dos módulos grandes, além das demais validações do plano. A fila completa e
a navegação geral durante autenticação não são implementadas pelo diálogo modal.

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
