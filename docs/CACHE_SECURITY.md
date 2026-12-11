# Cache, retenção e criptografia

## Disponibilidade observável

O cache é uma janela recente, não um arquivo completo de e-mails. Cada pasta
mantém até 300 registros por conta, identificados também por UIDVALIDITY/UID.
Uma atualização bem-sucedida substitui a janela dessa pasta em transação;
mensagens que saem da janela deixam de estar disponíveis offline. A mudança de
UIDVALIDITY invalida a identidade anterior. Não existe TTL nem limite agregado
de disco: pastas que não voltam a ser sincronizadas podem permanecer guardadas.

O corpo persistido tem no máximo **4095 bytes**, mais o terminador C. Cabeçalhos
também têm buffers limitados. Corpos maiores carregados durante a leitura ficam
em memória para aquela visualização e não transformam o cache em arquivo
completo. Anexos e EML exportados são arquivos separados, não administrados pela
retenção do cache.

| JSON / CLI | Marca TUI | Interpretação |
| --- | --- | --- |
| `empty_or_unavailable` | `[H]` | Sem texto de corpo no cache; pode ser vazio, não baixado ou MIME não extraído |
| `preview` | `[P]` | Texto local disponível, sem garantia de completude |
| `limit_reached` | `[!]` | Prévia atingiu 4095 bytes; pode estar truncada |

Não inferimos completude de um corpo curto: o formato atual do banco não guarda
essa prova. A TUI avisa ao mostrar a prévia local; online pode buscar novamente
o corpo. Offline, busca e leitura limitam-se aos campos presentes. O teto de
resposta IMAP continua sendo 2 MiB para leitura de corpo. O índice FTS5 pesquisa
remetente, assunto, data e o corpo atualmente armazenado (até 4095 bytes); não
recupera conteúdo que não está no cache nem indexa anexos.

Rascunhos, assinaturas, modelos, contatos, filtros, adiamentos e agendamentos
têm retenção própria e não expiram com a janela de mensagens. Remover uma conta
remove seus registros por cascata; exportações e anexos permanecem onde o usuário
os salvou. Exclusão lógica não garante apagamento físico de páginas, snapshots,
backups ou cópias antigas em SSDs.

## Proteção em repouso

O banco, o índice FTS5, WAL e journals são criptografados por SQLCipher. Cada
arquivo recebe uma chave aleatória de 256 bits gerada pelo OpenSSL e guardada no
Secret Service. O registro é associado ao caminho do banco por um identificador
SHA-256; a chave não é escrita no banco, em arquivo auxiliar ou nos argumentos
da CLI. Buffers de chave da aplicação são limpos após configurar a conexão e
`cipher_memory_security` é habilitado. O banco e os temporários de migração usam
permissão 0600, e o diretório de dados usa 0700.

O cofre bloqueado, indisponível, sem a chave de um banco já cifrado, ou uma chave
incorreta faz a abertura falhar. Não há fallback para SQLite em claro. Na primeira
abertura, um banco SQLite legado é exportado para um arquivo SQLCipher temporário
no mesmo diretório; só depois da exportação, fechamento e `fsync` a migração troca
o arquivo por `rename`. Um lock file privado serializa a preparação e migração
entre processos MailCLI. Uma interrupção antes da troca preserva o banco original;
o temporário da exportação já contém dados cifrados, nunca uma cópia em claro.

A chave não tem mecanismo próprio de exportação ou recuperação. Se o item do
Secret Service for perdido, o cache cifrado não pode ser recuperado; o usuário
precisa restaurar a chave do cofre ou remover o cache e sincronizar novamente
quando tiver acesso à conta. O MailCLI não remove nem substitui automaticamente
um banco cifrado cuja chave esteja ausente. O banco não está incluído no backup
de configurações: consulte [BACKUP.md](BACKUP.md). Anexos e EML exportados são
arquivos separados e não são cifrados pelo SQLCipher.

Essa proteção reduz a exposição de cópias do banco e do disco quando a sessão
está encerrada. Não protege contra root, malware no processo autenticado, captura
de memória/swap, nem contra leitura enquanto o usuário está usando o programa.
Também não é apagamento seguro de SSDs, snapshots ou cópias antigas. Criptografar
o volume pessoal continua sendo uma proteção complementar adequada.
