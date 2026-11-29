# Análise técnica e decisões — MAILCLI

**Estado em 23/11/2026:** pesquisa inicial concluída. A base C17, a TUI, o cadastro, o armazenamento de contas e a identificação de provedores estão implementados. O acesso via libcurl testa IMAP/SMTP com TLS validado. A autorização integrada atende Gmail (PKCE e retorno local temporário), Microsoft pessoal (código em outro dispositivo) e Yandex (código de confirmação). Tokens de renovação e segredos do aplicativo ficam no cofre do sistema via libsecret. A TUI baixa até 250 mensagens recentes por pasta, guarda-as em SQLite por conta, caixa, UIDVALIDITY e UID, e carrega a cópia local em sessões futuras. A sincronização incremental reutiliza conteúdo em cache e baixa UIDs novos. ncursesw, SQLite3, libcurl, json-c, OpenSSL e libsecret estão disponíveis neste ambiente; libetpan e GMime não estão.

## Decisões

- **Linguagem:** C17, por compatibilidade ampla com compiladores Linux e bibliotecas C.
- **Interface:** ncursesw, com layout responsivo, UTF-8 e entrada por teclado.
- **Camadas:** UI → casos de uso/estado da aplicação → interfaces de rede e persistência. A TUI separa apresentação de chamadas de rede/SQL, mas o teste de login síncrono atual pode bloquear a tela por até 30 segundos; trabalho assíncrono fica como requisito para sincronização.
- **Correio:** IMAP para sincronização e SMTP Submission para envio; POP3 não entra no primeiro ciclo pois não fornece a mesma semântica de pastas/sincronização multi-dispositivo.
- **Biblioteca de protocolo:** libcurl é usada nesta fatia para validar autenticação IMAP/SMTP, TLS e XOAUTH2. Ela não substitui a camada de mailbox/sincronização necessária para o cliente completo. libetpan segue como candidata a avaliar para operações IMAP/SMTP/MIME, incluindo TLS validado e XOAUTH2 na versão empacotada. GMime não está instalado.
- **MIME:** começar pelo MIME da biblioteca escolhida; adicionar GMime se cobertura, robustez ou API não bastar. Decodificar texto seguro, não executar conteúdo e não carregar anexos grandes na memória sem necessidade.
- **Persistência:** SQLite com migrações versionadas, transações e FTS5 verificado em runtime/build. Metadados e estado no banco; corpos e anexos podem ficar em cache de arquivos com nomes internos, gravação atômica e limites de tamanho.
- **Identidade IMAP:** chave remota por conta + mailbox + UIDVALIDITY + UID. UIDVALIDITY alterado invalida referências daquela mailbox. UIDNEXT/UID e, quando disponível, CONDSTORE/QRESYNC permitem sincronização incremental. Ações pendentes precisam ser repetíveis/idempotentes.
- **Segredos:** senhas de login convencional são transitórias. Client secrets e refresh tokens OAuth ficam no Secret Service via libsecret; se o cofre não estiver disponível, a autorização não persiste credenciais. Client IDs públicos ficam associados à conta no SQLite.
- **TLS:** TLS implícito preferencial quando disponível; STARTTLS apenas com upgrade obrigatório e validação de cadeia e hostname. Nunca permitir downgrade silencioso nem desabilitar validação.
- **Busca:** IMAP SEARCH para busca remota e FTS5 para mensagens já indexadas localmente; a UI deve indicar a cobertura local.
- **Configuração:** formato simples e validado; json-c não entra até haver necessidade concreta. Logging sem conteúdo/segredos.

## Dependências candidatas

| Componente | Função | Avaliação/decisão |
|---|---|---|
| ncursesw | TUI | Apropriada; link via pkg-config quando disponível. |
| libetpan | IMAP/SMTP/MIME | C e cobertura ampla; validar estado do pacote e OAuth/TLS no Linux antes de tornar dependência fixa. [Projeto](https://www.etpan.org/libetpan.html) |
| libcurl | Transporte IMAP/SMTP atual | Implementa transporte TLS, SASL e OAuth bearer, deixando mailbox/cache sob controle da aplicação. A primeira fatia de login executa IMAP/SMTP NOOP, sem transferir mensagens. [Protocolos](https://curl.se/docs/features.html), [IMAP NOOP](https://curl.se/libcurl/c/imap-noop.html), [OAuth bearer](https://curl.se/libcurl/c/CURLOPT_XOAUTH2_BEARER.html) |
| GMime | MIME | Alternativa C madura para parsing/construção; adicionar se a biblioteca de protocolo não cobrir o caso com segurança. [Projeto](https://gitlab.gnome.org/GNOME/gmime) |
| SQLite3/FTS5 | Cache e pesquisa | Adequado; confirmar compilação FTS5 no pacote alvo. [FTS5](https://www.sqlite.org/fts5.html) |
| libsecret | Segredos OAuth | Integra Secret Service; requer sessão/cofre desktop. Não há fallback de armazenamento em texto puro. [API](https://gnome.pages.gitlab.gnome.org/libsecret/) |
| OpenSSL | TLS/crypto | Não usar diretamente se backend já oferece TLS validado; evitar duplicar gestão de TLS. |
| json-c | Respostas OAuth JSON | Dependência atual para processar respostas de token com parser maduro. |

Licenças e versões exatas devem ser apuradas nos pacotes selecionados e registradas junto da release; evitar declarar compatibilidade de licença ou manutenção baseada apenas em uma página de terceiros.

## Plano incremental

1. Fundação de compilação, CLI, configuração, logs e erros — implementada parcialmente.
2. TUI navegável e cadastro automático de perfis — implementação inicial.
3. Persistência SQLite versionada, contas e testes unitários — implementação inicial.
4. Verificação de autenticação IMAP/SMTP com TLS e credenciais digitadas pelo usuário — implementada; a TUI também lista e lê mensagens recentes, mantém cache local e envia texto simples.
5. Avaliar OAuth Yahoo/AOL após aprovação de acesso; estudar o fluxo Self-Client/escopos de SMTP do Zoho — listagem e cache persistente dos 30 itens recentes implementados; próximo é sincronização incremental IMAP.
6. Listagem/sincronização IMAP, flags e leitura; SMTP real com MIME, rascunhos e enviados.
7. Anexos, FTS5, busca local, operação offline, múltiplas contas ativas e empacotamento.

Cada etapa só será considerada concluída depois de compilar e executar testes apropriados. Não será anunciado suporte que ainda seja mock ou placeholder.
