# CLI para scripts

Todos os comandos CLI aceitam o prefixo global `--json`, inclusive ajuda,
versão, comandos locais e respostas de erro. A TUI não usa esse formato.

```sh
mailcli --json accounts
mailcli --json inbox pessoa@example.org --offline
mailcli --json send pessoa@example.org --to destino@example.org --subject Teste --body Texto --yes
mailcli --json watch pessoa@example.org --once
```

O processo escreve **um objeto JSON** em stdout quando termina. O contrato é:

```json
{
  "schema_version": 1,
  "ok": true,
  "exit_code": 0,
  "error_code": null,
  "output": "texto da operação",
  "diagnostics": "",
  "output_truncated": false,
  "data": null
}
```

`output` e `diagnostics` contêm texto localizado e escapado; não são campos
estáveis para parsing. `data` contém arrays tipados para `accounts`, `contacts`,
`folders`, `inbox`, `search`, `filter list EMAIL` e `template EMAIL list`
(essas listagens selecionam `--format json` automaticamente). `--version`
retorna `data: {"version":"..."}`. Contas são objetos com `email`, `display_name`, `imap_host`,
`imap_port`, `smtp_host` e `smtp_port`; contatos são objetos com `email`; pastas
são strings; filtros e modelos também são arrays de nomes. Mensagens são objetos com UID, flags e cabeçalhos/corpo em cache,
incluindo a disponibilidade do corpo. Esses arrays usam JSON nativo e não
dependem do texto localizado em `output`. Nos demais comandos, `data` é `null`.
`--format csv|json` explícito continua disponível nas listagens, sem envelope
se o prefixo `--json` não for usado.

| Saída | `error_code` | Significado |
| --- | --- | --- |
| 0 | `null` | Operação concluída |
| 1 | `operation_failed` | Falha operacional, de armazenamento, autenticação ou rede |
| 2 | `invalid_arguments` | Uso inválido |
| 3 | `sent_copy_unconfirmed` | SMTP aceitou; a cópia IMAP não foi confirmada. **Não reenviar.** |
| 128 + sinal | `interrupted` | Comando JSON interrompido por sinal |

Os códigos 0–3 também se aplicam ao modo texto. Em um lote de agendamentos,
uma falha de envio tem precedência (1) sobre avisos de cópia (3); agendamentos
aceitos pelo SMTP são retirados da fila em ambos os casos. Falhas SMTP após
perda de conexão podem ser ambíguas: código 1 não autoriza repetir envios sem
verificar o servidor.

JSON não abre prompts ou um novo fluxo de OAuth. Execute `mailcli login EMAIL`
interativamente antes; credenciais no cofre e renovação de token existente
continuam disponíveis. Comandos que precisam de um segredo digitado, como
backup cifrado, retornam erro neste modo. Não passe senhas em argumentos ou
variáveis de ambiente para contornar isso. `send` e operações destrutivas que
solicitam confirmação continuam exigindo `--yes` quando aplicável.

`watch` exige `--once` no modo JSON: use seu agendador para repeti-lo. A saída é
capturada em memória, sem arquivo temporário, com limite de 8 MiB por stream;
o excedente é drenado e `output_truncated` torna-se `true`. Isso não altera o
resultado da operação, evitando que uma limitação da apresentação provoque um
reenvio. Se a serialização não puder alocar seu objeto principal, a resposta
mínima preserva `exit_code` e informa `serialization_failed: true`.

Mensagens incluem `body_availability`, `cached_body_bytes` e `cache_body_limit`.
Consulte [a política do cache](CACHE_SECURITY.md) antes de interpretar uma prévia
como mensagem completa. A saída pode conter conteúdo privado; cabe ao script
proteger seu destino.
