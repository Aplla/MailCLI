# Análise comparativa e escopo MAILCLI

| Capacidade observada | Exemplos de mercado | Decisão para MAILCLI |
|---|---|---|
| Teclado, macros e comandos | NeoMutt, aerc, Alpine | TUI com atalhos consistentes, ajuda contextual e edição externa configurável. |
| Operação assíncrona | aerc e clientes desktop | Toda rede fora do loop de desenho; cancelamento e estado de conexão visíveis. |
| Múltiplas contas e fontes | Thunderbird, aerc, Evolution | Várias contas desde o modelo inicial; isolar estado e segredos. |
| Pastas, flags e labels | IMAP em geral; Gmail labels | Pastas e flags IMAP primeiro; keywords/labels quando suportados e sem supor equivalência perfeita. |
| Offline e cache | Thunderbird, Evolution, Maildir/notmuch | SQLite, cache seletivo, sync incremental e fila recuperável; indicar o que ainda não foi baixado. |
| Busca | Pesquisa remota e indexação local | IMAP SEARCH para remoto; SQLite FTS5 para conteúdo baixado e indexado. |
| Mensagens e anexos | MIME em todos os clientes | Parser maduro, limites, nomes seguros, salvamento explícito e nenhuma execução automática. |
| Credenciais | OAuth, keychain e comandos externos | OAuth em Gmail/Microsoft nesta etapa; libsecret obrigatório para refresh tokens; senha de app nunca persistida. |
| Exchange/Notes | APIs e protocolos próprios | Declarar compatibilidade apenas IMAP/SMTP; sem alegar suporte MAPI/EWS/NRPC. |
| PIM e criptografia ponta a ponta | Evolution, KMail, Outlook, Thunderbird | Postergar contatos/calendário e OpenPGP/S/MIME até núcleo e gestão de chaves estarem validados. |
| Configuração | Clientes avançados variam | Fluxo guiado e configuração manual editável; validar host, porta, TLS e identidade. |

## MVP verificável

1. Cadastrar uma conta com IMAP e SMTP, TLS validado e autenticação suportada pelo backend.
2. Listar pastas e cabeçalhos; abrir mensagem; alterar estado lido/não lido.
3. Enviar mensagem e salvar cópia em enviados quando suportado/configurado.
4. Guardar metadados/cache local com UIDVALIDITY/UID e sobreviver a interrupção.
5. Pesquisa por campos indexados e texto baixado, informando limites de cobertura.
6. Gerenciar duas ou mais contas sem mistura de dados.
7. Baixar e enviar anexos com MIME e limites seguros.

Respostas, encaminhamento, arquivamento, exclusão, rascunhos, filtros, OAuth, operação offline completa e POP entram em incrementos explícitos. Cada item exige implementação real e teste; a interface não deve simular sucesso.

## Fontes e método

A análise usa documentação primária dos projetos e fornecedores reunida em [Pesquisa de mercado](PESQUISA_MERCADO.md) e especificações em [Protocolos](PROTOCOLOS_EMAIL.md). Características comerciais dependem de edição/plataforma/tenant e devem ser verificadas novamente antes de prometer compatibilidade. Decisões de biblioteca constam em [Análise técnica](ANALISE_TECNICA.md).
