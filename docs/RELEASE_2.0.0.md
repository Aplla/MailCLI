# MailCLI 2.0.0 — conclusão da P3

## Entregas

| Item P3 | Implementação |
| --- | --- |
| JSON e códigos de saída | Prefixo global `--json`, envelope versão 1, normalização de erros e resultado distinto para envio aceito com cópia não confirmada |
| Cache parcial visível | Estados por mensagem na CLI/TUI e metadados em CSV/JSON, sem inferir completude |
| Mensagens enviadas | Preferência por conta `sent-folder`; APPEND opcional dos mesmos bytes MIME; falha de cópia não provoca reenvio SMTP |
| Build e install | Separação preservada, READMEs corrigidos; manual/documentação instaláveis com `DESTDIR` |
| Distribuição | Tarballs fonte/binário, SHA-256, empacotamento determinístico e workflow de artifacts sem publicação automática |
| Retenção e dados em claro | Política documentada para mensagens, corpos, dados locais, anexos e remanescentes no SQLite/WAL |
| Avaliação de criptografia | Modelo de ameaça, proposta de gestão/recuperação de chaves e critérios de migração definidos; implementação opcional adiada |

## Compatibilidade

O esquema SQLite permanece na versão 12 e os formatos de backup continuam os
mesmos. Instalações existentes não precisam recriar contas nem apagar o cache.
A preferência de Enviados é local e não entra no backup de configurações atual.

O modo texto continua sendo o padrão. CSV ganha a coluna `body_availability`;
JSON de mensagens ganha metadados de cache. Scripts que dependem de colunas
posicionais precisam considerar a coluna nova. `--json` adiciona um envelope
novo; o conteúdo textual dos comandos não é uma API estável. Código 3 significa
envio aceito com cópia não confirmada, e nunca deve ser tratado como pedido de
reenvio. `schedule run` e `watch` passam a propagar erros de envio/agendamento.

## Verificação

Os testes incluem contrato JSON de ajuda para todos os comandos, listagem offline
estruturada, caracteres inválidos/escapes, captura simultânea de stdout/stderr
acima do limite, preferências de Enviados, ausência de reenvio de agendamento
aceito, integração TLS de APPEND (com anexo, rejeição, resposta perdida e hostname
inválido), build a partir do pacote fonte e instalação em staging.

Comandos de referência: `make test`, `make integration-test`,
`make asan-ubsan-test`, `python3 tests/integration/test_distribution.py`,
`make dist package`. O relatório de execução da tarefa informa quais foram
executados; a existência destes comandos não é prova de aprovação em qualquer
ambiente.

### Execução local em 08/12/2026

- GCC 16.2.1: `make test` aprovado, sem warnings na compilação verificada.
- Integração IMAP/SMTP TLS aprovada, inclusive APPEND; a mesma suíte passou
  compilada com `-fsanitize=address,undefined`.
- `python3 tests/integration/test_distribution.py --sanitizers` aprovado:
  tarballs reproduzíveis, checksums, árvore fonte sem `.git`/objetos prévios,
  testes normais, instalação com `DESTDIR` e suíte ASan/UBSan.
- LeakSanitizer inicialmente falhou por restrição de `ptrace` no sandbox. A
  repetição fora dessa restrição passou mantendo a detecção de vazamentos ativa.
- `git diff --check` aprovado; o executável informa `MailCLI 2.0.0`.
- Clang não estava instalado localmente. A execução dos workflows remotos e
  instalações em outras distribuições não foram verificadas nesta sessão.

Logs locais ficam em `build/validation-unit.log`,
`build/validation-protocol-sanitizers.log` e
`build/validation-distribution-unrestricted.log` (artefatos ignorados pelo Git).

## Limitações mantidas

- Cache e rascunhos sem criptografia em repouso; busca local sem FTS5.
- JSON tem array tipado para listagens; outros comandos usam campos de texto.
- JSON não inicia autenticação interativa nem prompts de passphrase; `watch`
  exige `--once` nesse modo.
- APPEND exige pasta existente; sem descoberta de SPECIAL-USE, conversão de
  mailbox Unicode ou recuperação automática da cópia.
- Interrupções após aceitação SMTP e antes da persistência local continuam
  deixando resultado ambíguo; não há garantia de entrega exatamente uma vez.
- Autenticação/renovação OAuth síncronas na TUI e refatorações maiores da P2
  continuam pendentes. A mudança para 2.0.0 não as declara resolvidas.
- Tarballs binários dependem das bibliotecas da distribuição de compilação;
  não foram criados pacotes nativos `.deb`/`.rpm` nem assinatura de release.

Guias: [CLI JSON](CLI_JSON.md), [Enviados](ENVIADOS.md),
[Cache e segurança](CACHE_SECURITY.md), [Distribuição](DISTRIBUICAO.md).
