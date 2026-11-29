# Protocolos de e-mail e segurança

## Fluxo geral

Um MUA como MAILCLI acessa mensagens por IMAP (ou, em cenário simplificado, POP3) e submete mensagens de saída a um MSA via SMTP Submission. A entrega entre MTAs usa SMTP em outro contexto. O formato da mensagem é definido por RFC 5322 e MIME. DNS publica informação de roteamento/política; SPF, DKIM e DMARC são mecanismos de autenticação aplicados principalmente pelos domínios e servidores.

## Protocolos

- **SMTP — RFC 5321:** transporte de mensagens entre agentes, comandos textuais e respostas. Extensões são anunciadas por EHLO/ESMTP. Submissão autenticada por um usuário final tem função distinta.
- **SMTP Submission — RFC 6409:** submissão ao servidor MSA, normalmente porta 587 com STARTTLS; porta 465 usa TLS implícito conforme RFC 8314. O cliente verifica aceitação por destinatário e resultado final da transação.
- **IMAP4rev2 — RFC 9051:** pastas remotas, seleção de mailbox, busca, flags, operações e busca seletiva de cabeçalhos/corpos. UID é identificador estável dentro da mailbox somente enquanto UIDVALIDITY não muda. IMAP não envia correio. Muitos servidores ainda negociam IMAP4rev1; clientes devem lidar com capacidades e extensões anunciadas.
- **Sincronização IMAP — RFC 7162:** CONDSTORE/QRESYNC reduzem tráfego por mod-sequences e mudanças quando suportados; caso contrário, UID/UIDNEXT e fetch incremental são base. Invalidar cache e ações pendentes associadas a UIDs se UIDVALIDITY mudar.
- **POP3 — RFC 1939:** autentica e lista/recupera mensagens de uma caixa, com menos semântica de pastas e estado compartilhado. Pode remover mensagens no servidor; TLS é especificado/atualizado por RFC 8314. Não é primeira prioridade.
- **MIME — RFCs 2045–2049, RFC 2231 e RFC 5322:** cabeçalhos, partes multipart, tipos, transfer encodings, nomes e conteúdo. Conteúdo não confiável; validar tamanho, encoding e nomes de anexo; não interpretar HTML ativo.
- **TLS e STARTTLS:** TLS 1.3 está em RFC 8446. RFC 8314 recomenda TLS para acesso e submissão e documenta portas com TLS implícito e STARTTLS. Validar cadeia de confiança e hostname. Se STARTTLS falhar, abortar a operação sem enviar credenciais.
- **SASL — RFC 4422:** estrutura para mecanismos de autenticação negociados pelo protocolo. AUTH PLAIN só é aceitável dentro de canal TLS validado; mecanismos disponíveis dependem de servidor.
- **OAuth 2.0 — RFC 6749:** autorização delegada por access/refresh tokens; o cliente precisa de registro, fluxo OAuth apropriado, escopos mínimos, renovação e armazenamento seguro. SASL XOAUTH2 é perfil usado pelo Gmail e documentado pelo Google; não é protocolo universal. Microsoft documenta OAuth para IMAP/POP/SMTP Exchange Online.
- **OpenPGP/MIME — RFC 3156 / RFC 9580 e S/MIME — RFC 8551:** protegem conteúdo ponta a ponta, diferente de TLS de transporte. Exigem gestão de chaves/certificados, validação e UX segura; ficam fora do primeiro núcleo.
- **Maildir e mbox:** formatos de armazenamento local, não protocolos. Maildir separa mensagens em arquivos; mbox concatena mensagens e exige regras de escaping/locking. MAILCLI começa com banco e cache próprio, sem tratar esses formatos como servidor.

## DNS e autenticidade

- **MX (RFC 1035):** indica servidores responsáveis por receber correio de um domínio; configuração MUA geralmente usa endpoint do provedor, não faz descoberta MX para enviar como se fosse MSA.
- **SPF (RFC 7208):** política DNS sobre emissores autorizados para domínio/envelope.
- **DKIM (RFC 6376 e atualizações):** assinatura de partes da mensagem validada por chave pública DNS.
- **DMARC:** política/alinhamento e relatórios que combinam resultados SPF/DKIM. RFC 7489 é documento original e RFC 9989 é atualização mais recente; avaliar a especificação vigente ao implementar qualquer função. Esses mecanismos são validados sobretudo pelo lado receptor e não substituem TLS nem criptografia ponta a ponta.

## RFCs e documentos de referência

- [IMAP4rev2 — RFC 9051](https://www.rfc-editor.org/rfc/rfc9051.html); [CONDSTORE/QRESYNC — RFC 7162](https://www.rfc-editor.org/rfc/rfc7162.html)
- [SMTP — RFC 5321](https://www.rfc-editor.org/rfc/rfc5321.html); [Submission — RFC 6409](https://www.rfc-editor.org/rfc/rfc6409.html); [POP3 — RFC 1939](https://www.rfc-editor.org/rfc/rfc1939.html)
- [MIME — RFC 2045](https://www.rfc-editor.org/rfc/rfc2045.html); [message format — RFC 5322](https://www.rfc-editor.org/rfc/rfc5322.html)
- [Email TLS — RFC 8314](https://www.rfc-editor.org/rfc/rfc8314.html); [TLS 1.3 — RFC 8446](https://www.rfc-editor.org/rfc/rfc8446.html)
- [OAuth 2.0 — RFC 6749](https://www.rfc-editor.org/rfc/rfc6749.html); [SASL — RFC 4422](https://www.rfc-editor.org/rfc/rfc4422.html); [Gmail XOAUTH2](https://developers.google.com/workspace/gmail/imap/xoauth2-protocol)
- [OpenPGP/MIME — RFC 3156](https://www.rfc-editor.org/rfc/rfc3156.html); [S/MIME — RFC 8551](https://www.rfc-editor.org/rfc/rfc8551.html)
- [MX — RFC 1035](https://www.rfc-editor.org/rfc/rfc1035.html); [SPF — RFC 7208](https://www.rfc-editor.org/rfc/rfc7208.html); [DKIM — RFC 6376](https://www.rfc-editor.org/rfc/rfc6376.html); [DMARC atualizado — RFC 9989](https://www.rfc-editor.org/rfc/rfc9989.html); [mbox — RFC 4155](https://www.rfc-editor.org/rfc/rfc4155.html)
