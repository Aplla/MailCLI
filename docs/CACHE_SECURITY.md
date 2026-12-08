# Cache, retenção e avaliação de criptografia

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
resposta IMAP continua sendo 2 MiB para leitura de corpo. A busca local não usa
FTS5.

Rascunhos, assinaturas, modelos, contatos, filtros, adiamentos e agendamentos
têm retenção própria e não expiram com a janela de mensagens. Remover uma conta
remove seus registros por cascata; exportações e anexos permanecem onde o usuário
os salvou. Exclusão lógica não garante apagamento físico: páginas livres do
SQLite, WAL, snapshots, backups e SSDs podem conservar bytes anteriores.

## Proteção atual

O SQLite, seu WAL e os dados locais **não têm criptografia em repouso**. O
diretório usa permissões privadas e o banco usa modo 0600. Isso separa usuários
Unix comuns, mas não protege contra root, processo malicioso na mesma conta,
leitura do disco desmontado, cópias externas ou captura de memória/swap.
Senhas e tokens persistentes ficam no Secret Service; o backup cifrado de
configurações não cifra o cache nem inclui mensagens, rascunhos ou preferências
de Enviados. Consulte [BACKUP.md](BACKUP.md).

## Decisão P3: criptografia opcional adiada após avaliação

O objetivo proposto para uma futura opção é proteger cópias do banco e um disco
roubado quando a sessão estiver encerrada. Ela não pretende proteger conteúdo
contra root ou malware enquanto o usuário está autenticado. Criptografar o
volume pessoal/disco é a alternativa operacional atual; não habilitamos nem
alteramos configurações do sistema automaticamente.

Uma implementação futura deverá avaliar SQLite com criptografia de páginas
(incluindo WAL/journal) e sua licença, distribuição e custo. Cifrar apenas o campo
`body` deixaria metadados, rascunhos, páginas antigas e arquivos auxiliares expostos.

Gestão de chaves proposta: chave aleatória por banco, protegida pelo cofre do
sistema, com caminho opcional de desbloqueio por passphrase e KDF versionado.
O cofre indisponível deve falhar fechado, sem fallback para gravação em claro.
Não armazenar a chave no próprio banco, ao lado dele ou nos argumentos da CLI.
Definir antes da implementação recuperação/exportação da chave, rotação,
desbloqueio para uso offline e scripts, limpeza da memória e perda irrecuperável
quando chave e mecanismo de recuperação forem perdidos.

Critérios de aceitação futuros: migração atômica com espaço insuficiente e
interrupção, recuperação de backup, chave errada, inspeção de SQLite/WAL/temporários
sem conteúdo em claro, múltiplas conexões e comparação de desempenho. Nenhuma
biblioteca nova foi adicionada e nenhuma promessa de cache cifrado foi feita
nesta versão.
