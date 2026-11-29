# Análise técnica e decisões — MailCLI

**Estado revisado em 29/11/2026.** MailCLI é um cliente C17 para Linux com TUI ncursesw e comando `mailcli`. A aplicação usa libcurl para IMAP/SMTP com TLS validado, SQLite para contas, cache de mensagens e rascunhos, e libsecret para credenciais persistentes quando o Secret Service está disponível.

## Arquitetura implementada

- **Interface:** TUI com navegação por teclado e mouse, múltiplas contas cadastradas, seleção de pastas, filtros e leitura de mensagens.
- **Rede:** libcurl executa autenticação OAuth ou senha, sincronização IMAP, ações de mensagens, transferência MIME de anexos e envio SMTP.
- **Sincronização:** baixa cabeçalhos/metadados e os corpos necessários, atualiza por UID/UIDVALIDITY, reutiliza conteúdo em cache e roda tarefas periódicas fora da thread que desenha a TUI.
- **Persistência:** SQLite versionado armazena contas, mensagens recentes por conta/pasta/UIDVALIDITY/UID, rascunhos e contatos recentes. As alterações de cache usam transações.
- **MIME:** processamento implementado no projeto para texto, cabeçalhos e anexos, com limite documentado de 10 MiB por arquivo. Conteúdo HTML recebido é convertido para texto e anexos não são executados.
- **OAuth:** Gmail usa PKCE e callback loopback temporário; Microsoft pessoal usa código de dispositivo; Yandex usa código de confirmação. Segredos e tokens persistentes usam Secret Service; se indisponível, segredos podem ser informados para uso em memória.

## Decisões

- **C17:** compatibilidade ampla com toolchains Linux e bibliotecas C.
- **ncursesw:** interface UTF-8 e independente de ambiente gráfico.
- **libcurl:** protocolo de rede mantido numa biblioteca madura; a aplicação implementa coordenação, cache e operações da caixa. TLS valida certificados e hostname.
- **SQLite:** cache transacional identificado por conta, pasta, UIDVALIDITY e UID; o cache recente é limitado para controlar espaço e memória.
- **libsecret:** cofre do desktop para credenciais persistentes. Não há fallback de senha/token em texto puro no banco ou em `.env`.
- **MIME próprio, com limites explícitos:** GMime e libetpan não estão disponíveis no ambiente de build atual. O tratamento deve continuar restrito, validado e coberto por fixtures; a adoção de uma biblioteca MIME permanece uma alternativa caso aumente a cobertura.
- **Sincronização em thread:** a thread de rede não manipula ncurses nem SQLite; o resultado volta ao loop principal para atualização da interface e do cache.

## Limites atuais

- O cliente ainda não oferece caixa unificada entre contas nem POP3.
- OAuth integrado cobre Gmail, Microsoft pessoal e Yandex; políticas de administradores podem restringir contas corporativas.
- O cache mantém uma janela recente por pasta; uma conta sem Secret Service pode exigir nova autenticação ao reiniciar.
- A categorização fora do Gmail usa heurísticas locais e pode classificar mensagens incorretamente.
- A suíte automatizada é local e não valida login com provedores reais. Testes de rede real exigem contas de teste fornecidas pelo desenvolvedor.

## Verificação

`make test` compila com avisos rigorosos, executa testes unitários de armazenamento, migrações, provedores, validação de rede e verifica os comandos da CLI. Credenciais reais e conteúdo pessoal não são usados nos testes automatizados.

Consulte [Arquitetura](ARQUITETURA.md), [Utilização](UTILIZACAO.md), [Protocolos](PROTOCOLOS_EMAIL.md) e [Provedores](PROVEDORES.md).
