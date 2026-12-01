#define _POSIX_C_SOURCE 200809L
#include "i18n.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

typedef struct {
    const char *source;
    const char *english;
    const char *spanish;
} Translation;

static const Translation translations[] = {
    {"MAILCLI — CORREIO NO TERMINAL", "MAILCLI — TERMINAL MAIL", "MAILCLI — CORREO EN LA TERMINAL"},
    {"IDIOMA", "LANGUAGE", "IDIOMA"},
    {"Idioma atual: %s", "Current language: %s", "Idioma actual: %s"},
    {"Idiomas disponíveis: en_US, pt_BR, es_ES.", "Available languages: en_US, pt_BR, es_ES.", "Idiomas disponibles: en_US, pt_BR, es_ES."},
    {"Locale inválido ou não foi possível salvar o idioma. Use en_US, pt_BR ou es_ES.", "Invalid locale or could not save the language. Use en_US, pt_BR, or es_ES.", "Locale no válido o no se pudo guardar el idioma. Use en_US, pt_BR o es_ES."},
    {"Idioma alterado para %s (%s).", "Language changed to %s (%s).", "Idioma cambiado a %s (%s)."},
    {"PORTUGUÊS", "Portuguese", "Portugués"},
    {"ESPANHOL", "Spanish", "Español"},
    {"INGLÊS", "English", "Inglés"},
    {"INÍCIO", "GETTING STARTED", "INICIO"},
    {"CONTAS", "ACCOUNTS", "CUENTAS"},
    {"CORREIO", "MAIL", "CORREO"},
    {"OPÇÕES", "OPTIONS", "OPCIONES"},
    {"Mostra esta ajuda.", "Show this help.", "Muestra esta ayuda."},
    {"Abre a interface interativa.", "Open the interactive interface.", "Abre la interfaz interactiva."},
    {"Lista as contas cadastradas.", "List configured accounts.", "Lista las cuentas registradas."},
    {"Cadastra uma conta.", "Add an account.", "Registra una cuenta."},
    {"Remove uma conta cadastrada.", "Remove a configured account.", "Elimina una cuenta registrada."},
    {"Configura o aplicativo OAuth.", "Configure the OAuth app.", "Configura la aplicación OAuth."},
    {"Testa IMAP e SMTP.", "Test IMAP and SMTP.", "Prueba IMAP y SMTP."},
    {"Lista pastas remotas.", "List remote folders.", "Lista las carpetas remotas."},
    {"Lista contatos recentes.", "List recent contacts.", "Lista los contactos recientes."},
    {"Lista e filtra mensagens.", "List and filter messages.", "Lista y filtra mensajes."},
    {"Pesquisa no servidor IMAP.", "Search the IMAP server.", "Busca en el servidor IMAP."},
    {"Mostra uma mensagem completa.", "Show a full message.", "Muestra un mensaje completo."},
    {"Altera o estado de uma mensagem.", "Change a message's status.", "Cambia el estado de un mensaje."},
    {"Baixa os anexos da mensagem.", "Download message attachments.", "Descarga los archivos adjuntos."},
    {"Envia uma mensagem.", "Send a message.", "Envía un mensaje."},
    {"Responde ao remetente.", "Reply to the sender.", "Responde al remitente."},
    {"Encaminha uma mensagem.", "Forward a message.", "Reenvía un mensaje."},
    {"Gerencia o rascunho local.", "Manage the local draft.", "Administra el borrador local."},
    {"Mostra a versão instalada.", "Show the installed version.", "Muestra la versión instalada."},
    {"Sem atalho, mostra a categoria Principal.", "Without a shortcut, shows the Primary category.", "Sin atajo, muestra la categoría Principal."},
    {"Acesso de entrada e de envio confirmado.", "Incoming and outgoing mail access confirmed.", "Acceso de entrada y envío confirmado."},
    {"Conta removida.", "Account removed.", "Cuenta eliminada."},
    {"Identificador do aplicativo OAuth configurado para a conta.", "OAuth app ID configured for the account.", "ID de la aplicación OAuth configurado para la cuenta."},
    {"Conta cadastrada como %s.", "Account added as %s.", "Cuenta registrada como %s."},
    {"AUTENTICAÇÃO", "AUTHENTICATION", "AUTENTICACIÓN"},
    {"Conta cadastrada. Nenhuma conexão foi iniciada.", "Account added. No connection was started.", "Cuenta registrada. No se inició ninguna conexión."},
    {"Ação aplicada no servidor.", "Action applied on the server.", "Acción aplicada en el servidor."},
    {"Mensagem enviada.", "Message sent.", "Mensaje enviado."},
    {"Rascunho removido.", "Draft removed.", "Borrador eliminado."},
    {"Rascunho salvo localmente.", "Draft saved locally.", "Borrador guardado localmente."},
    {"Salvo para tentar novamente.", "Saved so you can try again.", "Guardado para volver a intentarlo."},
    {"A mensagem não tem anexos baixáveis.", "This message has no downloadable attachments.", "Este mensaje no tiene archivos adjuntos descargables."},
    {"Nenhuma mensagem corresponde aos filtros.", "No messages match these filters.", "Ningún mensaje coincide con estos filtros."},
    {"Nenhuma pasta encontrada.", "No folders found.", "No se encontraron carpetas."},
    {"Nenhum contato recente.", "No recent contacts.", "No hay contactos recientes."},
    {"Pasta: %s · %s · %zu de %zu %s", "Folder: %s · %s · %zu of %zu %s", "Carpeta: %s · %s · %zu de %zu %s"},
    {"Pasta: %s · %zu de %zu %s", "Folder: %s · %zu of %zu %s", "Carpeta: %s · %zu de %zu %s"},
    {"mensagem", "message", "mensaje"},
    {"mensagens", "messages", "mensajes"},
    {"CAIXA DE ENTRADA", "INBOX", "BANDEJA DE ENTRADA"},
    {"RESULTADOS DA BUSCA", "SEARCH RESULTS", "RESULTADOS DE BÚSQUEDA"},
    {"RESULTADOS", "RESULTS", "RESULTADOS"},
    {"PASTAS DA CONTA", "ACCOUNT FOLDERS", "CARPETAS DE LA CUENTA"},
    {"CONTATOS RECENTES", "RECENT CONTACTS", "CONTACTOS RECIENTES"},
    {"MENSAGEM", "MESSAGE", "MENSAJE"},
    {"SUCESSO", "SUCCESS", "ÉXITO"},
    {"ANEXO", "ATTACHMENT", "ADJUNTO"},
    {"ANEXOS", "ATTACHMENTS", "ADJUNTOS"},
    {"RASCUNHO", "DRAFT", "BORRADOR"},
    {"CORPO", "BODY", "CUERPO"},
    {"USO", "USAGE", "USO"},
    {"USO DO INBOX", "INBOX USAGE", "USO DE LA BANDEJA"},
    {"mailcli inbox EMAIL [atalho] [opções]", "mailcli inbox EMAIL [shortcut] [options]", "mailcli inbox EMAIL [atajo] [opciones]"},
    {"-m Principal · -s Social · -o Promoções", "-m Primary · -s Social · -o Promotions", "-m Principal · -s Social · -o Promociones"},
    {"-u Atualizações · -f Fóruns", "-u Updates · -f Forums", "-u Actualizaciones · -f Foros"},
    {"--category aceita principal, social, promocoes,", "--category accepts primary, social, promotions,", "--category acepta principal, social, promociones,"},
    {"atualizacoes, foruns ou compras.", "updates, forums, or purchases.", "actualizaciones, foros o compras."},
    {"Outras opções: --folder, --limit, --unread, --starred,", "Other options: --folder, --limit, --unread, --starred,", "Otras opciones: --folder, --limit, --unread, --starred,"},
    {"--local-search e --offline.", "--local-search, and --offline.", "--local-search y --offline."},
    {"Search", "Search", "Buscar"},
    {"MailCLI %s — e-mail no terminal", "MailCLI %s — terminal email", "MailCLI %s — correo en la terminal"},
    {"Cadastra servidores de uma conta.", "Configure an account's servers.", "Configura los servidores de una cuenta."},
    {"Configura o aplicativo OAuth da conta.", "Configure the account's OAuth app.", "Configura la aplicación OAuth de la cuenta."},
    {"Altera o idioma (en_US, pt_BR, es_ES).", "Change the language (en_US, pt_BR, es_ES).", "Cambia el idioma (en_US, pt_BR, es_ES)."},
    {"No terminal UTF-8, as listas e os resultados usam molduras Unicode.", "In UTF-8 terminals, lists and command results use Unicode frames.", "En terminales UTF-8, las listas y resultados usan marcos Unicode."},
    {"MAILCLI_UI=plain desativa as molduras; MAILCLI_UI=unicode força esse visual.", "MAILCLI_UI=plain disables frames; MAILCLI_UI=unicode forces them.", "MAILCLI_UI=plain desactiva los marcos; MAILCLI_UI=unicode los fuerza."},
    {"Senhas não são exibidas; tokens OAuth ficam no cofre de credenciais do sistema.", "Passwords are hidden; OAuth tokens are stored in the system credential vault.", "Las contraseñas no se muestran; los tokens OAuth se guardan en el almacén del sistema."},
    {"Use --tui para abrir a interface interativa.", "Use --tui to open the interactive interface.", "Use --tui para abrir la interfaz interactiva."},
    {"VERSÃO", "VERSION", "VERSIÓN"},
    {"ERRO", "ERROR", "ERROR"},
    {"COMO COMEÇAR", "GETTING STARTED", "PRIMEROS PASOS"},
    {"Lida", "Read", "Leído"},
    {"Não lida", "Unread", "No leído"},
    {"LOGIN", "SIGN IN", "INICIAR SESIÓN"},
    {"CADASTRAR CONTA", "ADD ACCOUNT", "AÑADIR CUENTA"},
    {"OAUTH", "OAUTH", "OAUTH"},
    {"REMOVER CONTA", "REMOVE ACCOUNT", "ELIMINAR CUENTA"},
    {"Uso: %s login EMAIL [--oauth2]", "Usage: %s login EMAIL [--oauth2]", "Uso: %s login EMAIL [--oauth2]"},
    {"Testa autenticação IMAP e SMTP de uma conta cadastrada.", "Test IMAP and SMTP authentication for a configured account.", "Prueba la autenticación IMAP y SMTP de una cuenta registrada."},
    {"Sem --oauth2, solicita senha ou senha específica de aplicativo.", "Without --oauth2, prompts for a password or app password.", "Sin --oauth2, solicita una contraseña o contraseña de aplicación."},
    {"Com --oauth2, inicia a autorização no navegador.", "With --oauth2, starts browser authorization.", "Con --oauth2, inicia la autorización en el navegador."},
    {"Pode solicitar o segredo do aplicativo sem exibi-lo ou gravá-lo.", "May prompt for the app secret without displaying or saving it.", "Puede solicitar el secreto de la aplicación sin mostrarlo ni guardarlo."},
    {"Configure o ID com: mailcli oauth-client EMAIL IDENTIFICADOR.", "Set the app ID with: mailcli oauth-client EMAIL CLIENT_ID.", "Configure el ID con: mailcli oauth-client EMAIL ID_CLIENTE."},
    {"OAuth integrado: Gmail, Outlook pessoal e Yandex.", "Built-in OAuth: Gmail, personal Outlook, and Yandex.", "OAuth integrado: Gmail, Outlook personal y Yandex."},
    {"Uso: %s accounts", "Usage: %s accounts", "Uso: %s accounts"},
    {"Mostra contas e servidores configurados neste computador.", "Show accounts and servers configured on this computer.", "Muestra las cuentas y servidores configurados en este equipo."},
    {"Uso: %s account-add EMAIL [SERVIDORES E PORTAS]", "Usage: %s account-add EMAIL [SERVERS AND PORTS]", "Uso: %s account-add EMAIL [SERVIDORES Y PUERTOS]"},
    {"Com apenas o e-mail, tenta preencher servidores conhecidos.", "With only an email, tries to fill in known server settings.", "Con solo el correo, intenta completar servidores conocidos."},
    {"Provedores desconhecidos pedem configuração manual.", "Unknown providers require manual setup.", "Los proveedores desconocidos requieren configuración manual."},
    {"Não conecta aos servidores nem solicita senhas.", "Does not connect to servers or ask for passwords.", "No se conecta a los servidores ni solicita contraseñas."},
    {"Na TUI, pressione A para preencher e revisar os dados.", "In the TUI, press A to enter and review the settings.", "En la TUI, pulse A para completar y revisar los datos."},
    {"Uso: %s oauth-client EMAIL IDENTIFICADOR", "Usage: %s oauth-client EMAIL CLIENT_ID", "Uso: %s oauth-client EMAIL ID_CLIENTE"},
    {"Guarda o identificador público do aplicativo OAuth.", "Save the OAuth app's public client ID.", "Guarda el ID público de cliente de la aplicación OAuth."},
    {"Uso: %s account-remove EMAIL", "Usage: %s account-remove EMAIL", "Uso: %s account-remove EMAIL"},
    {"Remove do banco local a conta com este endereço.", "Remove the account with this address from the local database.", "Elimina del registro local la cuenta con esta dirección."},
    {"Caixa de entrada", "Inbox", "Bandeja de entrada"},
    {"Sinalizados", "Starred", "Destacados"},
    {"Adiados", "Snoozed", "Pospuestos"},
    {"Enviados", "Sent", "Enviados"},
    {"Rascunhos", "Drafts", "Borradores"},
    {"Compras", "Purchases", "Compras"},
    {"Importantes", "Important", "Importantes"},
    {"Programados", "Scheduled", "Programados"},
    {"Todos os e-mails", "All mail", "Todos los correos"},
    {"Lixeira", "Trash", "Papelera"},
    {"Principal", "Primary", "Principal"},
    {"Social", "Social", "Social"},
    {"Promoções", "Promotions", "Promociones"},
    {"Atualizações", "Updates", "Actualizaciones"},
    {"Fóruns", "Forums", "Foros"},
    {"Aumente o terminal (mínimo 40x8). Q sai.", "Enlarge the terminal (minimum 40x8). Q quits.", "Aumente la terminal (mínimo 40x8). Q sale."},
    {"CORREIO", "MAIL", "CORREO"},
    {"Contas: %d", "Accounts: %d", "Cuentas: %d"},
    {"A: adicionar", "A: add account", "A: añadir cuenta"},
    {"Cópia local", "Local copy", "Copia local"},
    {"Atualizada agora", "Updated just now", "Actualizado ahora"},
    {"Use L para entrar e atualizar.", "Press L to sign in and refresh.", "Pulse L para entrar y actualizar."},
    {"Busca no servidor:", "Server search:", "Búsqueda en el servidor:"},
    {"Filtro local:", "Local filter:", "Filtro local:"},
    {"Nenhuma mensagem corresponde aos filtros.", "No messages match these filters.", "Ningún mensaje coincide con estos filtros."},
    {"Nenhuma mensagem nesta categoria.", "No messages in this category.", "No hay mensajes en esta categoría."},
    {"Nenhuma mensagem nesta caixa.", "No messages in this mailbox.", "No hay mensajes en este buzón."},
    {"As mensagens aparecerão aqui após a sincronização.", "Messages will appear here after syncing.", "Los mensajes aparecerán aquí después de sincronizar."},
    {"REMETENTE", "SENDER", "REMITENTE"},
    {"ASSUNTO", "SUBJECT", "ASUNTO"},
    {"(remetente desconhecido)", "(unknown sender)", "(remitente desconocido)"},
    {"(sem assunto)", "(no subject)", "(sin asunto)"},
    {"Clique abre · ↑/↓ mover · 1-6 categorias · / local · G servidor · U%s não lidas · V%s sinais · R lida · * marca · D exclui · E arquiva · F pastas · L atualiza · C escreve · S troca · Q sai",
     "Click opens · ↑/↓ move · 1-6 categories · / local · G server · U%s unread · V%s starred · R read · * star · D delete · E archive · F folders · L refresh · C compose · S switch · Q quit",
     "Clic abre · ↑/↓ mover · 1-6 categorías · / local · G servidor · U%s no leídos · V%s destacados · R leído · * marcar · D borrar · E archivar · F carpetas · L actualizar · C redactar · S cambiar · Q salir"},
    {"1-6 categorias / local G remoto U/V filtros R lida * marca D exclui E arquiva F pastas L atualiza Q sai",
     "1-6 categories / local G remote U/V filters R read * star D delete E archive F folders L refresh Q quit",
     "1-6 categorías / local G remoto U/V filtros R leído * marcar D borrar E archivar F carpetas L actualizar Q salir"},
    {"1-6 categorias / busca U/V filtros L atualiza C escreve Q sai",
     "1-6 categories / search U/V filters L refresh C compose Q quit",
     "1-6 categorías / buscar U/V filtros L actualizar C redactar Q salir"},
    {" MailCLI · Mensagem ", " MailCLI · Message ", " MailCLI · Mensaje "},
    {"De:", "From:", "De:"}, {"Assunto:", "Subject:", "Asunto:"}, {"Data:", "Date:", "Fecha:"},
    {"Não foi possível carregar o texto atualizado desta mensagem.", "Could not load the updated message body.", "No se pudo cargar el texto actualizado del mensaje."},
    {"Esc voltar  ↑/↓ ou roda rolar  PgUp/PgDn página  R responder  F encaminhar  A anexos",
     "Esc back  ↑/↓ or wheel scroll  PgUp/PgDn page  R reply  F forward  A attachments",
     "Esc volver  ↑/↓ o rueda desplazar  PgUp/PgDn página  R responder  F reenviar  A adjuntos"},
    {" MailCLI · Escrever e-mail ", " MailCLI · Compose email ", " MailCLI · Redactar correo "},
    {"Destinatários recentes disponíveis com Tab no campo Para.", "Recent recipients are available with Tab in the To field.", "Destinatarios recientes disponibles con Tab en el campo Para."},
    {"Esc cancela a composição e volta à caixa de entrada.", "Esc cancels composition and returns to the inbox.", "Esc cancela la redacción y vuelve a la bandeja de entrada."},
    {"Aumente o terminal para pelo menos 60x14.", "Enlarge the terminal to at least 60x14.", "Aumente la terminal a por lo menos 60x14."},
    {"Pressione qualquer tecla para voltar.", "Press any key to go back.", "Pulse cualquier tecla para volver."},
    {"Rascunho salvo encontrado.", "Saved draft found.", "Se encontró un borrador guardado."},
    {"Enter recupera · D descarta · Esc volta", "Enter restores · D discards · Esc goes back", "Enter recupera · D descarta · Esc vuelve"},
    {"Para (Tab completa contato)", "To (Tab completes a contact)", "Para (Tab completa un contacto)"},
    {"Para (um endereço)", "To (one address)", "Para (una dirección)"},
    {"Assunto", "Subject", "Asunto"},
    {"Anexo (caminho do arquivo; Enter ignora)", "Attachment (file path; Enter skips)", "Adjunto (ruta del archivo; Enter omite)"},
    {"Composição cancelada.", "Composition cancelled.", "Redacción cancelada."},
    {"Rascunho recuperado; novas linhas serão acrescentadas.", "Draft restored; new lines will be appended.", "Borrador recuperado; se añadirán líneas nuevas."},
    {"Texto: uma linha por vez; linha vazia envia. (máx. 8 KiB)", "Body: one line at a time; an empty line sends. (max 8 KiB)", "Texto: una línea a la vez; una línea vacía envía. (máx. 8 KiB)"},
    {"Mensagem vazia; envio cancelado.", "Empty message; sending cancelled.", "Mensaje vacío; envío cancelado."},
    {"E-mail enviado para %.*s.", "Email sent to %.*s.", "Correo enviado a %.*s."},
    {"Pressione qualquer tecla para voltar.", "Press any key to go back.", "Pulse cualquier tecla para volver."},
    {"(tecla Enter aceita): ", "(press Enter to accept): ", "(pulse Enter para aceptar): "},
    {"Cadastrar conta de e-mail", "Add an email account", "Añadir una cuenta de correo"},
    {"Aumente o terminal para pelo menos 60x17 e tente novamente.", "Enlarge the terminal to at least 60x17 and try again.", "Aumente la terminal a por lo menos 60x17 e inténtelo de nuevo."},
    {"Cadastro cancelado.", "Account setup cancelled.", "Registro cancelado."},
    {"Endereço de e-mail inválido.", "Invalid email address.", "Dirección de correo no válida."},
    {"Esta conta já está cadastrada. Selecione-a na tela inicial.", "This account is already set up. Select it on the home screen.", "Esta cuenta ya está registrada. Selecciónela en la pantalla inicial."},
    {"Provedor: %s", "Provider: %s", "Proveedor: %s"},
    {"mailcli não configura a ponte Proton nem acesso OAuth por IMAP.", "MailCLI does not configure the Proton Bridge or OAuth access over IMAP.", "MailCLI no configura Proton Bridge ni acceso OAuth por IMAP."},
    {"Servidores não reconhecidos; informe os dados do provedor.", "Servers not recognized; enter the provider settings.", "Servidores no reconocidos; introduzca los datos del proveedor."},
    {"E-mail", "Email", "Correo"},
    {"Servidor IMAP", "IMAP server", "Servidor IMAP"},
    {"Porta IMAP", "IMAP port", "Puerto IMAP"},
    {"Servidor SMTP", "SMTP server", "Servidor SMTP"},
    {"Porta SMTP", "SMTP port", "Puerto SMTP"},
    {"IMAP TLS (1 implícito, 2 STARTTLS)", "IMAP TLS (1 implicit, 2 STARTTLS)", "TLS IMAP (1 implícito, 2 STARTTLS)"},
    {"SMTP TLS (1 implícito, 2 STARTTLS)", "SMTP TLS (1 implicit, 2 STARTTLS)", "TLS SMTP (1 implícito, 2 STARTTLS)"},
    {"Dados inválidos. Confira o endereço e as portas (1 a 65535).", "Invalid settings. Check the address and ports (1 to 65535).", "Datos no válidos. Revise la dirección y los puertos (1 a 65535)."},
    {"Conta cadastrada sem senha. No primeiro acesso, use a credencial do provedor ou OAuth.", "Account added without a password. On first use, sign in with the provider password or OAuth.", "Cuenta añadida sin contraseña. En el primer acceso, use la contraseña del proveedor u OAuth."},
    {"Não foi possível cadastrar. Talvez este e-mail já esteja registrado.", "Could not add the account. This email may already be registered.", "No se pudo añadir la cuenta. Es posible que este correo ya esté registrado."},
    {"Pressione qualquer tecla para voltar.", "Press any key to go back.", "Pulse cualquier tecla para volver."},
    {"Entrar no correio", "Sign in to mail", "Iniciar sesión en el correo"},
    {"A conta não cria uma senha local. No primeiro acesso, informe a credencial do provedor.", "The account does not create a local password. On first use, enter your provider credentials.", "La cuenta no crea una contraseña local. En el primer acceso, introduzca las credenciales del proveedor."},
    {"Aumente o terminal para pelo menos 50 por 12.", "Enlarge the terminal to at least 50 by 12.", "Aumente la terminal a por lo menos 50 por 12."},
    {"Q sair", "Q quit", "Q salir"},
    {"CONTAS CADASTRADAS", "ACCOUNTS", "CUENTAS REGISTRADAS"},
    {"Nenhuma conta cadastrada. Pressione A para adicionar uma.", "No accounts yet. Press A to add one.", "No hay cuentas. Pulse A para añadir una."},
    {"OAuth pronto", "OAuth ready", "OAuth listo"},
    {"Senha protegida", "Password saved", "Contraseña protegida"},
    {"↑/↓ escolher  Enter entrar  A cadastrar conta  Q sair", "↑/↓ select  Enter sign in  A add account  Q quit", "↑/↓ elegir  Enter entrar  A añadir cuenta  Q salir"},
    {"↑↓ escolher  Enter entrar  A conta  Q sair", "↑↓ select  Enter sign in  A account  Q quit", "↑↓ elegir  Enter entrar  A cuenta  Q salir"},
    {"A autorização expirou. Entre novamente para renovar o acesso.", "Authorization expired. Sign in again to renew access.", "La autorización venció. Inicie sesión de nuevo para renovar el acceso."},
    {"A autorização expirou.", "Authorization expired.", "La autorización venció."},
    {"Microsoft recusou o aplicativo. Confira o identificador, habilite o fluxo de cliente público e permita contas pessoais.", "Microsoft rejected the app. Check its ID, enable the public client flow, and allow personal accounts.", "Microsoft rechazó la aplicación. Revise el ID, habilite el flujo de cliente público y permita cuentas personales."},
    {"O endereço de retorno não confere. Registre um aplicativo OAuth para computador no Google.", "The redirect URI does not match. Register a desktop OAuth app in Google.", "La URI de redirección no coincide. Registre una aplicación OAuth de escritorio en Google."},
    {"Faltam permissões de correio no aplicativo OAuth. Confira os acessos IMAP e SMTP.", "The OAuth app is missing mail permissions. Check IMAP and SMTP access.", "Faltan permisos de correo en la aplicación OAuth. Revise los accesos IMAP y SMTP."},
    {"O código ou token expirou ou já foi usado. Inicie uma nova autorização.", "The code or token expired or was already used. Start a new authorization.", "El código o token venció o ya se usó. Inicie una nueva autorización."},
    {"O provedor recusou o identificador ou segredo. Confira se pertencem ao mesmo aplicativo.", "The provider rejected the client ID or secret. Make sure they belong to the same app.", "El proveedor rechazó el ID o secreto. Compruebe que pertenecen a la misma aplicación."},
    {"Yandex recusou a autorização. Confira o segredo e as permissões mail:imap_full e mail:smtp.", "Yandex rejected authorization. Check the secret and mail:imap_full and mail:smtp permissions.", "Yandex rechazó la autorización. Revise el secreto y los permisos mail:imap_full y mail:smtp."},
    {"Microsoft recusou a autorização. Confira o identificador e as permissões da conta pessoal.", "Microsoft rejected authorization. Check the client ID and personal account permissions.", "Microsoft rechazó la autorización. Revise el ID y los permisos de la cuenta personal."},
    {"Não foi possível autorizar. Confira o identificador, o segredo e as permissões do aplicativo.", "Could not authorize. Check the app ID, secret, and permissions.", "No se pudo autorizar. Revise el ID, el secreto y los permisos de la aplicación."},
    {"A sincronização desta pasta já está em andamento.", "This folder is already syncing.", "Esta carpeta ya se está sincronizando."},
    {"Não foi possível iniciar a sincronização.", "Could not start syncing.", "No se pudo iniciar la sincronización."},
    {"Atualizando %.78s em segundo plano…", "Refreshing %.78s in the background…", "Actualizando %.78s en segundo plano…"},
    {"servidor IMAP não concluiu a consulta", "the IMAP server did not complete the request", "el servidor IMAP no completó la consulta"},
    {"não foi possível localizar o servidor IMAP", "could not resolve the IMAP server", "no se pudo encontrar el servidor IMAP"},
    {"não foi possível conectar ao servidor IMAP", "could not connect to the IMAP server", "no se pudo conectar al servidor IMAP"},
    {"tempo limite de conexão excedido", "connection timed out", "se agotó el tiempo de conexión"},
    {"falha ao validar a conexão TLS do servidor", "could not validate the server TLS connection", "falló la validación TLS del servidor"},
    {"servidor não retornou a identificação da pasta", "the server did not return the mailbox identifier", "el servidor no devolvió el identificador del buzón"},
    {"servidor recusou a consulta de estado da pasta", "the server rejected the mailbox status request", "el servidor rechazó la consulta del estado del buzón"},
    {"servidor recusou a busca de mensagens", "the server rejected the message search", "el servidor rechazó la búsqueda de mensajes"},
    {"servidor recusou o download de uma mensagem", "the server rejected downloading a message", "el servidor rechazó la descarga de un mensaje"},
    {"erro de rede ou de resposta do servidor IMAP", "IMAP network or server response error", "error de red o respuesta del servidor IMAP"},
    {"Falha no envio SMTP; confira a conta e a conexão.", "SMTP send failed; check the account and connection.", "Falló el envío SMTP; revise la cuenta y la conexión."},
    {"Não foi possível localizar o servidor SMTP.", "Could not resolve the SMTP server.", "No se pudo encontrar el servidor SMTP."},
    {"Não foi possível conectar ao servidor SMTP.", "Could not connect to the SMTP server.", "No se pudo conectar al servidor SMTP."},
    {"O servidor SMTP excedeu o tempo de resposta.", "The SMTP server timed out.", "Se agotó el tiempo de respuesta del servidor SMTP."},
    {"Falha ao validar a conexão segura com o servidor SMTP.", "Could not validate the secure SMTP connection.", "Falló la validación de la conexión segura SMTP."},
    {"O servidor SMTP recusou a autenticação. Confira a senha ou a autorização OAuth.", "The SMTP server rejected authentication. Check the password or OAuth authorization.", "El servidor SMTP rechazó la autenticación. Revise la contraseña o autorización OAuth."},
    {"O servidor SMTP recusou o destinatário ou a autorização para enviar.", "The SMTP server rejected the recipient or send permission.", "El servidor SMTP rechazó el destinatario o el permiso de envío."},
    {"O servidor SMTP recusou o endereço remetente configurado na conta.", "The SMTP server rejected the sender address configured for this account.", "El servidor SMTP rechazó la dirección remitente configurada para esta cuenta."},
    {"O servidor SMTP recusou o conteúdo da mensagem.", "The SMTP server rejected the message content.", "El servidor SMTP rechazó el contenido del mensaje."},
    {"O servidor SMTP recusou o envio. Confira a conta e as permissões de envio.", "The SMTP server rejected the message. Check the account and send permissions.", "El servidor SMTP rechazó el envío. Revise la cuenta y los permisos."},
    {"Atualizada, mas não foi possível salvar a cópia local.", "Updated, but could not save the local copy.", "Actualizado, pero no se pudo guardar la copia local."},
    {"Caixa atualizada parcialmente; mensagens sem resposta ficaram na cópia local.", "Mailbox partially updated; messages without a server response remain in the local copy.", "Buzón actualizado parcialmente; los mensajes sin respuesta quedaron en la copia local."},
    {"%zu nova(s) mensagem(ns) em %.64s", "%zu new message(s) in %.64s", "%zu mensaje(s) nuevo(s) en %.64s"},
    {"Falha ao atualizar: %.82s", "Refresh failed: %.82s", "Falló la actualización: %.82s"},
    {"Não foi possível alterar a mensagem no servidor.", "Could not change the message on the server.", "No se pudo cambiar el mensaje en el servidor."},
    {"A mensagem mudou no servidor, mas a cópia local não foi atualizada.", "The message changed on the server, but the local copy was not updated.", "El mensaje cambió en el servidor, pero no se actualizó la copia local."},
    {"Não foi possível carregar os dados desta conta.", "Could not load this account's data.", "No se pudieron cargar los datos de esta cuenta."},
    {"Não foi possível determinar o nome de usuário desta conta.", "Could not determine this account's username.", "No se pudo determinar el nombre de usuario de esta cuenta."},
    {"1 senha do e-mail (salvar)  2 OAuth", "1 email password (save)  2 OAuth", "1 contraseña del correo (guardar)  2 OAuth"},
    {"Escolha (1/2): ", "Choose (1/2): ", "Elija (1/2): "},
    {"Entrada cancelada.", "Sign-in cancelled.", "Inicio de sesión cancelado."},
    {"Configure primeiro o identificador do aplicativo OAuth.", "Configure the OAuth app ID first.", "Configure primero el ID de la aplicación OAuth."},
    {"Segredo do aplicativo OAuth (obrigatório para Yandex): ", "OAuth app secret (required for Yandex): ", "Secreto de la aplicación OAuth (obligatorio para Yandex): "},
    {"Segredo do aplicativo OAuth (Enter se o aplicativo for público): ", "OAuth app secret (press Enter for a public app): ", "Secreto de la aplicación OAuth (pulse Enter si es pública): "},
    {"Informe o segredo do aplicativo OAuth para continuar.", "Enter the OAuth app secret to continue.", "Introduzca el secreto de la aplicación OAuth para continuar."},
    {"Aguardando a autorização OAuth no navegador...", "Waiting for OAuth authorization in the browser...", "Esperando la autorización OAuth en el navegador..."},
    {"O provedor pode exigir o segredo do aplicativo OAuth: ", "The provider may require the OAuth app secret: ", "Es posible que el proveedor requiera el secreto de la aplicación OAuth: "},
    {"Senha do provedor: ", "Provider password: ", "Contraseña del proveedor: "},
    {"A senha foi recusada. Confira e tente novamente.", "Password rejected. Check it and try again.", "Contraseña rechazada. Revísela e inténtelo de nuevo."},
    {"Acesso confirmado. O cofre não está disponível; a senha não foi salva.", "Sign-in confirmed. The credential vault is unavailable; the password was not saved.", "Acceso confirmado. El almacén de credenciales no está disponible; no se guardó la contraseña."},
    {"Não foi possível listar as pastas da conta.", "Could not list this account's folders.", "No se pudieron listar las carpetas de esta cuenta."},
    {"ESC fecha · ↑/↓ escolhe · Enter abre a pasta", "Esc closes · ↑/↓ select · Enter opens folder", "Esc cierra · ↑/↓ elegir · Enter abre la carpeta"},
    {"Memória insuficiente para a busca remota.", "Not enough memory for the server search.", "No hay memoria suficiente para la búsqueda remota."},
    {"Digite um termo com / antes de buscar no servidor.", "Enter a search term with / before searching the server.", "Introduzca un término con / antes de buscar en el servidor."},
    {"Buscando mensagens no servidor…", "Searching messages on the server…", "Buscando mensajes en el servidor…"},
    {"A busca remota não foi concluída.", "The server search did not complete.", "La búsqueda remota no se completó."},
    {"%zu resultado(s) encontrados no servidor.", "%zu result(s) found on the server.", "%zu resultado(s) encontrado(s) en el servidor."},
    {"Use F para carregar pastas; ‘%.30s’ não está disponível.", "Press F to load folders; ‘%.30s’ is unavailable.", "Pulse F para cargar carpetas; ‘%.30s’ no está disponible."},
    {"Buscar remetente, assunto ou texto (vazio remove filtro)", "Search sender, subject, or text (empty clears filter)", "Buscar remitente, asunto o texto (vacío quita el filtro)"},
    {"Clique seleciona · duplo clique abre · ↑/↓ mover · 1-6 categorias · / buscar local · G busca no servidor · U não lidas · V sinalizadas · F pastas · L atualizar · Q sair",
     "Click selects · double-click opens · ↑/↓ move · 1-6 categories · / local search · G server search · U unread · V starred · F folders · L refresh · Q quit",
     "Clic selecciona · doble clic abre · ↑/↓ mover · 1-6 categorías · / buscar local · G buscar servidor · U no leídos · V destacados · F carpetas · L actualizar · Q salir"},
    {"%d conta(s) ", "%d account(s) ", "%d cuenta(s) "},
    {"%s · %zu de %zu mensagens · %zu de %zu", "%s · %zu of %zu messages · %zu of %zu", "%s · %zu de %zu mensajes · %zu de %zu"},
    {"Em %s, %s escreveu:\n", "On %s, %s wrote:\n", "El %s, %s escribió:\n"},
    {"---------- Mensagem encaminhada ----------\nDe: %s\nData: %s\nAssunto: %s\n\n%s",
     "---------- Forwarded message ----------\nFrom: %s\nDate: %s\nSubject: %s\n\n%s",
     "---------- Mensaje reenviado ----------\nDe: %s\nFecha: %s\nAsunto: %s\n\n%s"},
    {"Salvar anexos em (pasta existente)", "Save attachments to (existing folder)", "Guardar adjuntos en (carpeta existente)"},
    {"%zu anexo(s) salvo(s) em %.64s", "%zu attachment(s) saved to %.64s", "%zu adjunto(s) guardado(s) en %.64s"},
    {"Download cancelado.", "Download cancelled.", "Descarga cancelada."},
    {"Não foi possível baixar os anexos.", "Could not download attachments.", "No se pudieron descargar los adjuntos."},
    {"%s [%s] (tecla Enter aceita): ", "%s [%s] (press Enter to accept): ", "%s [%s] (pulse Enter para aceptar): "},
    {"%s: ", "%s: ", "%s: "},
    {"Digite o e-mail; mailcli tentará reconhecer o provedor.", "Enter the email address; MailCLI will try to detect the provider.", "Introduzca el correo; MailCLI intentará detectar el proveedor."},
    {"O cofre não guardou uma credencial; a sessão vale até sair. %s", "The vault did not save a credential; the session lasts until you quit. %s", "El almacén no guardó la credencial; la sesión dura hasta salir. %s"},
    {"mailcli                                      Mostra esta ajuda.", "mailcli                                      Show this help.", "mailcli                                      Muestra esta ayuda."},
    {"mailcli --tui                                Abre a interface interativa.", "mailcli --tui                                Open the interactive interface.", "mailcli --tui                                Abre la interfaz interactiva."},
    {"mailcli accounts                             Lista as contas cadastradas.", "mailcli accounts                             List configured accounts.", "mailcli accounts                             Lista las cuentas registradas."},
    {"mailcli account-add EMAIL                    Cadastra uma conta.", "mailcli account-add EMAIL                    Add an account.", "mailcli account-add EMAIL                    Registra una cuenta."},
    {"mailcli account-remove EMAIL                 Remove uma conta cadastrada.", "mailcli account-remove EMAIL                 Remove a configured account.", "mailcli account-remove EMAIL                 Elimina una cuenta registrada."},
    {"mailcli oauth-client EMAIL ID                Configura o aplicativo OAuth.", "mailcli oauth-client EMAIL ID                Configure the OAuth app.", "mailcli oauth-client EMAIL ID                Configura la aplicación OAuth."},
    {"mailcli login EMAIL [--oauth2]               Testa IMAP e SMTP.", "mailcli login EMAIL [--oauth2]               Test IMAP and SMTP.", "mailcli login EMAIL [--oauth2]               Prueba IMAP y SMTP."},
    {"mailcli folders EMAIL                       Lista pastas remotas.", "mailcli folders EMAIL                       List remote folders.", "mailcli folders EMAIL                       Lista las carpetas remotas."},
    {"mailcli contacts EMAIL                       Lista contatos recentes.", "mailcli contacts EMAIL                       List recent contacts.", "mailcli contacts EMAIL                       Lista los contactos recientes."},
    {"mailcli inbox EMAIL [opções]                 Lista e filtra mensagens.", "mailcli inbox EMAIL [options]                List and filter messages.", "mailcli inbox EMAIL [opciones]               Lista y filtra mensajes."},
    {"mailcli search EMAIL TERMO                   Pesquisa no servidor IMAP.", "mailcli search EMAIL TERM                    Search the IMAP server.", "mailcli search EMAIL TÉRMINO                 Busca en el servidor IMAP."},
    {"mailcli read EMAIL UID                       Mostra uma mensagem completa.", "mailcli read EMAIL UID                       Show a full message.", "mailcli read EMAIL UID                       Muestra un mensaje completo."},
    {"mailcli act EMAIL UID AÇÃO                   Altera o estado de uma mensagem.", "mailcli act EMAIL UID ACTION                 Change a message's status.", "mailcli act EMAIL UID ACCIÓN                 Cambia el estado de un mensaje."},
    {"mailcli attachments EMAIL UID                Baixa os anexos da mensagem.", "mailcli attachments EMAIL UID                Download message attachments.", "mailcli attachments EMAIL UID                Descarga los adjuntos del mensaje."},
    {"mailcli send EMAIL --to ENDEREÇO             Envia uma mensagem.", "mailcli send EMAIL --to ADDRESS              Send a message.", "mailcli send EMAIL --to DIRECCIÓN            Envía un mensaje."},
    {"mailcli reply EMAIL UID --body TEXTO         Responde ao remetente.", "mailcli reply EMAIL UID --body TEXT          Reply to the sender.", "mailcli reply EMAIL UID --body TEXTO         Responde al remitente."},
    {"mailcli forward EMAIL UID PARA --body TEXTO  Encaminha uma mensagem.", "mailcli forward EMAIL UID TO --body TEXT     Forward a message.", "mailcli forward EMAIL UID PARA --body TEXTO  Reenvía un mensaje."},
    {"mailcli draft EMAIL show|send|clear|save     Gerencia o rascunho local.", "mailcli draft EMAIL show|send|clear|save     Manage the local draft.", "mailcli draft EMAIL show|send|clear|save     Administra el borrador local."},
    {"mailcli -h ou --help                         Mostra esta ajuda.", "mailcli -h or --help                         Show this help.", "mailcli -h o --help                           Muestra esta ayuda."},
    {"mailcli --version                            Mostra a versão instalada.", "mailcli --version                            Show the installed version.", "mailcli --version                            Muestra la versión instalada."},
    {"mailcli -l LOCALE                            Altera o idioma (en_US, pt_BR, es_ES).", "mailcli -l LOCALE                            Change the language (en_US, pt_BR, es_ES).", "mailcli -l LOCALE                            Cambia el idioma (en_US, pt_BR, es_ES)."},
    {"MAILCLI_UI=plain desativa as molduras.", "MAILCLI_UI=plain disables frames.", "MAILCLI_UI=plain desactiva los marcos."},
    {"MAILCLI_UI=unicode força as molduras Unicode.", "MAILCLI_UI=unicode forces Unicode frames.", "MAILCLI_UI=unicode fuerza los marcos Unicode."},
    {"Senhas são digitadas sem eco; tokens OAuth ficam no cofre do sistema.", "Passwords are hidden; OAuth tokens are stored in the system credential vault.", "Las contraseñas no se muestran; los tokens OAuth se guardan en el almacén del sistema."},
    {"Abre esta ajuda.", "Show this help.", "Muestra esta ayuda."},
    {"Testa o acesso IMAP e SMTP.", "Test IMAP and SMTP access.", "Prueba el acceso IMAP y SMTP."},
    {"E-mail                         IMAP                    SMTP", "Email                          IMAP                    SMTP", "Correo                         IMAP                    SMTP"},
    {"Conta não cadastrada.\n", "Account is not configured.\n", "La cuenta no está registrada.\n"},
    {"Não foi possível ler a forma de autenticação.\n", "Could not read the authentication method.\n", "No se pudo leer el método de autenticación.\n"},
    {"Nome de usuário inválido.\n", "Invalid username.\n", "Nombre de usuario no válido.\n"},
    {"Não foi possível ler o segredo do aplicativo no terminal.\n", "Could not read the app secret from the terminal.\n", "No se pudo leer el secreto de la aplicación desde la terminal.\n"},
    {"Não foi possível concluir a autorização. Confira a configuração do aplicativo OAuth e tente novamente.\n", "Could not complete authorization. Check the OAuth app configuration and try again.\n", "No se pudo completar la autorización. Revise la configuración de OAuth e inténtelo de nuevo.\n"},
    {"Não foi possível ler o segredo do terminal.\n", "Could not read the secret from the terminal.\n", "No se pudo leer el secreto desde la terminal.\n"},
    {"A entrada funcionou, mas o envio não foi autenticado. Confira as configurações SMTP.\n", "Incoming mail worked, but outgoing mail authentication failed. Check the SMTP settings.\n", "El correo entrante funcionó, pero falló la autenticación SMTP. Revise la configuración.\n"},
    {"Aviso: a senha não foi guardada no cofre do sistema.\n", "Warning: the password was not saved in the system credential vault.\n", "Aviso: la contraseña no se guardó en el almacén del sistema.\n"},
    {"Argumentos inválidos para '%s'. Consulte '%s %s --help'.\n", "Invalid arguments for '%s'. See '%s %s --help'.\n", "Argumentos no válidos para '%s'. Consulte '%s %s --help'.\n"},
    {"Conta não encontrada ou falha ao remover.\n", "Account not found or could not be removed.\n", "No se encontró la cuenta o no se pudo eliminar.\n"},
    {"Identificador salvo; o segredo não foi guardado no cofre do sistema. Informe-o no próximo acesso ou desbloqueie o cofre.\n", "Client ID saved; the secret was not stored in the system vault. Enter it at the next sign-in or unlock the vault.\n", "ID guardado; el secreto no se almacenó en el almacén del sistema. Introdúzcalo al iniciar sesión o desbloquee el almacén.\n"},
    {"Provedor não reconhecido. Informe os cinco parâmetros de servidor manualmente.\n", "Provider not recognized. Enter the five server settings manually.\n", "Proveedor desconocido. Introduzca manualmente los cinco parámetros del servidor.\n"},
    {"Dados inválidos. Portas devem estar entre 1 e 65535.\n", "Invalid settings. Ports must be between 1 and 65535.\n", "Configuración no válida. Los puertos deben estar entre 1 y 65535.\n"},
    {"O Gmail recusou a autenticação IMAP por senha. Use OAuth ou uma senha de app do Google; a senha normal da conta não é aceita nesse acesso.\n", "Gmail rejected IMAP password authentication. Use OAuth or a Google app password; the account password is not accepted for this access.\n", "Gmail rechazó la autenticación IMAP con contraseña. Use OAuth o una contraseña de aplicación de Google; la contraseña normal no se acepta aquí.\n"},
    {"Esta conta ainda não tem credencial salva.\n", "This account has no saved credentials yet.\n", "Esta cuenta todavía no tiene credenciales guardadas.\n"},
    {"Conta não cadastrada: %s\n", "Account is not configured: %s\n", "Cuenta no registrada: %s\n"},
    {"Não foi possível determinar os nomes de usuário da conta.\n", "Could not determine the account usernames.\n", "No se pudieron determinar los nombres de usuario de la cuenta.\n"},
    {"Não foi possível ler o segredo OAuth.\n", "Could not read the OAuth secret.\n", "No se pudo leer el secreto de OAuth.\n"},
    {"Não foi possível ler a senha no terminal. Para usar OAuth, configure o identificador do aplicativo e escolha essa opção.\n", "Could not read the password from the terminal. To use OAuth, configure the app ID and select that option.\n", "No se pudo leer la contraseña desde la terminal. Para usar OAuth, configure el ID de la aplicación y elija esa opción.\n"},
    {"Aviso: a senha não pôde ser guardada no cofre do sistema.\n", "Warning: the password could not be saved in the system credential vault.\n", "Aviso: no se pudo guardar la contraseña en el almacén del sistema.\n"},
    {"Aviso: não foi possível atualizar o cache local.\n", "Warning: could not update the local cache.\n", "Aviso: no se pudo actualizar la caché local.\n"},
    {"Aviso: servidor indisponível; exibindo a cópia local.\n", "Warning: server unavailable; showing the local copy.\n", "Aviso: servidor no disponible; se muestra la copia local.\n"},
    {"Não há cópia local para esta pasta.\n", "There is no local copy of this folder.\n", "No hay una copia local de esta carpeta.\n"},
    {"╭─ CAIXA DE ENTRADA · ", "╭─ INBOX · ", "╭─ BANDEJA DE ENTRADA · "},
    {"\n╰─ %zu de %zu mensagem%s\n\n", "\n╰─ %zu of %zu message%s\n\n", "\n╰─ %zu de %zu mensaje%s\n\n"},
    {"Opções inválidas. Consulte 'mailcli --help'.\n", "Invalid options. See 'mailcli --help'.\n", "Opciones no válidas. Consulte 'mailcli --help'.\n"},
    {"Opção inválida para read.\n", "Invalid option for read.\n", "Opción no válida para read.\n"},
    {"Opção inválida para act.\n", "Invalid option for act.\n", "Opción no válida para act.\n"},
    {"Opção inválida para attachments.\n", "Invalid option for attachments.\n", "Opción no válida para attachments.\n"},
    {"Opção inválida para envio. Consulte 'mailcli send --help'.\n", "Invalid send option. See 'mailcli send --help'.\n", "Opción de envío no válida. Consulte 'mailcli send --help'.\n"},
    {"Não foi possível ler o texto; o limite é 8 KiB.\n", "Could not read the message body; the limit is 8 KiB.\n", "No se pudo leer el texto; el límite es 8 KiB.\n"},
    {"A mensagem está vazia; informe o texto ou um anexo.\n", "The message is empty; provide text or an attachment.\n", "El mensaje está vacío; introduzca texto o un adjunto.\n"},
    {"Opção inválida para resposta ou encaminhamento.\n", "Invalid reply or forward option.\n", "Opción no válida para responder o reenviar.\n"},
    {"Não foi possível identificar o endereço do remetente.\n", "Could not determine the sender's address.\n", "No se pudo identificar la dirección del remitente.\n"},
    {"Opção inválida. Use '%s --help'.\n", "Invalid option. Use '%s --help'.\n", "Opción no válida. Use '%s --help'.\n"},
    {"(nenhuma conta cadastrada)", "(no accounts configured)", "(no hay cuentas registradas)"},
    {"(nenhum contato recente)", "(no recent contacts)", "(no hay contactos recientes)"},
    {"Usuário IMAP", "IMAP username", "Usuario IMAP"},
    {"Usuário SMTP", "SMTP username", "Usuario SMTP"},
    {"Senha do serviço de e-mail (ou senha específica de aplicativo): ", "Email account password (or app password): ", "Contraseña del correo (o contraseña de aplicación): "},
    {"Segredo do aplicativo OAuth (Enter se o aplicativo for público): ", "OAuth app secret (press Enter if the app is public): ", "Secreto de la aplicación OAuth (pulse Enter si es pública): "},
    {"Segredo do aplicativo (Enter se o aplicativo for público): ", "App secret (press Enter if the app is public): ", "Secreto de la aplicación (pulse Enter si es pública): "},
    {"Segredo do aplicativo OAuth (Enter se não houver): ", "OAuth app secret (press Enter if none): ", "Secreto de la aplicación OAuth (pulse Enter si no hay): "},
    {"Esta conta ainda não tem credencial salva.\n1: senha do serviço de e-mail (ou senha específica de aplicativo)\n2: autorização OAuth no navegador\nEscolha 1 ou 2: ", "This account has no saved credentials.\n1: email account password (or app password)\n2: OAuth in the browser\nChoose 1 or 2: ", "Esta cuenta no tiene credenciales guardadas.\n1: contraseña del correo (o contraseña de aplicación)\n2: OAuth en el navegador\nElija 1 o 2: "},
    {"Digite 1 ou 2.\n", "Enter 1 or 2.\n", "Introduzca 1 o 2.\n"},
    {"Para OAuth: mailcli oauth-client %s IDENTIFICADOR; depois mailcli login %s --oauth2.\n", "For OAuth: mailcli oauth-client %s CLIENT_ID; then mailcli login %s --oauth2.\n", "Para OAuth: mailcli oauth-client %s ID_CLIENTE; después mailcli login %s --oauth2.\n"},
    {"Erro ao listar contas: %s\n", "Error listing accounts: %s\n", "Error al listar las cuentas: %s\n"},
    {"Nenhuma conta cadastrada.", "No accounts configured.", "No hay cuentas registradas."},
    {"Falha na autenticação IMAP: ", "IMAP authentication failed: ", "Falló la autenticación IMAP: "},
    {"Falha na autorização: ", "Authorization failed: ", "Falló la autorización: "},
    {"Falha na consulta da pasta: ", "Folder query failed: ", "Falló la consulta de la carpeta: "},
    {"Não foi possível listar as pastas: ", "Could not list folders: ", "No se pudieron listar las carpetas: "},
    {"Não foi possível ler a mensagem: ", "Could not read the message: ", "No se pudo leer el mensaje: "},
    {"Não foi possível alterar a mensagem: ", "Could not change the message: ", "No se pudo cambiar el mensaje: "},
    {"Falha ao baixar anexos: ", "Attachment download failed: ", "Falló la descarga de adjuntos: "},
    {"Não foi possível abrir a mensagem: ", "Could not open the message: ", "No se pudo abrir el mensaje: "},
    {"Não foi possível enviar: %s", "Could not send the message: %s", "No se pudo enviar el mensaje: %s"},
    {"Cópia local:", "Local copy:", "Copia local:"},
    {"%s %lu · %s%s", "%s %lu · %s%s", "%s %lu · %s%s"},
    {" · ★ Sinalizada", " · ★ Starred", " · ★ Destacado"},
    {"  ★ Sinalizada", "  ★ Starred", "  ★ Destacado"},
    {"Data: %s", "Date: %s", "Fecha: %s"},
    {"De: %s", "From: %s", "De: %s"},
    {"Assunto: %s", "Subject: %s", "Asunto: %s"},
    {"Uso: %s oauth-client EMAIL CLIENT_ID", "Usage: %s oauth-client EMAIL CLIENT_ID", "Uso: %s oauth-client EMAIL ID_CLIENTE"},
    {"Configure o ID com: mailcli oauth-client EMAIL CLIENT_ID.", "Set the app ID with: mailcli oauth-client EMAIL CLIENT_ID.", "Configure el ID con: mailcli oauth-client EMAIL ID_CLIENTE."},
    {"%s [tecla Enter usa %s]: ", "%s [press Enter to use %s]: ", "%s [pulse Enter para usar %s]: "},
    {"%s (use o valor do provedor): ", "%s (use the provider's value): ", "%s (use el valor del proveedor): "},
    {"mailcli oauth-client EMAIL CLIENT_ID         Configura o aplicativo OAuth.", "mailcli oauth-client EMAIL CLIENT_ID         Configure the OAuth app.", "mailcli oauth-client EMAIL ID_CLIENTE        Configura la aplicación OAuth."},
    {"Uso: %s account-add EMAIL [SERVER SETTINGS]", "Usage: %s account-add EMAIL [SERVER SETTINGS]", "Uso: %s account-add EMAIL [CONFIGURACIÓN DEL SERVIDOR]"},
    {"(sem data)", "(no date)", "(sin fecha)"},
    {"erro desconhecido", "unknown error", "error desconocido"},
    {"confira a configuração OAuth", "check the OAuth configuration", "revise la configuración de OAuth"},
    {"erro de rede", "network error", "error de red"},
    {"falha SMTP", "SMTP failure", "falló SMTP"},
    {"Proton Mail não oferece IMAP/SMTP direto com OAuth; mailcli não usa Proton Bridge.", "Proton Mail does not offer direct IMAP/SMTP with OAuth; MailCLI does not use Proton Bridge.", "Proton Mail no ofrece IMAP/SMTP directo con OAuth; MailCLI no usa Proton Bridge."},
    {"Pode exigir OAuth2 ou senha de app.", "May require OAuth2 or an app password.", "Puede requerir OAuth2 o una contraseña de aplicación."},
    {"OAuth2 necessário; talvez precise habilitar IMAP.", "OAuth2 is required; you may need to enable IMAP.", "Se requiere OAuth2; quizá tenga que habilitar IMAP."},
    {"Use uma senha específica de app da Apple.", "Use an Apple app-specific password.", "Use una contraseña específica de aplicación de Apple."},
    {"Senha de app pode ser necessária.", "An app password may be required.", "Puede que se requiera una contraseña de aplicación."},
    {"Pode exigir uma senha de app.", "May require an app password.", "Puede requerir una contraseña de aplicación."},
    {"Requer plano IMAP/SMTP e senha de app.", "Requires an IMAP/SMTP plan and an app password.", "Requiere un plan IMAP/SMTP y una contraseña de aplicación."},
    {"Pode exigir ativar acesso IMAP nas configurações.", "You may need to enable IMAP access in settings.", "Puede que tenga que habilitar el acceso IMAP en la configuración."},
    {"Ative IMAP; use uma senha de app.", "Enable IMAP and use an app password.", "Active IMAP y use una contraseña de aplicación."},
    {"Perfil pessoal; Zoho corporativo usa outros servidores.", "Personal profile; business Zoho uses different servers.", "Perfil personal; Zoho empresarial usa otros servidores."},
    {"Servidor e modo de autenticação precisam ser informados pelo provedor.", "The provider must supply the server and authentication settings.", "El proveedor debe indicar el servidor y el método de autenticación."}
    ,{"Uso: mailcli search EMAIL TERMO [--folder PASTA] [--limit 1..300]", "Usage: mailcli search EMAIL TERM [--folder FOLDER] [--limit 1..300]", "Uso: mailcli search EMAIL TÉRMINO [--folder CARPETA] [--limit 1..300]"}
    ,{"Uso: mailcli read EMAIL UID [--folder PASTA]", "Usage: mailcli read EMAIL UID [--folder FOLDER]", "Uso: mailcli read EMAIL UID [--folder CARPETA]"}
    ,{"Uso: mailcli send EMAIL --to ENDEREÇO --subject ASSUNTO (--body TEXTO | --body-file ARQUIVO) [--attachment ARQUIVO] [--in-reply-to ID]", "Usage: mailcli send EMAIL --to ADDRESS --subject SUBJECT (--body TEXT | --body-file FILE) [--attachment FILE] [--in-reply-to ID]", "Uso: mailcli send EMAIL --to DIRECCIÓN --subject ASUNTO (--body TEXTO | --body-file ARCHIVO) [--attachment ARCHIVO] [--in-reply-to ID]"}
    ,{"Uso: mailcli reply EMAIL UID --body TEXTO [--folder PASTA]", "Usage: mailcli reply EMAIL UID --body TEXT [--folder FOLDER]", "Uso: mailcli reply EMAIL UID --body TEXTO [--folder CARPETA]"}
    ,{"Uso: mailcli forward EMAIL UID PARA --body TEXTO [--folder PASTA]", "Usage: mailcli forward EMAIL UID TO --body TEXT [--folder FOLDER]", "Uso: mailcli forward EMAIL UID PARA --body TEXTO [--folder CARPETA]"}
    ,{"Uso: mailcli act EMAIL UID ler|nao-lida|sinalizar|dessinalizar|excluir|arquivar [--folder PASTA]", "Usage: mailcli act EMAIL UID read|unread|star|unstar|delete|archive [--folder FOLDER]", "Uso: mailcli act EMAIL UID leer|no-leida|marcar|desmarcar|eliminar|archivar [--folder CARPETA]"}
    ,{"Uso: mailcli attachments EMAIL UID [--folder PASTA] [--output PASTA_EXISTENTE]", "Usage: mailcli attachments EMAIL UID [--folder FOLDER] [--output EXISTING_FOLDER]", "Uso: mailcli attachments EMAIL UID [--folder CARPETA] [--output CARPETA_EXISTENTE]"}
    ,{"Uso: mailcli folders EMAIL", "Usage: mailcli folders EMAIL", "Uso: mailcli folders EMAIL"}
    ,{"Uso: mailcli contacts EMAIL", "Usage: mailcli contacts EMAIL", "Uso: mailcli contacts EMAIL"}
    ,{"Uso: mailcli draft EMAIL show|send|clear|save PARA ASSUNTO TEXTO [ANEXO]", "Usage: mailcli draft EMAIL show|send|clear|save TO SUBJECT TEXT [ATTACHMENT]", "Uso: mailcli draft EMAIL show|send|clear|save PARA ASUNTO TEXTO [ADJUNTO]"}
    ,{"Ação desconhecida.", "Unknown action.", "Acción desconocida."}
};

