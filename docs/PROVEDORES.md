# OAuth e perfis dos provedores

Pesquisa em 18/11/2026. A compatibilidade OAuth se refere à autenticação de protocolo IMAP/SMTP, não a um login web genérico. A existência do protocolo não dispensa registro, aprovação, escopos habilitados ou políticas do administrador.

| Provedor | OAuth em IMAP/SMTP | Situação no mailcli |
|---|---|---|
| Gmail / Google Workspace | XOAUTH2, escopo restrito `https://mail.google.com/` | Autorização pelo navegador, PKCE e endereço de retorno local temporário; requer identificador de um aplicativo para computador registrado pelo usuário e consentimento do Google. |
| Outlook.com / Hotmail / Microsoft 365 | XOAUTH2; escopos delegados `https://outlook.office.com/IMAP.AccessAsUser.All`, `https://outlook.office.com/SMTP.Send`, `offline_access` | Autorização por código em outro dispositivo para contas pessoais (`consumers`), como cliente público de computador sem segredo de cliente. Contas corporativas podem exigir consentimento administrativo e habilitação de IMAP/SMTP AUTH; esse cenário ainda precisa de configuração específica. |
| Yandex Mail | OAuth XOAUTH2; permissões `mail:imap_ro` ou `mail:imap_full` e `mail:smtp` | Autorização por código de confirmação. Requer aplicativo Yandex criado pelo usuário com esses direitos e segredo guardado no cofre do sistema. |
| Yahoo / AOL | OAuth2/OAUTHBEARER em IMAP e OAuth2 em SMTP | Tecnicamente suportados, mas Yahoo exige aprovação de acesso de terceiros ao mail scope; credenciais também são separadas por namespace Yahoo/AOL. Não integrado enquanto o acesso ao aplicativo não for aprovado. |
| Zoho Mail | OAuth/XOAUTH2; documentação oficial cobre IMAP/POP com escopo `ZohoMail.PROTOCOL.IMAP` | Requer Self-Client/API Console, escopos e autorização manual; OAuth Zoho ainda não integrado. A documentação consultada não confirmou claramente escopo equivalente para SMTP, portanto não anunciamos login OAuth completo. |
| Proton Mail | Sem acesso IMAP/SMTP direto por OAuth; integração tradicional depende do Proton Mail Bridge local | Não suportado. O perfil Bridge foi removido a pedido do usuário. O mailcli não inicia nem depende de receptor local permanente. |
| iCloud, Fastmail e GMX | Documentação consultada indica senha de app/autenticação convencional para cliente IMAP/SMTP, sem OAuth protocolar genérico confirmado | Use senha específica de app quando exigida. |

## Configurar Gmail, Microsoft e Yandex

Crie um cliente público no console de desenvolvedor do provedor e associe-o à conta:

```sh
mailcli oauth-client pessoa@gmail.com SEU_CLIENT_ID
mailcli login pessoa@gmail.com --oauth2
```

O comando solicita o segredo do aplicativo sem exibi-lo e, se informado, guarda-o no cofre do sistema. Para aplicativos públicos que não têm segredo, pressione Enter. O identificador não é secreto e fica no banco local; tokens de renovação e segredos ficam no cofre de credenciais do Linux via libsecret. Sem o cofre, o programa não guarda tokens em texto puro.

No Gmail, o escopo `https://mail.google.com/` permite acesso completo à caixa e é classificado como restrito pela Google. A Google pode exigir verificação do aplicativo, configuração do consentimento e limites para clientes não verificados. O fluxo usa redirect loopback desktop documentado pela Google. Um listener HTTP em `127.0.0.1` existe apenas durante a autorização (máximo de cinco minutos), fecha após receber callback e só troca o código OAuth por tokens; não recebe nem serve e-mails.

No Microsoft pessoal, o fluxo de device code mostra URL e código para confirmar em outro navegador. Não abre porta local. Contas corporativas podem usar tenants/políticas próprios e bloquear protocolos mesmo depois do consentimento.

No Yandex, selecione no aplicativo os direitos `mail:imap_full` e `mail:smtp`. O navegador mostra um código curto que o usuário digita no terminal. O mailcli troca esse código no serviço oficial de autorização; não abre uma porta local. Como o código é temporário, o menu da TUI é fechado por alguns instantes durante essa etapa.

## Limitações importantes

Os fluxos de autorização obtêm e renovam tokens para autenticação e operações IMAP/SMTP. A TUI baixa até 300 mensagens recentes por pasta e mantém esse recorte em cache SQLite. No Gmail, consultas de categoria baixam até 50 mensagens de cada uma das seis categorias; outros provedores classificam as 300 mensagens mais recentes e mostram até 50 por categoria. Gmail, Microsoft pessoal e Yandex têm autorização integrada. A interface usa o mesmo fluxo; configure previamente o identificador do aplicativo pelo comando.

Não há como habilitar OAuth universalmente a partir do domínio do endereço: OAuth é concedido a um aplicativo registrado pelo fornecedor, associado a escopos específicos e sujeito às políticas do provedor/tenant. Para Yahoo/AOL, o mail scope exige aprovação de parceiro. Zoho Self-Client também depende de cadastro e permissões do desenvolvedor.

## Fontes oficiais

- [Google XOAUTH2 e escopo Gmail](https://developers.google.com/workspace/gmail/imap/xoauth2-protocol); [OAuth desktop e redirect loopback](https://developers.google.com/identity/protocols/oauth2/native-app).
- [Microsoft OAuth IMAP/SMTP e permissões delegadas](https://learn.microsoft.com/en-us/exchange/client-developer/legacy-protocols/how-to-authenticate-an-imap-pop-smtp-application-by-using-oauth); [device code](https://learn.microsoft.com/en-us/entra/identity-platform/v2-oauth2-device-code).
- [Yandex OAuth IMAP/SMTP e permissões](https://yandex.ru/support/yandex-360/business/mail/ru/web/security/oauth.html); [troca de código e PKCE](https://yandex.com/dev/id/doc/en/codes/screen-code).
- [Yahoo/AOL OAuth IMAP/SMTP](https://senders.yahooinc.com/developer/documentation/); [regras de acesso de desenvolvedor](https://senders.yahooinc.com/developer/developer-access/).
- [Zoho XOAUTH2 e escopo de protocolo](https://www.zoho.com/mail/help/sasl-xoauth2-smtp-imap-pop-protocol-exchange.html).
- [Proton: por que o Bridge é necessário para clientes IMAP](https://proton.me/support/why-you-need-bridge).
- [Apple iCloud Mail settings](https://support.apple.com/en-mt/102525); [Fastmail server names and ports](https://www.fastmail.help/hc/en-us/articles/1500000278342-Server-names-and-ports).
