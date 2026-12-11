# Cópias de mensagens enviadas

SMTP confirma a aceitação da mensagem para entrega. Essa confirmação não implica
que uma cópia tenha sido criada na pasta IMAP Enviados. Alguns serviços já fazem
isso, outros dependem do cliente. O MailCLI mantém o comportamento padrão de
deixar a cópia a cargo do provedor.

Para um servidor que **não** salva cópias, configure uma pasta existente:

```sh
mailcli folders pessoa@example.org
mailcli sent-folder pessoa@example.org discover
mailcli sent-folder pessoa@example.org set 'Sent Items'
mailcli sent-folder pessoa@example.org show
mailcli sent-folder pessoa@example.org clear
```

A preferência é por conta, fica no SQLite e vale para CLI, TUI, respostas,
encaminhamentos, rascunhos e agendamentos. Na TUI, altere a preferência pela CLI
antes de iniciar o envio; tarefas já iniciadas mantêm sua configuração. `clear`
restaura o comportamento padrão. `discover` consulta as pastas IMAP com
`SPECIAL-USE` e salva a primeira pasta anunciada com `\\Sent`. Se o servidor não
aceitar a extensão, o MailCLI tenta uma listagem IMAP padrão e informa que não
encontrou a pasta quando os atributos especiais não estão disponíveis. O
comando não cria pastas. Mailboxes Unicode listados pelo servidor são decodificados
de modified UTF-7 para apresentação e preferência; nomes Unicode configurados
manualmente são codificados ao enviar comandos IMAP.

Com a preferência habilitada, a mesma mensagem MIME aceita pelo SMTP (incluindo
anexos) é enviada por IMAP APPEND à pasta configurada. O transporte usa libcurl,
com TLS, validação de hostname/certificado, CA da conta, autenticação e
cancelamento. Referência da API: [exemplo IMAP APPEND da libcurl](https://curl.se/libcurl/c/imap-append.html).

Se SMTP falhar, APPEND não é iniciado. Se SMTP aceitar e APPEND falhar, a CLI
retorna **3** e a TUI mostra o aviso. Rascunho/agendamento enviado é retirado do
fluxo de reenvio. A mensagem pode já ter sido copiada quando apenas a confirmação
se perdeu; **não reenviar por SMTP nem repetir APPEND automaticamente**. Verifique
Enviados no servidor antes de qualquer recuperação manual. Não há fila persistente
de recuperação da cópia. Uma interrupção entre a aceitação SMTP e a persistência
local continua sendo uma janela de resultado ambíguo.

Habilitar APPEND num servidor que já salva cópias pode produzir duplicatas.
O MailCLI não deduplica mensagens criadas por dois mecanismos independentes.