static char active_language[6] = "en_US";

static const char *config_path(char path[4096])
{
    const char *base = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    int n;
    if (base != NULL && base[0] != '\0')
        n = snprintf(path, 4096, "%s/mailcli/language", base);
    else if (home != NULL && home[0] != '\0')
        n = snprintf(path, 4096, "%s/.config/mailcli/language", home);
    else return NULL;
    return n > 0 && n < 4096 ? path : NULL;
}

static int normalize_locale(const char *locale, char output[6])
{
    if (locale == NULL) return -1;
    if (strcasecmp(locale, "en") == 0 || strcasecmp(locale, "en_US") == 0 ||
        strcasecmp(locale, "en-US") == 0) strcpy(output, "en_US");
    else if (strcasecmp(locale, "es") == 0 || strcasecmp(locale, "es_ES") == 0 ||
             strcasecmp(locale, "es-ES") == 0) strcpy(output, "es_ES");
    else if (strcasecmp(locale, "pt") == 0 || strcasecmp(locale, "pt_BR") == 0 ||
             strcasecmp(locale, "pt-BR") == 0) strcpy(output, "pt_BR");
    else return -1;
    return 0;
}

int i18n_set_language(const char *locale)
{
    char normalized[6];
    char path[4096], directory[4096];
    const char *configured;
    const char *slash;
    FILE *file;
    mode_t old_mask;
    if (normalize_locale(locale, normalized) != 0) return -1;
    configured = config_path(path);
    if (configured == NULL) return -1;
    slash = strrchr(path, '/');
    if (slash == NULL || (size_t)(slash - path) >= sizeof(directory)) return -1;
    memcpy(directory, path, (size_t)(slash - path));
    directory[slash - path] = '\0';
    char parent[4096];
    (void)snprintf(parent, sizeof(parent), "%s", directory);
    char *parent_slash = strrchr(parent, '/');
    if (parent_slash != NULL && parent_slash != parent) {
        *parent_slash = '\0';
        if (mkdir(parent, 0700) != 0 && errno != EEXIST) return -1;
    }
    if (mkdir(directory, 0700) != 0 && errno != EEXIST) return -1;
    old_mask = umask(0077);
    file = fopen(path, "w");
    if (file != NULL) {
        int ok = fprintf(file, "%s\n", normalized) > 0;
        if (fclose(file) != 0) ok = 0;
        (void)umask(old_mask);
        if (!ok) return -1;
    } else {
        (void)umask(old_mask);
        return -1;
    }
    strcpy(active_language, normalized);
    return 0;
}

void i18n_init(void)
{
    char path[4096], value[32];
    FILE *file;
    if (config_path(path) == NULL || (file = fopen(path, "r")) == NULL) return;
    if (fgets(value, sizeof(value), file) != NULL) {
        char normalized[6];
        value[strcspn(value, "\r\n")] = '\0';
        if (normalize_locale(value, normalized) == 0) strcpy(active_language, normalized);
    }
    fclose(file);
}

const char *i18n_language(void)
{
    return active_language;
}

const char *i18n_translate(const char *source)
{
    if (source == NULL || strcmp(active_language, "pt_BR") == 0) return source;
    for (size_t i = 0; i < sizeof(translations) / sizeof(translations[0]); ++i) {
        if (strcmp(source, translations[i].source) == 0)
            return strcmp(active_language, "es_ES") == 0
                ? translations[i].spanish : translations[i].english;
    }
    return source;
}
