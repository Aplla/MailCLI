#include "ui.h"
#include "backup.h"
#include "mailbox_service.h"
#include "application.h"
#include "storage.h"
#include "network.h"
#include "oauth.h"
#include "auth_task.h"
#include "task_queue.h"
#include "mail_tasks.h"
#include "i18n.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <ncurses.h>
#include <glib.h>
#include <json-c/json.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>

#define UI_KEY_SHIFT_ENTER (KEY_MAX + 1)
#define UI_KEY_KITTY_ESCAPE (KEY_MAX + 2)

static MailMessage inbox_messages[MAILCLI_INBOX_LIMIT];
static size_t inbox_message_count;
static size_t inbox_visible_messages[MAILCLI_INBOX_LIMIT];
static size_t inbox_thread_counts[MAILCLI_INBOX_LIMIT];
static size_t inbox_visible_count;
static size_t inbox_category_counts[6];
static unsigned long inbox_uidvalidity;
static size_t inbox_selected;
static size_t inbox_scroll;
static char inbox_account[256];
static char inbox_mailbox[256] = "INBOX";
static char inbox_search[128];
static int inbox_unread_only;
static int inbox_starred_only;
static int inbox_all_categories;
static int inbox_remote_search;
static char inbox_filter_from[256];
static char inbox_filter_subject[256];
static char inbox_filter_after[16];
static char inbox_filter_before[16];
static char inbox_saved_filter[256];
static MailCategory inbox_category = MAIL_CATEGORY_PRIMARY;
static char prompt_contact_choices[5][256];
static size_t prompt_contact_count;
static size_t prompt_contact_next;
static int inbox_loaded;
static int inbox_is_cache;
static int inbox_offline_mode;
static int inbox_offline_empty;
static int inbox_syncing;
static char inbox_notice[128];
static time_t inbox_notice_until;
static char inbox_sync_error[128];
static char registered_accounts[MAILCLI_ACCOUNT_LIMIT][256];
static size_t registered_account_count;
static size_t account_selected;
static size_t account_scroll;
static int registered_account_state[MAILCLI_ACCOUNT_LIMIT];
static int sidebar_selected = 0;
static sqlite3 *active_db;
static int inbox_threaded;
static char tui_keys[16] = {'q','a','s','l','c','i','p','f','u','v','d','e','/','z','t','m'};
static const char *const tui_key_actions[16] = {
    "quit", "add-account", "switch-account", "refresh", "compose", "inbox",
    "purchases", "folders", "unread", "starred", "delete", "archive", "search", "snooze", "threads", "tools"
};

static void load_tui_keybindings(void)
{
    char path[4096];
    if (i18n_user_config_path("keys", path, sizeof(path), 0) != 0) return;
    FILE *file = fopen(path, "r");
    if (file == NULL) return;
    char line[128];
    while (fgets(line, sizeof(line), file) != NULL) {
        char *equals = strchr(line, '=');
        if (equals == NULL) continue;
        *equals++ = '\0';
        char *end = strpbrk(equals, "\r\n");
        if (end != NULL) *end = '\0';
        if (equals[0] == '\0' || equals[1] != '\0') continue;
        for (size_t i = 0; i < sizeof(tui_key_actions) / sizeof(tui_key_actions[0]); ++i)
            if (strcmp(line, tui_key_actions[i]) == 0) tui_keys[i] = equals[0];
    }
    fclose(file);
}

static int tui_key_pressed(int key, size_t action)
{
    if (action >= sizeof(tui_keys)) return 0;
    int binding = (unsigned char)tui_keys[action];
    return key == binding || (isalpha(binding) && key == toupper(binding)) ||
        (isalpha(binding) && key == tolower(binding));
}

enum {
    NAV_INBOX, NAV_STARRED, NAV_SNOOZED, NAV_SENT, NAV_DRAFTS, NAV_PURCHASES,
    NAV_IMPORTANT, NAV_SCHEDULED, NAV_ALL_MAIL, NAV_SPAM, NAV_TRASH, NAV_COUNT
};

static const char *const sidebar_names[NAV_COUNT] = {
    "Caixa de entrada", "Sinalizados", "Adiados", "Enviados", "Rascunhos",
    "Compras", "Importantes", "Programados", "Todos os e-mails", "Spam", "Lixeira"
};
static const char *const sidebar_icons[NAV_COUNT] = {
    "▣", "☆", "◷", "↗", "≡", "◇", "★", "◷", "▦", "!", "▱"
};
static const char *const category_names[] = {
    "Principal", "Social", "Promoções", "Atualizações", "Fóruns", "Compras"
};
static char known_mailboxes[128][256];
static size_t known_mailbox_count;

enum {
    UI_PAIR_BASE = 1,
    UI_PAIR_HEADER,
    UI_PAIR_MUTED,
    UI_PAIR_ACCENT,
    UI_PAIR_SELECTED,
    UI_PAIR_DIVIDER,
    UI_PAIR_WARNING,
    UI_PAIR_ERROR,
    UI_PAIR_STAR,
    UI_PAIR_SIDEBAR,
    UI_PAIR_SIDEBAR_MUTED,
    UI_PAIR_SIDEBAR_ACCENT,
    UI_PAIR_SIDEBAR_ACTIVE_ICON
};

typedef struct {
    const char *background;
    const char *sidebar;
    const char *foreground;
    const char *muted;
    const char *accent;
    const char *accent_background;
    const char *border;
    const char *warning;
    const char *error;
    const char *star;
} UiPalette;

static const UiPalette palette_ukiyoe = {
    "#101C2B", "#142236", "#F5EBD8", "#8BAFBD", "#92C1D1",
    "#263C50", "#526D7A", "#E2C07C", "#FFB4AB", "#E2C07C"
};
static const UiPalette palette_mahiro = {
    "#241F23", "#1D191D", "#E99AB9", "#A5949D", "#E99AB9",
    "#40343B", "#65515D", "#F7D98A", "#D66B88", "#F7D98A"
};

static unsigned int hex_rgb(const char *hex)
{
    unsigned int red = 0, green = 0, blue = 0;
    if (hex != NULL) (void)sscanf(hex, "#%02x%02x%02x", &red, &green, &blue);
    return (red << 16) | (green << 8) | blue;
}

static short nearest_terminal_color(const char *hex)
{
    unsigned int target = hex_rgb(hex);
    int red = (int)((target >> 16) & 0xff);
    int green = (int)((target >> 8) & 0xff);
    int blue = (int)(target & 0xff);
    long best_distance = LONG_MAX;
    short best = COLOR_WHITE;
    int limit = COLORS >= 256 ? 256 : COLORS >= 16 ? 16 : 8;
    for (int index = 0; index < limit; ++index) {
        int r, g, b;
        if (index < 16) {
            static const unsigned char ansi[16][3] = {
                {0,0,0},{205,0,0},{0,205,0},{205,205,0},{0,0,238},{205,0,205},{0,205,205},{229,229,229},
                {127,127,127},{255,0,0},{0,255,0},{255,255,0},{92,92,255},{255,0,255},{0,255,255},{255,255,255}
            };
            r = ansi[index][0]; g = ansi[index][1]; b = ansi[index][2];
        } else if (index < 232) {
            int value = index - 16;
            static const int levels[] = {0, 95, 135, 175, 215, 255};
            r = levels[value / 36]; g = levels[(value / 6) % 6]; b = levels[value % 6];
        } else {
            r = g = b = 8 + (index - 232) * 10;
        }
        long dr = red - r, dg = green - g, db = blue - b;
        long distance = dr * dr + dg * dg + db * db;
        if (distance < best_distance) { best_distance = distance; best = (short)index; }
    }
    return best;
}

static void init_ui_theme(void)
{
    const char *choice = getenv("MAILCLI_THEME");
    const UiPalette *palette = choice != NULL && strcasecmp(choice, "mahiro") == 0
        ? &palette_mahiro : &palette_ukiyoe;
    if (!has_colors() || start_color() == ERR) return;
    (void)use_default_colors();
    short background = nearest_terminal_color(palette->background);
    short sidebar = nearest_terminal_color(palette->sidebar);
    short foreground = nearest_terminal_color(palette->foreground);
    short muted = nearest_terminal_color(palette->muted);
    short accent = nearest_terminal_color(palette->accent);
    short accent_bg = nearest_terminal_color(palette->accent_background);
    short border = nearest_terminal_color(palette->border);
    (void)init_pair(UI_PAIR_BASE, foreground, background);
    (void)init_pair(UI_PAIR_HEADER, accent, sidebar);
    (void)init_pair(UI_PAIR_MUTED, muted, background);
    (void)init_pair(UI_PAIR_ACCENT, accent, background);
    (void)init_pair(UI_PAIR_SELECTED, foreground, accent_bg);
    (void)init_pair(UI_PAIR_DIVIDER, border, background);
    (void)init_pair(UI_PAIR_WARNING, nearest_terminal_color(palette->warning), background);
    (void)init_pair(UI_PAIR_ERROR, nearest_terminal_color(palette->error), background);
    (void)init_pair(UI_PAIR_STAR, nearest_terminal_color(palette->star), background);
    (void)init_pair(UI_PAIR_SIDEBAR, foreground, sidebar);
    (void)init_pair(UI_PAIR_SIDEBAR_MUTED, muted, sidebar);
    (void)init_pair(UI_PAIR_SIDEBAR_ACCENT, accent, sidebar);
    (void)init_pair(UI_PAIR_SIDEBAR_ACTIVE_ICON, accent, accent_bg);
    (void)bkgd(COLOR_PAIR(UI_PAIR_BASE));
}

static InboxSyncTask inbox_sync_task = {.mutex = PTHREAD_MUTEX_INITIALIZER};
static InboxSearchTask inbox_search_task = {.mutex = PTHREAD_MUTEX_INITIALIZER};
static MessageFetchTask message_fetch_task = {.mutex = PTHREAD_MUTEX_INITIALIZER};
static InboxActionTask inbox_action_task = {.mutex = PTHREAD_MUTEX_INITIALIZER};
static AttachmentDownloadTask attachment_download_task = {.mutex = PTHREAD_MUTEX_INITIALIZER};
static SmtpSendTask smtp_send_task = {.mutex = PTHREAD_MUTEX_INITIALIZER};
static EmlExportTask eml_export_task = {.mutex = PTHREAD_MUTEX_INITIALIZER};
static MailboxListTask mailbox_list_task = {.mutex = PTHREAD_MUTEX_INITIALIZER};

static int inbox_sync_is_active(void)
{
    (void)pthread_mutex_lock(&inbox_sync_task.mutex);
    int active = inbox_sync_task.active;
    (void)pthread_mutex_unlock(&inbox_sync_task.mutex);
    return active;
}

static char rejected_oauth_account[256]; /* UI thread only. */

static int auth_rejected(const char *error)
{
    return error && (strstr(error, "Login denied") || strstr(error, "Authentication") ||
        strstr(error, "AUTHENTICATIONFAILED") || strstr(error, "535"));
}

static void invalidate_rejected_access(MailSession *session, const char *error)
{
    if (session && session->oauth2 && auth_rejected(error)) session->oauth_access_valid_until = 0;
}

static int session_refresh_token(sqlite3 *db, MailSession *session);
static const char *smtp_error_summary(const char *error);
static int inbox_search_is_active(void);
static int inbox_action_is_active(void);
static void stop_inbox_search(void);
static void stop_message_fetch(void);
static void stop_inbox_action(void);
static void stop_attachment_download(void);
static void stop_eml_export(void);
static void poll_smtp_send(sqlite3 *db);
static void stop_smtp_send(sqlite3 *db);
static void stop_mailbox_list(void);

static size_t utf8_prefix(const char *text, int max_columns)
{
    mbstate_t state = {0};
    size_t bytes = 0;
    int columns = 0;
    while (text[bytes] != '\0') {
        wchar_t character;
        size_t length = mbrtowc(&character, text + bytes, MB_CUR_MAX, &state);
        int width;
        if (length == (size_t)-1 || length == (size_t)-2) {
            memset(&state, 0, sizeof(state));
            length = 1;
            width = 1;
        } else if (length == 0) {
            break;
        } else {
            width = wcwidth(character);
            if (width < 0) width = 1;
        }
        if (columns + width > max_columns) break;
        columns += width;
        bytes += length;
    }
    return bytes;
}

static int utf8_columns(const char *text)
{
    mbstate_t state = {0};
    int columns = 0;
    while (*text != '\0') {
        wchar_t character;
        size_t length = mbrtowc(&character, text, MB_CUR_MAX, &state);
        if (length == (size_t)-1 || length == (size_t)-2) {
            memset(&state, 0, sizeof(state));
            ++text;
            ++columns;
        } else if (length == 0) {
            break;
        } else {
            int width = wcwidth(character);
            columns += width > 0 ? width : 1;
            text += length;
        }
    }
    return columns;
}

static void draw_clipped(int row, int column, const char *text, int max_columns)
{
    if (max_columns <= 0 || row < 0 || row >= LINES || column < 0 || column >= COLS) return;
    size_t bytes = utf8_prefix(text, max_columns);
    if (bytes > (size_t)INT_MAX) bytes = (size_t)INT_MAX;
    (void)mvaddnstr(row, column, text, (int)bytes);
}

static void sender_display_name(const char *from, char *output, size_t capacity)
{
    if (capacity == 0) return;
    output[0] = '\0';
    if (from == NULL || from[0] == '\0') return;
    const char *begin = from;
    const char *end = strchr(from, '<');
    if (end == NULL) end = from + strlen(from);
    while (begin < end && isspace((unsigned char)*begin)) ++begin;
    while (end > begin && isspace((unsigned char)end[-1])) --end;
    if (end - begin >= 2 && begin[0] == '"' && end[-1] == '"') {
        ++begin;
        --end;
    }
    if (begin == end && strchr(from, '<') != NULL) {
        begin = strchr(from, '<') + 1;
        end = strchr(begin, '>');
        if (end == NULL) end = begin + strlen(begin);
    }
    size_t length = (size_t)(end - begin);
    if (length >= capacity) length = capacity - 1;
    memcpy(output, begin, length);
    output[length] = '\0';
}

static void draw_notice(int row, const char *text)
{
    int column = COLS >= 100 ? COLS / 4 + 2 : 2;
    if (row < 0 || row >= LINES) return;
    attrset(COLOR_PAIR(UI_PAIR_WARNING) | A_BOLD);
    move(row, column);
    clrtoeol();
    draw_clipped(row, column, text, COLS - column - 2);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
}

static void draw_content_frame(int divider)
{
    if (LINES < 5 || COLS < 6) return;
    int top = 1, bottom = LINES - 2, right = COLS - 1;
    attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
    mvhline(top, 1, ACS_HLINE, right - 1);
    mvhline(bottom, 1, ACS_HLINE, right - 1);
    mvvline(top + 1, 0, ACS_VLINE, bottom - top - 1);
    mvvline(top + 1, right, ACS_VLINE, bottom - top - 1);
    mvaddch(top, 0, ACS_ULCORNER);
    mvaddch(top, right, ACS_URCORNER);
    mvaddch(bottom, 0, ACS_LLCORNER);
    mvaddch(bottom, right, ACS_LRCORNER);
    if (divider > 1 && divider < right - 1) {
        mvvline(top + 1, divider, ACS_VLINE, bottom - top - 1);
        mvaddch(top, divider, ACS_TTEE);
        mvaddch(bottom, divider, ACS_BTEE);
    }
    attrset(COLOR_PAIR(UI_PAIR_BASE));
}

static void secure_clear(void *memory, size_t size)
{
    volatile unsigned char *p = memory;
    while (size-- > 0) *p++ = 0;
}

static int message_matches_search(const MailMessage *message, const char *query)
{
    size_t query_length = strlen(query);
    if (query_length == 0) return 1;
    const char *fields[] = {message->from, message->subject, message->date, message->body};
    for (size_t field = 0; field < sizeof(fields) / sizeof(fields[0]); ++field)
        if (strcasestr(fields[field], query) != NULL) return 1;
    return 0;
}

static int ui_message_snoozed(const MailMessage *message)
{
    if (active_db == NULL || inbox_account[0] == '\0') return 0;
    char name[320], wake_at[32], mailbox[256], uid[32], empty[8];
    (void)snprintf(name, sizeof(name), "%s:%lu", inbox_mailbox, message->uid);
    if (storage_feature_load(active_db, inbox_account, "snooze", name,
            wake_at, sizeof(wake_at), mailbox, sizeof(mailbox), uid, sizeof(uid),
            empty, sizeof(empty)) != 0) return 0;
    char *end = NULL;
    long long wake = strtoll(wake_at, &end, 10);
    if (end == wake_at || *end != '\0') return 0;
    if ((time_t)wake <= time(NULL)) {
        (void)storage_feature_delete(active_db, inbox_account, "snooze", name);
        return 0;
    }
    return 1;
}

static void normalize_ui_subject(const char *subject, char output[256])
{
    const char *start = subject;
    for (;;) {
        while (*start == ' ' || *start == '\t') start++;
        if (strncasecmp(start, "re:", 3) == 0) start += 3;
        else if (strncasecmp(start, "fwd:", 4) == 0) start += 4;
        else if (strncasecmp(start, "fw:", 3) == 0) start += 3;
        else break;
    }
    while (*start == ' ' || *start == '\t') start++;
    (void)snprintf(output, 256, "%s", start);
}

static int ui_message_date_key(const char *date, char key[11])
{
    const char *cursor = strchr(date, ',');
    cursor = cursor != NULL ? cursor + 1 : date;
    while (*cursor == ' ' || *cursor == '\t') cursor++;
    char *end = NULL;
    errno = 0;
    long day = strtol(cursor, &end, 10);
    if (errno != 0 || end == cursor || day < 1 || day > 31) return -1;
    cursor = end;
    while (*cursor == ' ' || *cursor == '\t') cursor++;
    static const char *const months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    int month = 0;
    for (int i = 0; i < 12; ++i)
        if (g_ascii_strncasecmp(cursor, months[i], 3) == 0) { month = i + 1; break; }
    if (month == 0 || !isspace((unsigned char)cursor[3])) return -1;
    cursor += 3;
    while (*cursor == ' ' || *cursor == '\t') cursor++;
    errno = 0;
    long year = strtol(cursor, &end, 10);
    if (errno != 0 || end == cursor || year < 1900 || year > 9999 ||
        !g_date_valid_dmy((GDateDay)day, (GDateMonth)month, (GDateYear)year)) return -1;
    (void)snprintf(key, 11, "%04ld-%02d-%02ld", year, month, day);
    return 0;
}

static int ui_message_matches_advanced(const MailMessage *message)
{
    if (inbox_filter_from[0] && strcasestr(message->from, inbox_filter_from) == NULL) return 0;
    if (inbox_filter_subject[0] && strcasestr(message->subject, inbox_filter_subject) == NULL) return 0;
    if (!inbox_filter_after[0] && !inbox_filter_before[0]) return 1;
    char date_key[11];
    if (ui_message_date_key(message->date, date_key) != 0) return 0;
    if (inbox_filter_after[0] && strcmp(date_key, inbox_filter_after) < 0) return 0;
    if (inbox_filter_before[0] && strcmp(date_key, inbox_filter_before) > 0) return 0;
    return 1;
}

static void rebuild_inbox_view(void)
{
    inbox_visible_count = 0;
    memset(inbox_category_counts, 0, sizeof(inbox_category_counts));
    memset(inbox_thread_counts, 0, sizeof(inbox_thread_counts));
    for (size_t i = 0; i < inbox_message_count; ++i) {
        MailCategory category = inbox_messages[i].category;
        if (category < MAIL_CATEGORY_PRIMARY || category > MAIL_CATEGORY_PURCHASES)
            category = MAIL_CATEGORY_PRIMARY;
        if (inbox_category_counts[category] < 50) inbox_category_counts[category]++;
        if (ui_message_snoozed(&inbox_messages[i])) continue;
        if ((!inbox_unread_only || !inbox_messages[i].is_read) &&
            (!inbox_starred_only || inbox_messages[i].is_starred) &&
            (inbox_all_categories || category == inbox_category) &&
            (inbox_remote_search || message_matches_search(&inbox_messages[i], inbox_search)) &&
            ui_message_matches_advanced(&inbox_messages[i])) {
            char normalized[256];
            normalize_ui_subject(inbox_messages[i].subject, normalized);
            size_t group = 0;
            if (inbox_threaded) {
                for (; group < inbox_visible_count; ++group) {
                    char existing[256];
                    normalize_ui_subject(inbox_messages[inbox_visible_messages[group]].subject, existing);
                    if (strcasecmp(existing, normalized) == 0) break;
                }
            }
            if (inbox_threaded && group < inbox_visible_count) {
                inbox_thread_counts[group]++;
                if (inbox_messages[i].uid > inbox_messages[inbox_visible_messages[group]].uid)
                    inbox_visible_messages[group] = i;
            } else {
                inbox_visible_messages[inbox_visible_count] = i;
                inbox_thread_counts[inbox_visible_count] = 1;
                inbox_visible_count++;
            }
        }
    }
    if (inbox_selected >= inbox_visible_count)
        inbox_selected = inbox_visible_count ? inbox_visible_count - 1 : 0;
    if (inbox_scroll > inbox_selected) inbox_scroll = inbox_selected;
}

static size_t draw_message_body(const char *text, int first_row, size_t scroll)
{
    int available = COLS - 6;
    size_t line_index = 0;
    if (available < 1) return 0;
    while (*text != '\0') {
        char line[2048];
        mbstate_t state = {0};
        size_t used = 0;
        size_t last_space = 0;
        const char *after_space = NULL;
        int columns = 0;
        while (*text != '\0' && *text != '\n') {
            wchar_t character;
            size_t length, output_length;
            const char *character_start = text;
            char replacement = '\0';
            int width;
            if (*text == '\r') { text++; continue; }
            length = mbrtowc(&character, text, MB_CUR_MAX, &state);
            if (length == (size_t)-1 || length == (size_t)-2) {
                memset(&state, 0, sizeof(state));
                character = L'?';
                replacement = '?';
                length = output_length = 1;
                width = 1;
            } else if (length == 0) break;
            else {
                output_length = length;
                width = wcwidth(character);
            }
            if (g_unichar_type((gunichar)character) == G_UNICODE_FORMAT && character != 0x200d) {
                text += length;
                continue;
            }
            if (iswcntrl((wint_t)character)) {
                character = L' ';
                replacement = ' ';
                output_length = 1;
                width = 1;
                memset(&state, 0, sizeof(state));
            }
            if (width < 0) width = 1;
            if (columns + width > available || used + output_length >= sizeof(line)) {
                if (after_space != NULL && last_space > 0) {
                    used = last_space;
                    text = after_space;
                    while (*text == ' ' || *text == '\t') text++;
                }
                break;
            }
            text += length;
            if (replacement != '\0') line[used++] = replacement;
            else {
                memcpy(line + used, character_start, output_length);
                used += output_length;
            }
            columns += width;
            if (iswspace((wint_t)character)) {
                last_space = used - output_length;
                after_space = text;
            }
        }
        while (used > 0 && line[used - 1] == ' ') used--;
        line[used] = '\0';
        if (used > 0 && line_index >= scroll) {
            size_t row = (size_t)first_row + line_index - scroll;
            if (row < (size_t)(LINES - 2)) (void)mvaddnstr((int)row, 3, line, (int)used);
        }
        line_index++;
        if (*text == '\n') text++;
        else if (*text != '\0' && used == 0) {
            size_t length = mbrlen(text, MB_CUR_MAX, &(mbstate_t){0});
            text += length == (size_t)-1 || length == (size_t)-2 || length == 0 ? 1 : length;
        }
    }
    return line_index;
}

static int prompt_value(int row, const char *label, const char *suggestion,
                        char *value, size_t capacity);
static int prompt_value_at(int row, int column, const char *label, const char *suggestion,
                           const char *initial, char *value, size_t capacity);

static int sidebar_width(int rows, int cols)
{
    if (rows < 20 || cols < 100) return 0;
    int width = cols / 5;
    if (width < 24) width = 24;
    if (width > 30) width = 30;
    return width;
}

static int sidebar_nav_row(int nav, int rows)
{
    if (nav < 0 || nav >= NAV_COUNT) return -1;
    if (rows < 26) return nav + 3;
    return nav < NAV_PURCHASES ? nav + 5 : nav - NAV_PURCHASES + 12;
}

static int sidebar_add_row(int rows)
{
    return rows - 4;
}

static void draw_screen(int rows, int cols, int account_count)
{
    int sidebar = sidebar_width(rows, cols);
    bool show_sidebar = sidebar != 0;
    int content_x = show_sidebar ? sidebar + 2 : 2;
    int content_width = cols - content_x - 2;

    erase();
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(0, 0, ' ', cols);
    mvaddstr(0, 2, " MailCLI ");
    if (cols > 45) mvprintw(0, cols - 22, _("%d conta(s) "), account_count);
    attrset(COLOR_PAIR(UI_PAIR_BASE));

    if (rows < 8 || cols < 40) {
        attrset(COLOR_PAIR(UI_PAIR_WARNING) | A_BOLD);
        mvaddstr(rows / 2, 1, _("Aumente o terminal (mínimo 40x8). Q sai."));
        attrset(COLOR_PAIR(UI_PAIR_BASE));
    } else {
        if (show_sidebar) {
            attrset(COLOR_PAIR(UI_PAIR_SIDEBAR));
            for (int row = 2; row < rows - 2; ++row)
                mvhline(row, 1, ' ', sidebar - 1);
            attrset(COLOR_PAIR(UI_PAIR_SIDEBAR_ACCENT) | A_BOLD);
            mvaddstr(2, 3, "●");
            attrset(COLOR_PAIR(UI_PAIR_SIDEBAR));
            draw_clipped(2, 5, inbox_account[0] ? inbox_account : _("Conta ativa"), sidebar - 7);
            if (rows >= 26) {
                attrset(COLOR_PAIR(UI_PAIR_SIDEBAR_MUTED) | A_BOLD);
                mvaddstr(4, 3, _("PASTAS"));
                mvaddstr(11, 3, _("ORGANIZAÇÃO"));
            }
            for (int nav = 0; nav < NAV_COUNT; ++nav) {
                int nav_row = sidebar_nav_row(nav, rows);
                if (nav_row < 0 || nav_row >= rows - 6) break;
                int selected = nav == sidebar_selected;
                attrset(selected ? COLOR_PAIR(UI_PAIR_SELECTED) : COLOR_PAIR(UI_PAIR_SIDEBAR));
                mvhline(nav_row, 1, ' ', sidebar - 1);
                if (selected) {
                    attrset(COLOR_PAIR(UI_PAIR_SIDEBAR_ACTIVE_ICON) | A_BOLD);
                    mvaddstr(nav_row, 1, "▌");
                }
                attrset(selected ? COLOR_PAIR(UI_PAIR_SIDEBAR_ACTIVE_ICON) | A_BOLD
                                 : COLOR_PAIR(UI_PAIR_SIDEBAR_ACCENT));
                mvaddstr(nav_row, 3, sidebar_icons[nav]);
                attrset(selected ? COLOR_PAIR(UI_PAIR_SELECTED) | A_BOLD
                                 : COLOR_PAIR(UI_PAIR_SIDEBAR));
                draw_clipped(nav_row, 5, _(sidebar_names[nav]), sidebar - 6);
            }
            attrset(COLOR_PAIR(UI_PAIR_SIDEBAR_MUTED) | A_BOLD);
            mvaddstr(rows - 5, 3, _("CONTAS"));
            mvprintw(rows - 5, sidebar - 4, "%d", account_count);
            attrset(COLOR_PAIR(UI_PAIR_SIDEBAR_ACCENT) | A_BOLD);
            mvaddstr(sidebar_add_row(rows), 3, "+");
            draw_clipped(sidebar_add_row(rows), 5, _("Adicionar conta"), sidebar - 10);
            attrset(COLOR_PAIR(UI_PAIR_SIDEBAR_MUTED));
            mvaddch(sidebar_add_row(rows), sidebar - 3, (unsigned char)tui_keys[1]);
            attrset(COLOR_PAIR(UI_PAIR_BASE));
        }
        attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
        mvhline(rows - 2, 0, ACS_HLINE, cols);
        attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
        draw_clipped(2, content_x, inbox_mailbox[0] ? inbox_mailbox : "INBOX", 18);
        attrset(COLOR_PAIR(UI_PAIR_MUTED));
        if (inbox_loaded && inbox_account[0])
            draw_clipped(2, content_x + 20, inbox_account, content_width - 20);
        char status_line[192] = {0};
        attrset(COLOR_PAIR(UI_PAIR_MUTED));
        if (inbox_offline_mode)
            (void)snprintf(status_line, sizeof(status_line),
                _("Offline · até %d mensagens recentes por pasta"), MAILCLI_INBOX_LIMIT);
        else if (inbox_syncing && inbox_message_count == 0)
            (void)snprintf(status_line, sizeof(status_line), "%s", _("Sincronizando mensagens…"));
        else if (inbox_sync_error[0] && inbox_message_count == 0)
            (void)snprintf(status_line, sizeof(status_line),
                _("Falha ao carregar. %c tenta novamente."), tui_keys[3]);
        else if (inbox_loaded) {
            if (inbox_message_count > 0)
                (void)snprintf(status_line, sizeof(status_line), _("%s · %zu visíveis de %zu"),
                    inbox_is_cache ? _("Cópia local") : _("Atualizada agora"),
                    inbox_visible_count, inbox_message_count);
            else
                (void)snprintf(status_line, sizeof(status_line), "%s",
                    inbox_is_cache ? _("Cópia local") : _("Atualizada agora"));
        }
        else (void)snprintf(status_line, sizeof(status_line),
            _("Use %c para entrar e atualizar."), tui_keys[3]);
        int status_width = inbox_search[0] != '\0' ? (content_width * 2) / 3 : content_width;
        draw_clipped(3, content_x, status_line, status_width);
        if (inbox_search[0] != '\0') {
            int search_x = content_x + (content_width * 2) / 3;
            attrset(COLOR_PAIR(UI_PAIR_WARNING) | A_BOLD);
            draw_clipped(3, search_x, inbox_remote_search ? _("Servidor: ") : _("Filtro: "),
                content_width - (search_x - content_x));
            int label_width = utf8_columns(inbox_remote_search ? _("Servidor: ") : _("Filtro: "));
            attrset(COLOR_PAIR(UI_PAIR_WARNING));
            draw_clipped(3, search_x + label_width, inbox_search,
                cols - search_x - label_width - 2);
        }
        if (strcasecmp(inbox_mailbox, "INBOX") == 0) {
            int tab_column = content_x;
            for (int category = MAIL_CATEGORY_PRIMARY; category <= MAIL_CATEGORY_PURCHASES; ++category) {
                char tab[96];
                (void)snprintf(tab, sizeof(tab), category == (int)inbox_category
                    ? "%d %s · %zu" : "%d %s %zu", category + 1,
                    _(category_names[category]), inbox_category_counts[category]);
                int tab_width = utf8_columns(tab);
                int tab_gap = category == MAIL_CATEGORY_PRIMARY ? 2 : 3;
                if (tab_column + tab_width > cols - 2) break;
                attrset(category == (int)inbox_category
                    ? COLOR_PAIR(UI_PAIR_SELECTED) | A_BOLD
                    : COLOR_PAIR(UI_PAIR_MUTED));
                mvhline(4, tab_column, ' ', tab_width);
                draw_clipped(4, tab_column, tab, tab_width);
                tab_column += tab_width + tab_gap;
            }
        }
        attrset(COLOR_PAIR(UI_PAIR_BASE));
        if (inbox_visible_count == 0) {
            attrset(COLOR_PAIR(UI_PAIR_MUTED));
            if (inbox_sync_error[0] && inbox_message_count == 0) {
                mvprintw(6, content_x, _("Falha ao sincronizar: %.80s"), inbox_sync_error);
            } else mvaddstr(6, content_x, inbox_offline_empty
                ? _("Não há cópia local disponível para esta pasta.") : inbox_loaded
                ? (inbox_search[0] || inbox_unread_only || inbox_starred_only
                    ? _("Nenhuma mensagem corresponde aos filtros.")
                    : (inbox_message_count ? _("Nenhuma mensagem nesta categoria.") : _("Nenhuma mensagem nesta caixa.")))
                : _("As mensagens aparecerão aqui após a sincronização."));
            attrset(COLOR_PAIR(UI_PAIR_BASE));
        } else {
            int max_items = rows - 9;
            size_t visible = (size_t)(max_items > 0 ? max_items : 0);
            size_t displayed = inbox_visible_count - inbox_scroll;
            if (displayed > visible) displayed = visible;
            int sender_width = content_width / 4;
            if (sender_width < 16) sender_width = 16;
            if (sender_width > 24) sender_width = 24;
            int sender_x = content_x + 3;
            int subject_x = sender_x + sender_width + 3;
            int cache_x = cols - 4;
            int subject_width = cache_x - subject_x - 2;
            attrset(COLOR_PAIR(UI_PAIR_MUTED) | A_BOLD);
            draw_clipped(5, sender_x, _("REMETENTE"), sender_width);
            if (subject_width > 9) draw_clipped(5, subject_x, _("ASSUNTO"), subject_width);
            attrset(COLOR_PAIR(UI_PAIR_BASE));
            for (size_t offset = 0; offset < displayed; ++offset) {
                size_t i = inbox_scroll + offset;
                const MailMessage *message = &inbox_messages[inbox_visible_messages[i]];
                int row = 6 + (int)offset;
                attrset(i == inbox_selected ? COLOR_PAIR(UI_PAIR_SELECTED)
                    : COLOR_PAIR(UI_PAIR_BASE));
                if (i != inbox_selected && !message->is_read) attron(A_BOLD);
                mvhline(row, content_x, ' ', content_width);
                if (i == inbox_selected) mvaddstr(row, content_x, "›");
                else mvaddch(row, content_x, ' ');
                if (message->is_starred) attrset((i == inbox_selected
                    ? COLOR_PAIR(UI_PAIR_SELECTED) : COLOR_PAIR(UI_PAIR_STAR)) | A_BOLD);
                else if (!message->is_read && i != inbox_selected)
                    attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
                else attrset(i == inbox_selected ? COLOR_PAIR(UI_PAIR_SELECTED) : COLOR_PAIR(UI_PAIR_BASE));
                if (message->is_starred) mvaddch(row, content_x + 1, '*');
                else if (message->is_read) mvaddch(row, content_x + 1, ' ');
                else mvaddstr(row, content_x + 1, "●");
                char sender[256];
                sender_display_name(message->from, sender, sizeof(sender));
                attrset((i == inbox_selected ? COLOR_PAIR(UI_PAIR_SELECTED) :
                    !message->is_read ? COLOR_PAIR(UI_PAIR_ACCENT) : COLOR_PAIR(UI_PAIR_BASE)) |
                    (!message->is_read ? A_BOLD : A_NORMAL));
                draw_clipped(row, sender_x, sender[0] ? sender : _("Remetente desconhecido"),
                    sender_width);
                attrset(i == inbox_selected ? COLOR_PAIR(UI_PAIR_SELECTED)
                    : COLOR_PAIR(UI_PAIR_DIVIDER));
                mvaddstr(row, sender_x + sender_width, " │ ");
                attrset(i == inbox_selected ? COLOR_PAIR(UI_PAIR_SELECTED) : COLOR_PAIR(UI_PAIR_BASE));
                char subject_line[384];
                const char *subject = message->subject[0] ? message->subject : _("(sem assunto)");
                if (inbox_threaded && inbox_thread_counts[i] > 1) {
                    (void)snprintf(subject_line, sizeof(subject_line), _("%s · %zu mensagens"),
                        subject, inbox_thread_counts[i]);
                    subject = subject_line;
                }
                const char *cache_mark = message->body[0] == '\0' ? "H" :
                    strlen(message->body) >= sizeof(message->body) - 1 ? "!" : "P";
                draw_clipped(row, subject_x, subject, subject_width);
                attrset(i == inbox_selected ? COLOR_PAIR(UI_PAIR_SELECTED) :
                    strcmp(cache_mark, "!") == 0 ? COLOR_PAIR(UI_PAIR_WARNING) :
                    strcmp(cache_mark, "P") == 0 ? COLOR_PAIR(UI_PAIR_ACCENT) : COLOR_PAIR(UI_PAIR_MUTED));
                if (cols >= 108) mvaddstr(row, cache_x, cache_mark);
            }
        }
        attrset(COLOR_PAIR(UI_PAIR_MUTED));
        draw_clipped(rows - 3, content_x, _("P prévia · H sem corpo · ! truncada"), content_width);
        attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
        mvhline(rows - 2, 0, ACS_HLINE, cols);
        attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
        mvhline(rows - 1, 0, ' ', cols);
        if (inbox_notice[0] && time(NULL) < inbox_notice_until)
        {
            attrset(COLOR_PAIR(UI_PAIR_WARNING) | A_BOLD);
            draw_clipped(rows - 1, 1, inbox_notice, cols - 2);
        }
        else if (cols >= 88) {
            char footer[384];
            (void)snprintf(footer, sizeof(footer),
                _("↑/↓ mover · Enter abrir · / buscar · G servidor · 1-6 categorias · %c escrever · %c atualizar · %c mais · %c sair"),
                tui_keys[4], tui_keys[3], tui_keys[15], tui_keys[0]);
            attrset(COLOR_PAIR(UI_PAIR_HEADER));
            draw_clipped(rows - 1, 1, footer, cols - 2);
        } else if (cols >= 60) {
            char footer[256];
            (void)snprintf(footer, sizeof(footer),
                _("↑/↓ mover · Enter abrir · / buscar · %c atualizar · %c mais · %c sair"),
                tui_keys[3], tui_keys[15], tui_keys[0]);
            attrset(COLOR_PAIR(UI_PAIR_HEADER));
            draw_clipped(rows - 1, 1, footer, cols - 2);
        } else {
            char footer[256];
            (void)snprintf(footer, sizeof(footer),
                _("/ busca · %c recursos · %c atualiza · %c escreve · %c sai"),
                tui_keys[15], tui_keys[3], tui_keys[4], tui_keys[0]);
            attrset(COLOR_PAIR(UI_PAIR_HEADER));
            draw_clipped(rows - 1, 1, footer, cols - 2);
        }
        attrset(COLOR_PAIR(UI_PAIR_BASE));
    }
    draw_content_frame(show_sidebar ? sidebar : 0);
    if (rows >= 8 && cols >= 40) {
        attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
        if (show_sidebar) mvaddstr(1, 2, _(" CORREIO "));
        draw_clipped(1, show_sidebar ? sidebar + 3 : 2, _(" MENSAGENS "),
            show_sidebar ? cols - sidebar - 5 : cols - 4);
        attrset(COLOR_PAIR(UI_PAIR_BASE));
    }
    refresh();
}

static void compose_message(sqlite3 *db, Account *account, const char *username,
                            const char *secret, int oauth2, const char *initial_recipient,
                            const char *initial_subject, const char *initial_body,
                            const char *in_reply_to);
static int ui_prompt(const char *label, char *value, size_t capacity);
static void open_tools_menu(sqlite3 *db, MailSession *session);
static time_t parse_ui_datetime(const char *text);
static void run_due_scheduled_sends(sqlite3 *db, MailSession *session);

static int message_reply_address(const char *from, char *address, size_t capacity)
{
    const char *start = strchr(from, '<');
    const char *end = start ? strchr(start + 1, '>') : NULL;
    if (start != NULL && end != NULL && end > start + 1) {
        size_t length = (size_t)(end - start - 1);
        if (length >= capacity) return -1;
        memcpy(address, start + 1, length);
        address[length] = '\0';
        return 0;
    }
    if (strchr(from, '@') != NULL && strlen(from) < capacity) {
        (void)snprintf(address, capacity, "%s", from);
        return 0;
    }
    return -1;
}

static int message_body_needs_refresh(const char *body)
{
    static const char *const stale_markers[] = {
        "mso-line-height-rule", "-webkit-text-size-adjust", "-ms-text-size-adjust",
        "border-spacing: 0 !important", "<style", "</style>"
    };
    for (size_t i = 0; i < sizeof(stale_markers) / sizeof(stale_markers[0]); ++i)
        if (strcasestr(body, stale_markers[i]) != NULL) return 1;
    return 0;
}

static size_t draw_message_screen(const MailMessage *message, const char *body,
                                  int first_body_row, int body_fetch_failed, int body_loading,
                                  int attachment_loading,
                                  size_t body_scroll, int offline)
{
    erase();
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(0, 0, ' ', COLS);
    mvaddstr(0, 2, _(" MailCLI · Mensagem "));
    attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
    draw_clipped(2, 3, message->subject[0] ? message->subject : _("(sem assunto)"), COLS - 6);
    attrset(COLOR_PAIR(UI_PAIR_MUTED) | A_BOLD);
    mvaddstr(3, 3, _("De:"));
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    draw_clipped(3, 7, message->from, COLS - 10);
    if (message->date[0]) {
        attrset(COLOR_PAIR(UI_PAIR_MUTED) | A_BOLD);
        mvaddstr(4, 3, _("Data:"));
        attrset(COLOR_PAIR(UI_PAIR_BASE));
        draw_clipped(4, 9, message->date, COLS - 12);
    }
    attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
    mvhline(5, 2, ACS_HLINE, COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    if (body_loading) {
        attrset(COLOR_PAIR(UI_PAIR_MUTED));
        mvaddstr(first_body_row - 1, 2, _("Carregando o corpo completo da mensagem…"));
        attrset(COLOR_PAIR(UI_PAIR_BASE));
    } else if (attachment_loading) {
        attrset(COLOR_PAIR(UI_PAIR_MUTED));
        mvaddstr(first_body_row - 1, 2, _("Baixando anexos…"));
        attrset(COLOR_PAIR(UI_PAIR_BASE));
    } else if (body_fetch_failed) {
        attrset(COLOR_PAIR(UI_PAIR_WARNING));
        mvaddstr(first_body_row - 1, 2, _("Não foi possível carregar o texto atualizado desta mensagem."));
        attrset(COLOR_PAIR(UI_PAIR_BASE));
    } else if (offline && body[0] == '\0') {
        attrset(COLOR_PAIR(UI_PAIR_WARNING));
        mvaddstr(first_body_row - 1, 2, _("O corpo desta mensagem não está disponível na cópia local."));
        attrset(COLOR_PAIR(UI_PAIR_BASE));
    }
    if (!body_loading && !attachment_loading && !body_fetch_failed && body == message->body && body[0]) {
        attrset(COLOR_PAIR(UI_PAIR_WARNING));
        mvaddstr(first_body_row - 1, 2, _("Prévia local; o conteúdo completo não é garantido."));
        attrset(COLOR_PAIR(UI_PAIR_BASE));
    }
    size_t body_total = draw_message_body(body, first_body_row, body_scroll);
    size_t visible = LINES > first_body_row + 2
        ? (size_t)(LINES - first_body_row - 2) : 0;
    int track_height = LINES - first_body_row - 2;
    if (body_total > visible && track_height > 0 && COLS > 3) {
        attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
        for (int i = 0; i < track_height; ++i)
            mvaddch(first_body_row + i, COLS - 2, ACS_VLINE);
        size_t thumb = (size_t)track_height * visible / body_total;
        if (thumb == 0) thumb = 1;
        size_t maximum = body_total - visible;
        size_t thumb_start = maximum == 0 ? 0
            : (size_t)(track_height - (int)thumb) * body_scroll / maximum;
        attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
        for (size_t i = 0; i < thumb && thumb_start + i < (size_t)track_height; ++i)
            mvaddch(first_body_row + (int)(thumb_start + i), COLS - 2, ACS_CKBOARD);
    }
    attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
    mvhline(LINES - 2, 0, ACS_HLINE, COLS);
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(LINES - 1, 0, ' ', COLS);
    attrset(COLOR_PAIR(UI_PAIR_HEADER));
    draw_clipped(LINES - 1, 1, offline
        ? _("Esc voltar  ↑/↓ rolar  Mouse selecionar/copiar  PgUp/PgDn página  Modo offline")
        : _("Esc voltar  ↑/↓ rolar  Mouse selecionar/copiar  R responder  F encaminhar  A anexos"),
        COLS - 2);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    draw_content_frame(0);
    if (COLS >= 20) {
        attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
        mvaddstr(1, 2, _(" LEITURA "));
        attrset(COLOR_PAIR(UI_PAIR_BASE));
    }
    refresh();
    return body_total;
}


static int start_message_fetch(MailSession *session, unsigned long uid, const char *mailbox)
{
    (void)pthread_mutex_lock(&message_fetch_task.mutex);
    if (message_fetch_task.active) {
        (void)pthread_mutex_unlock(&message_fetch_task.mutex);
        return -1;
    }
    mail_session_copy(&message_fetch_task.session, session);
    message_fetch_task.uid = uid;
    (void)snprintf(message_fetch_task.mailbox, sizeof(message_fetch_task.mailbox), "%s", mailbox);
    memset(&message_fetch_task.message, 0, sizeof(message_fetch_task.message));
    message_fetch_task.body = NULL;
    message_fetch_task.body_length = 0;
    message_fetch_task.error[0] = '\0';
    message_fetch_task.status = -1;
    message_fetch_task.done = 0;
    atomic_store(&message_fetch_task.cancel_requested, 0);
    message_fetch_task.active = 1;
    int thread_result = mail_task_submit(&message_fetch_task.thread, message_fetch_worker, &message_fetch_task, &message_fetch_task.cancel_requested);
    if (thread_result != 0) {
        message_fetch_task.active = 0;
        secure_clear(message_fetch_task.session.secret, sizeof(message_fetch_task.session.secret));
        (void)pthread_mutex_unlock(&message_fetch_task.mutex);
        return -1;
    }
    (void)pthread_mutex_unlock(&message_fetch_task.mutex);
    return 0;
}

static void stop_message_fetch(void)
{
    (void)pthread_mutex_lock(&message_fetch_task.mutex);
    int active = message_fetch_task.active;
    if (active) atomic_store(&message_fetch_task.cancel_requested, 1);
    MailTask *thread = message_fetch_task.thread;
    (void)pthread_mutex_unlock(&message_fetch_task.mutex);
    if (active && mail_task_join(thread) != 0) return;
    (void)pthread_mutex_lock(&message_fetch_task.mutex);
    message_fetch_task.active = 0;
    message_fetch_task.done = 0;
    secure_clear(message_fetch_task.session.secret, sizeof(message_fetch_task.session.secret));
    secure_clear(&message_fetch_task.message, sizeof(message_fetch_task.message));
    if (message_fetch_task.body != NULL) {
        secure_clear(message_fetch_task.body, message_fetch_task.body_length);
        free(message_fetch_task.body);
        message_fetch_task.body = NULL;
    }
    message_fetch_task.body_length = 0;
    message_fetch_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&message_fetch_task.mutex);
}


static int start_attachment_download(MailSession *session, unsigned long uid,
                                     const char *mailbox, const char *directory)
{
    (void)pthread_mutex_lock(&attachment_download_task.mutex);
    if (attachment_download_task.active) {
        (void)pthread_mutex_unlock(&attachment_download_task.mutex);
        return -1;
    }
    mail_session_copy(&attachment_download_task.session, session);
    (void)snprintf(attachment_download_task.mailbox, sizeof(attachment_download_task.mailbox), "%s", mailbox);
    (void)snprintf(attachment_download_task.directory, sizeof(attachment_download_task.directory), "%s", directory);
    attachment_download_task.uid = uid;
    memset(attachment_download_task.filenames, 0, sizeof(attachment_download_task.filenames));
    attachment_download_task.count = 0;
    attachment_download_task.error[0] = '\0';
    attachment_download_task.status = -1;
    attachment_download_task.done = 0;
    atomic_store(&attachment_download_task.cancel_requested, 0);
    attachment_download_task.active = 1;
    int thread_result = mail_task_submit(&attachment_download_task.thread, attachment_download_worker, &attachment_download_task, &attachment_download_task.cancel_requested);
    if (thread_result != 0) {
        attachment_download_task.active = 0;
        secure_clear(attachment_download_task.session.secret, sizeof(attachment_download_task.session.secret));
        (void)pthread_mutex_unlock(&attachment_download_task.mutex);
        return -1;
    }
    (void)pthread_mutex_unlock(&attachment_download_task.mutex);
    return 0;
}

static int poll_attachment_download(void)
{
    (void)pthread_mutex_lock(&attachment_download_task.mutex);
    if (!attachment_download_task.active || !attachment_download_task.done) {
        (void)pthread_mutex_unlock(&attachment_download_task.mutex);
        return 0;
    }
    if (mail_task_join(attachment_download_task.thread) != 0) {
        (void)pthread_mutex_unlock(&attachment_download_task.mutex);
        return 0;
    }
    int status = attachment_download_task.status;
    size_t count = attachment_download_task.count;
    char directory[sizeof(attachment_download_task.directory)];
    char error[sizeof(attachment_download_task.error)];
    (void)snprintf(directory, sizeof(directory), "%s", attachment_download_task.directory);
    (void)snprintf(error, sizeof(error), "%s", attachment_download_task.error);
    attachment_download_task.active = 0;
    attachment_download_task.done = 0;
    secure_clear(attachment_download_task.session.secret, sizeof(attachment_download_task.session.secret));
    secure_clear(attachment_download_task.filenames, sizeof(attachment_download_task.filenames));
    attachment_download_task.count = 0;
    attachment_download_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&attachment_download_task.mutex);
    if (status == 0)
        (void)snprintf(inbox_notice, sizeof(inbox_notice), _("%zu anexo(s) salvo(s) em %.64s"), count, directory);
    else
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%.127s",
            error[0] ? error : _("Não foi possível baixar os anexos."));
    inbox_notice_until = time(NULL) + 8;
    secure_clear(directory, sizeof(directory));
    secure_clear(error, sizeof(error));
    return 1;
}

static void stop_attachment_download(void)
{
    (void)pthread_mutex_lock(&attachment_download_task.mutex);
    int active = attachment_download_task.active;
    if (active) atomic_store(&attachment_download_task.cancel_requested, 1);
    MailTask *thread = attachment_download_task.thread;
    (void)pthread_mutex_unlock(&attachment_download_task.mutex);
    if (active && mail_task_join(thread) != 0) return;
    (void)pthread_mutex_lock(&attachment_download_task.mutex);
    attachment_download_task.active = 0;
    attachment_download_task.done = 0;
    secure_clear(attachment_download_task.session.secret, sizeof(attachment_download_task.session.secret));
    secure_clear(attachment_download_task.filenames, sizeof(attachment_download_task.filenames));
    attachment_download_task.count = 0;
    attachment_download_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&attachment_download_task.mutex);
}


static int start_eml_export(MailSession *session, unsigned long uid,
                            const char *mailbox, const char *directory)
{
    (void)pthread_mutex_lock(&eml_export_task.mutex);
    if (eml_export_task.active) {
        (void)pthread_mutex_unlock(&eml_export_task.mutex);
        return -1;
    }
    mail_session_copy(&eml_export_task.session, session);
    (void)snprintf(eml_export_task.mailbox, sizeof(eml_export_task.mailbox), "%s", mailbox);
    (void)snprintf(eml_export_task.directory, sizeof(eml_export_task.directory), "%s", directory);
    eml_export_task.uid = uid;
    eml_export_task.filename[0] = '\0';
    eml_export_task.error[0] = '\0';
    eml_export_task.status = -1;
    eml_export_task.done = 0;
    atomic_store(&eml_export_task.cancel_requested, 0);
    eml_export_task.active = 1;
    if (mail_task_submit(&eml_export_task.thread, eml_export_worker, &eml_export_task, &eml_export_task.cancel_requested) != 0) {
        eml_export_task.active = 0;
        secure_clear(eml_export_task.session.secret, sizeof(eml_export_task.session.secret));
        (void)pthread_mutex_unlock(&eml_export_task.mutex);
        return -1;
    }
    (void)pthread_mutex_unlock(&eml_export_task.mutex);
    (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Exportando mensagem para EML em segundo plano…"));
    inbox_notice_until = time(NULL) + 30;
    return 0;
}

static void poll_eml_export(void)
{
    (void)pthread_mutex_lock(&eml_export_task.mutex);
    if (!eml_export_task.active || !eml_export_task.done) {
        (void)pthread_mutex_unlock(&eml_export_task.mutex);
        return;
    }
    if (mail_task_join(eml_export_task.thread) != 0) {
        (void)pthread_mutex_unlock(&eml_export_task.mutex);
        return;
    }
    int status = eml_export_task.status;
    char filename[sizeof(eml_export_task.filename)];
    char error[sizeof(eml_export_task.error)];
    char directory[sizeof(eml_export_task.directory)];
    (void)snprintf(filename, sizeof(filename), "%s", eml_export_task.filename);
    (void)snprintf(error, sizeof(error), "%s", eml_export_task.error);
    (void)snprintf(directory, sizeof(directory), "%s", eml_export_task.directory);
    eml_export_task.active = 0;
    eml_export_task.done = 0;
    secure_clear(eml_export_task.session.secret, sizeof(eml_export_task.session.secret));
    eml_export_task.filename[0] = '\0';
    eml_export_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&eml_export_task.mutex);
    if (status == 0)
        (void)snprintf(inbox_notice, sizeof(inbox_notice), _("EML salvo: %.64s/%.48s"),
            directory, filename);
    else
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%.127s",
            error[0] ? error : _("Não foi possível exportar a mensagem EML."));
    inbox_notice_until = time(NULL) + 8;
    secure_clear(filename, sizeof(filename));
    secure_clear(error, sizeof(error));
    secure_clear(directory, sizeof(directory));
}

static void stop_eml_export(void)
{
    (void)pthread_mutex_lock(&eml_export_task.mutex);
    int active = eml_export_task.active;
    if (active) atomic_store(&eml_export_task.cancel_requested, 1);
    MailTask *thread = eml_export_task.thread;
    (void)pthread_mutex_unlock(&eml_export_task.mutex);
    if (active && mail_task_join(thread) != 0) return;
    (void)pthread_mutex_lock(&eml_export_task.mutex);
    eml_export_task.active = 0;
    eml_export_task.done = 0;
    secure_clear(eml_export_task.session.secret, sizeof(eml_export_task.session.secret));
    eml_export_task.filename[0] = '\0';
    eml_export_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&eml_export_task.mutex);
}

static void show_message(sqlite3 *db, MailSession *session, const MailMessage *message)
{
    /* Terminal drag selection works only while mouse reporting is disabled. */
    mmask_t previous_mouse_mask = 0;
    (void)mousemask(0, &previous_mouse_mask);
    MailMessage loaded_message;
    MailMessage fallback_message;
    char *loaded_body = NULL;
    size_t loaded_body_length = 0;
    const char *display_body = message->body;
    int body_fetch_failed = 0;
    int body_loading = 0;
    int fetch_pending = 0;
    int attachment_pending = 0;
    /* The cache has no completeness bit: even a short preview may omit text. */
    if (!session->offline) {
        if (session_refresh_token(db, session) == 0 &&
            start_message_fetch(session, message->uid, inbox_mailbox) == 0) {
            fetch_pending = 1;
            body_loading = 1;
        } else {
            body_fetch_failed = 1;
            if (message_body_needs_refresh(message->body)) {
                fallback_message = *message;
                fallback_message.body[0] = '\0';
                message = &fallback_message;
                display_body = message->body;
            }
        }
    }
    int first_body_row = 7;
    if (body_fetch_failed) first_body_row++;
    size_t body_scroll = 0;
    size_t body_total = draw_message_screen(message, display_body,
        first_body_row, body_fetch_failed, body_loading, attachment_pending,
        body_scroll, session->offline);
    timeout(fetch_pending || attachment_pending ? 250 : -1);
    int key;
    for (;;) {
        key = getch();
        if (attachment_pending && poll_attachment_download()) {
            attachment_pending = 0;
            body_total = draw_message_screen(message, display_body,
                first_body_row, body_fetch_failed, body_loading, attachment_pending,
                body_scroll, session->offline);
            draw_notice(LINES - 2, inbox_notice);
            timeout(fetch_pending ? 250 : -1);
        }
        if (fetch_pending) {
            (void)pthread_mutex_lock(&message_fetch_task.mutex);
            if (message_fetch_task.done && mail_task_join(message_fetch_task.thread) == 0) {
                int fetch_status = message_fetch_task.status;
                if (fetch_status != 0) invalidate_rejected_access(session, message_fetch_task.error);
                MailMessage fetched = message_fetch_task.message;
                loaded_body = message_fetch_task.body;
                loaded_body_length = message_fetch_task.body_length;
                message_fetch_task.body = NULL;
                message_fetch_task.body_length = 0;
                message_fetch_task.active = 0;
                message_fetch_task.done = 0;
                secure_clear(message_fetch_task.session.secret, sizeof(message_fetch_task.session.secret));
                secure_clear(&message_fetch_task.message, sizeof(message_fetch_task.message));
                message_fetch_task.error[0] = '\0';
                (void)pthread_mutex_unlock(&message_fetch_task.mutex);
                fetch_pending = 0;
                body_loading = 0;
                if (fetch_status == 0 && !message_body_needs_refresh(fetched.body)) {
                    loaded_message = fetched;
                    message = &loaded_message;
                    display_body = loaded_body;
                    for (size_t i = 0; i < inbox_message_count; ++i) {
                        if (inbox_messages[i].uid == message->uid) {
                            inbox_messages[i] = loaded_message;
                            if (!inbox_remote_search && inbox_uidvalidity != 0)
                                (void)storage_messages_save_recent_mailbox(db, session->email,
                                    inbox_mailbox, inbox_uidvalidity, inbox_messages, inbox_message_count);
                            break;
                        }
                    }
                } else {
                    body_fetch_failed = 1;
                    if (message_body_needs_refresh(message->body)) {
                        fallback_message = *message;
                        fallback_message.body[0] = '\0';
                        message = &fallback_message;
                        display_body = message->body;
                    }
                    if (loaded_body != NULL) {
                        secure_clear(loaded_body, loaded_body_length);
                        free(loaded_body);
                        loaded_body = NULL;
                    }
                }
                first_body_row = 7;
                if (body_fetch_failed) first_body_row++;
                body_scroll = 0;
                body_total = draw_message_screen(message, display_body,
                    first_body_row, body_fetch_failed, body_loading, attachment_pending,
                    body_scroll, session->offline);
                timeout(attachment_pending ? 250 : -1);
            } else {
                (void)pthread_mutex_unlock(&message_fetch_task.mutex);
            }
        }
        if (key == 27 || key == KEY_BACKSPACE || key == 127 || key == 'q' || key == 'Q') {
            stop_attachment_download();
            stop_message_fetch();
            if (loaded_body != NULL) secure_clear(loaded_body, loaded_body_length);
            free(loaded_body);
            (void)mousemask(previous_mouse_mask, NULL);
            return;
        }
        if ((fetch_pending || attachment_pending) && (key == 'r' || key == 'R' || key == 'f' || key == 'F' ||
                              key == 'a' || key == 'A')) {
            draw_notice(LINES - 2, _("Aguarde a operação atual terminar antes de responder, encaminhar ou baixar anexos."));
            refresh();
            continue;
        }
        int scroll_direction = 0;
        int scroll_to_position = 0;
        size_t scroll_target = 0;
        int page_size = LINES - first_body_row - 3;
        if (page_size < 1) page_size = 1;
        if (key == KEY_UP || key == 'k') scroll_direction = -1;
        else if (key == KEY_DOWN || key == 'j') scroll_direction = 1;
        else if (key == KEY_PPAGE) scroll_direction = -page_size;
        else if (key == KEY_NPAGE) scroll_direction = page_size;
        else if (key == KEY_HOME) body_scroll = 0;
        else if (key == KEY_END) body_scroll = body_total;
        else if (key == KEY_MOUSE) {
            MEVENT event;
            if (getmouse(&event) == OK) {
                if (event.bstate & BUTTON4_PRESSED) scroll_direction = -3;
                else if (event.bstate & BUTTON5_PRESSED) scroll_direction = 3;
                else if ((event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED)) &&
                         event.x == COLS - 2 && event.y >= first_body_row && event.y < LINES - 2) {
                    size_t visible = LINES > first_body_row + 2
                        ? (size_t)(LINES - first_body_row - 2) : 1;
                    size_t maximum = body_total > visible ? body_total - visible : 0;
                    int track = LINES - first_body_row - 2;
                    if (track > 0) {
                        scroll_target = maximum * (size_t)(event.y - first_body_row) / (size_t)track;
                        scroll_to_position = 1;
                    }
                }
            }
        }
        if (scroll_direction != 0 || key == KEY_HOME || key == KEY_END || scroll_to_position) {
            size_t visible = LINES > first_body_row + 2
                ? (size_t)(LINES - first_body_row - 2) : 1;
            size_t maximum = body_total > visible ? body_total - visible : 0;
            if (scroll_to_position) body_scroll = scroll_target;
            else if (scroll_direction < 0) {
                size_t amount = (size_t)(-scroll_direction);
                body_scroll = body_scroll > amount ? body_scroll - amount : 0;
            } else if (scroll_direction > 0) {
                size_t amount = (size_t)scroll_direction;
                body_scroll = body_scroll + amount > maximum ? maximum : body_scroll + amount;
            }
            if (body_scroll > maximum) body_scroll = maximum;
            body_total = draw_message_screen(message, display_body,
                first_body_row, body_fetch_failed, body_loading, attachment_pending,
                body_scroll, session->offline);
            continue;
        }
        if (key == 'r' || key == 'R') {
            if (session->offline) {
                draw_notice(LINES - 2, _("Esta operação exige conexão; o modo offline continua sem rede."));
                refresh();
                continue;
            }
            char recipient[256] = {0}, subject[513] = {0}, body[8193] = {0};
            if (message_reply_address(message->from, recipient, sizeof(recipient)) == 0) {
                (void)snprintf(subject, sizeof(subject), "%s%s",
                    strncasecmp(message->subject, "Re:", 3) == 0 ? "" : "Re: ", message->subject);
                int used = snprintf(body, sizeof(body), _("Em %s, %s escreveu:\n"),
                    message->date, message->from);
                size_t length = used > 0 && (size_t)used < sizeof(body) ? (size_t)used : 0;
                const char *source = display_body;
                while (*source && length + 4 < sizeof(body)) {
                    body[length++] = '>';
                    body[length++] = ' ';
                    while (*source && *source != '\n' && length + 2 < sizeof(body))
                        body[length++] = *source++;
                    body[length++] = '\n';
                    if (*source == '\n') source++;
                }
                body[length] = '\0';
                compose_message(db, &session->account, session->smtp_username,
                    session->secret, session->oauth2, recipient, subject, body,
                    message->message_id);
            }
            if (loaded_body != NULL) secure_clear(loaded_body, loaded_body_length);
            free(loaded_body);
            stop_message_fetch();
            (void)mousemask(previous_mouse_mask, NULL);
            return;
        }
        if (key == 'f' || key == 'F') {
            if (session->offline) {
                draw_notice(LINES - 2, _("Esta operação exige conexão; o modo offline continua sem rede."));
                refresh();
                continue;
            }
            char subject[513] = {0}, body[8193] = {0};
            (void)snprintf(subject, sizeof(subject), "%s%s",
                strncasecmp(message->subject, "Fwd:", 4) == 0 ? "" : "Fwd: ", message->subject);
            (void)snprintf(body, sizeof(body),
                _("---------- Mensagem encaminhada ----------\nDe: %s\nData: %s\nAssunto: %s\n\n%s"),
                message->from, message->date, message->subject, display_body);
            compose_message(db, &session->account, session->smtp_username,
                session->secret, session->oauth2, "", subject, body, NULL);
            if (loaded_body != NULL) secure_clear(loaded_body, loaded_body_length);
            free(loaded_body);
            stop_message_fetch();
            (void)mousemask(previous_mouse_mask, NULL);
            return;
        }
        if (key == 'a' || key == 'A') {
            if (session->offline) {
                draw_notice(LINES - 2, _("Esta operação exige conexão; o modo offline continua sem rede."));
                refresh();
                continue;
            }
            char directory[512] = {0};
            const char *home = getenv("HOME");
            if (home && snprintf(directory, sizeof(directory), "%s/Downloads", home) >= (int)sizeof(directory))
                directory[0] = '\0';
            int selected = prompt_value_at(LINES - 3, 2,
                _("Salvar anexos em (pasta existente)"), NULL, directory[0] ? directory : NULL,
                directory, sizeof(directory));
            if (selected == 0 && session_refresh_token(db, session) == 0 &&
                start_attachment_download(session, message->uid, inbox_mailbox, directory) == 0) {
                attachment_pending = 1;
                (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Baixando anexos em segundo plano…"));
                inbox_notice_until = time(NULL) + 30;
                timeout(250);
                body_total = draw_message_screen(message, display_body,
                    first_body_row, body_fetch_failed, body_loading, attachment_pending,
                    body_scroll, session->offline);
                continue;
            } else {
                draw_notice(LINES - 2, selected == -2 ? _("Download cancelado.") :
                    _("Não foi possível iniciar o download dos anexos."));
            }
            refresh();
            timeout(fetch_pending ? 250 : -1);
        }
    }
}


static int smtp_send_background(sqlite3 *db, Account *account, const char *username,
                                const char *secret, int oauth2,
                                const char *recipient, const char *subject,
                                const char *body, const char *in_reply_to,
                                const char *attachment, const char *schedule_id,
                                char *error,
                                size_t error_size)
{
    (void)pthread_mutex_lock(&smtp_send_task.mutex);
    if (smtp_send_task.active) {
        (void)pthread_mutex_unlock(&smtp_send_task.mutex);
        if (error != NULL && error_size > 0)
            (void)snprintf(error, error_size, "%s", "An SMTP send is already in progress.");
        return -1;
    }
    if (mail_application_sent_mailbox(db, account->email, smtp_send_task.sent_mailbox) != 0) {
        (void)pthread_mutex_unlock(&smtp_send_task.mutex);
        if (error && error_size) (void)snprintf(error, error_size,
            "Could not load Sent copy preference; nothing was sent.");
        return -1;
    }
    memset(&smtp_send_task.session, 0, sizeof(smtp_send_task.session));
    smtp_send_task.session.account = *account;
    (void)snprintf(smtp_send_task.session.email, sizeof(smtp_send_task.session.email), "%s",
        account->email != NULL ? account->email : "");
    (void)snprintf(smtp_send_task.session.imap_host, sizeof(smtp_send_task.session.imap_host), "%s",
        account->imap_host != NULL ? account->imap_host : "");
    (void)snprintf(smtp_send_task.session.smtp_host, sizeof(smtp_send_task.session.smtp_host), "%s",
        account->smtp_host != NULL ? account->smtp_host : "");
    (void)snprintf(smtp_send_task.session.ca_file, sizeof(smtp_send_task.session.ca_file), "%s",
        account->tls_ca_file != NULL ? account->tls_ca_file : "");
    (void)snprintf(smtp_send_task.session.oauth_client_id, sizeof(smtp_send_task.session.oauth_client_id), "%s",
        account->oauth_client_id != NULL ? account->oauth_client_id : "");
    smtp_send_task.session.account.email = smtp_send_task.session.email;
    smtp_send_task.session.account.display_name = smtp_send_task.session.email;
    smtp_send_task.session.account.imap_host = smtp_send_task.session.imap_host;
    smtp_send_task.session.account.smtp_host = smtp_send_task.session.smtp_host;
    smtp_send_task.session.account.tls_ca_file = smtp_send_task.session.ca_file;
    smtp_send_task.session.account.oauth_client_id = smtp_send_task.session.oauth_client_id;
    (void)snprintf(smtp_send_task.session.smtp_username,
        sizeof(smtp_send_task.session.smtp_username), "%s", username);
    (void)snprintf(smtp_send_task.session.secret, sizeof(smtp_send_task.session.secret), "%s", secret);
    smtp_send_task.session.oauth2 = oauth2;
    (void)snprintf(smtp_send_task.recipient, sizeof(smtp_send_task.recipient), "%s", recipient);
    (void)snprintf(smtp_send_task.subject, sizeof(smtp_send_task.subject), "%s", subject);
    (void)snprintf(smtp_send_task.body, sizeof(smtp_send_task.body), "%s", body);
    (void)snprintf(smtp_send_task.in_reply_to, sizeof(smtp_send_task.in_reply_to), "%s",
        in_reply_to != NULL ? in_reply_to : "");
    (void)snprintf(smtp_send_task.attachment, sizeof(smtp_send_task.attachment), "%s",
        attachment != NULL ? attachment : "");
    (void)snprintf(smtp_send_task.schedule_id, sizeof(smtp_send_task.schedule_id), "%s",
        schedule_id != NULL ? schedule_id : "");
    smtp_send_task.error[0] = '\0';
    smtp_send_task.status = -1;
    smtp_send_task.done = 0;
    atomic_store(&smtp_send_task.cancel_requested, 0);
    smtp_send_task.active = 1;
    if (mail_task_submit(&smtp_send_task.thread, smtp_send_worker, &smtp_send_task, &smtp_send_task.cancel_requested) != 0) {
        smtp_send_task.active = 0;
        secure_clear(&smtp_send_task.session, sizeof(smtp_send_task.session));
        secure_clear(smtp_send_task.recipient, sizeof(smtp_send_task.recipient));
        secure_clear(smtp_send_task.subject, sizeof(smtp_send_task.subject));
        secure_clear(smtp_send_task.body, sizeof(smtp_send_task.body));
        (void)pthread_mutex_unlock(&smtp_send_task.mutex);
        if (error != NULL && error_size > 0)
            (void)snprintf(error, error_size, "%s", "Could not start the SMTP worker.");
        return -1;
    }
    (void)pthread_mutex_unlock(&smtp_send_task.mutex);
    return 1;
}

static void finish_smtp_send(sqlite3 *db, int wait_for_completion)
{
    (void)pthread_mutex_lock(&smtp_send_task.mutex);
    int active = smtp_send_task.active;
    int done = smtp_send_task.done;
    MailTask *thread = smtp_send_task.thread;
    if (active && wait_for_completion)
        atomic_store(&smtp_send_task.cancel_requested, 1);
    (void)pthread_mutex_unlock(&smtp_send_task.mutex);
    if (!active || (!wait_for_completion && !done) || mail_task_join(thread) != 0) return;

    int status;
    int scheduled;
    char email[256], recipient[256], subject[513], body[8193];
    char in_reply_to[256], attachment[512], schedule_id[256], error[256];
    (void)pthread_mutex_lock(&smtp_send_task.mutex);
    status = smtp_send_task.status;
    if (status < 0 && smtp_send_task.session.oauth2 && auth_rejected(smtp_send_task.error))
        (void)snprintf(rejected_oauth_account, sizeof(rejected_oauth_account), "%s", smtp_send_task.session.email);
    scheduled = smtp_send_task.schedule_id[0] != '\0';
    (void)snprintf(email, sizeof(email), "%s", smtp_send_task.session.email);
    (void)snprintf(recipient, sizeof(recipient), "%s", smtp_send_task.recipient);
    (void)snprintf(subject, sizeof(subject), "%s", smtp_send_task.subject);
    (void)snprintf(body, sizeof(body), "%s", smtp_send_task.body);
    (void)snprintf(in_reply_to, sizeof(in_reply_to), "%s", smtp_send_task.in_reply_to);
    (void)snprintf(attachment, sizeof(attachment), "%s", smtp_send_task.attachment);
    (void)snprintf(schedule_id, sizeof(schedule_id), "%s", smtp_send_task.schedule_id);
    (void)snprintf(error, sizeof(error), "%s", smtp_send_task.error);
    smtp_send_task.active = 0;
    smtp_send_task.done = 0;
    secure_clear(&smtp_send_task.session, sizeof(smtp_send_task.session));
    secure_clear(smtp_send_task.recipient, sizeof(smtp_send_task.recipient));
    secure_clear(smtp_send_task.subject, sizeof(smtp_send_task.subject));
    secure_clear(smtp_send_task.body, sizeof(smtp_send_task.body));
    secure_clear(smtp_send_task.in_reply_to, sizeof(smtp_send_task.in_reply_to));
    secure_clear(smtp_send_task.attachment, sizeof(smtp_send_task.attachment));
    secure_clear(smtp_send_task.schedule_id, sizeof(smtp_send_task.schedule_id));
    secure_clear(smtp_send_task.error, sizeof(smtp_send_task.error));
    (void)pthread_mutex_unlock(&smtp_send_task.mutex);

    if (status >= 0) {
        (void)storage_contact_save(db, email, recipient);
        if (scheduled) (void)storage_feature_delete(db, email, "schedule", schedule_id);
        else (void)storage_draft_delete(db, email);
        (void)snprintf(inbox_notice, sizeof(inbox_notice), scheduled
            ? _("Mensagem agendada enviada para %.64s.") : _("E-mail enviado para %.64s."), recipient);
    } else {
        if (!scheduled)
            (void)storage_draft_save(db, email, recipient, subject, body,
                in_reply_to, attachment);
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            smtp_error_summary(error));
    }
    if (status == 1) (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
        _("SMTP accepted the message, but the Sent copy was not confirmed. Do not resend."));
    inbox_notice_until = time(NULL) + 8;
    secure_clear(email, sizeof(email));
    secure_clear(recipient, sizeof(recipient));
    secure_clear(subject, sizeof(subject));
    secure_clear(body, sizeof(body));
    secure_clear(in_reply_to, sizeof(in_reply_to));
    secure_clear(attachment, sizeof(attachment));
    secure_clear(schedule_id, sizeof(schedule_id));
    secure_clear(error, sizeof(error));
}

static void poll_smtp_send(sqlite3 *db)
{
    finish_smtp_send(db, 0);
}

static void stop_smtp_send(sqlite3 *db)
{
    finish_smtp_send(db, 1);
}

enum { EDITOR_CANCEL, EDITOR_SEND, EDITOR_SCHEDULE };

static size_t editor_next_offset(const char *body, size_t length, size_t offset)
{
    if (offset >= length) return length;
    size_t next = (size_t)(g_utf8_next_char(body + offset) - body);
    return next <= length ? next : length;
}

static int editor_character_width(const char *body, size_t offset, int column)
{
    if (body[offset] == '\t') return 4 - column % 4;
    gunichar rune = g_utf8_get_char(body + offset);
    int width = wcwidth((wchar_t)rune);
    return width > 0 ? width : 1;
}

static void editor_position(const char *body, size_t length, size_t cursor, int width,
                            size_t *row, int *column)
{
    size_t current_row = 0;
    int current_column = 0;
    for (size_t offset = 0;;) {
        int glyph_width = 0;
        if (offset < length && body[offset] != '\n') {
            glyph_width = editor_character_width(body, offset, current_column);
            if (current_column + glyph_width > width) {
                current_row++;
                current_column = 0;
                glyph_width = editor_character_width(body, offset, current_column);
            }
        }
        if (offset == cursor || offset == length) break;
        if (body[offset] == '\n') {
            current_row++;
            current_column = 0;
        } else current_column += glyph_width;
        offset = editor_next_offset(body, length, offset);
    }
    *row = current_row;
    *column = current_column;
}

static size_t editor_offset_on_row(const char *body, size_t length, int width,
                                   size_t target_row, int target_column)
{
    size_t current_row = 0, best_offset = length;
    int current_column = 0, best_distance = INT_MAX;
    for (size_t offset = 0;;) {
        int glyph_width = 0;
        if (offset < length && body[offset] != '\n') {
            glyph_width = editor_character_width(body, offset, current_column);
            if (current_column + glyph_width > width) {
                current_row++;
                current_column = 0;
                glyph_width = editor_character_width(body, offset, current_column);
            }
        }
        if (current_row == target_row) {
            int distance = abs(current_column - target_column);
            if (distance < best_distance) {
                best_distance = distance;
                best_offset = offset;
            }
        }
        if (current_row > target_row || offset == length) break;
        if (body[offset] == '\n') {
            current_row++;
            current_column = 0;
        } else current_column += glyph_width;
        offset = editor_next_offset(body, length, offset);
    }
    return best_distance == INT_MAX ? length : best_offset;
}

static int editor_insert(char body[8193], size_t *length, size_t *cursor,
                         const char *bytes, size_t count)
{
    if (count > 8192 - *length) return -1;
    memmove(body + *cursor + count, body + *cursor, *length - *cursor + 1);
    memcpy(body + *cursor, bytes, count);
    *length += count;
    *cursor += count;
    return 0;
}

static void editor_delete(char body[8193], size_t *length, size_t *cursor, int backwards)
{
    if (backwards && *cursor == 0) return;
    if (!backwards && *cursor == *length) return;
    size_t start = backwards
        ? (size_t)(g_utf8_find_prev_char(body, body + *cursor) - body) : *cursor;
    size_t end = backwards ? *cursor : editor_next_offset(body, *length, *cursor);
    memmove(body + start, body + end, *length - end + 1);
    *length -= end - start;
    *cursor = start;
}

static void editor_draw(const char *recipient, const char *subject, const char *attachment,
                        const char *body, size_t length, size_t cursor, size_t *scroll,
                        const char *notice)
{
    int width = COLS - 8;
    int visible = LINES - 9;
    size_t cursor_row = 0, row = 0;
    int cursor_column = 0, column = 0;
    editor_position(body, length, cursor, width, &cursor_row, &cursor_column);
    if (cursor_row < *scroll) *scroll = cursor_row;
    if (cursor_row >= *scroll + (size_t)visible)
        *scroll = cursor_row - (size_t)visible + 1;
    erase();
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(0, 0, ' ', COLS);
    draw_clipped(0, 2, _(" MailCLI · Escrever e-mail "), COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_MUTED) | A_BOLD);
    mvaddstr(2, 3, _("Para:"));
    mvaddstr(3, 3, _("Assunto:"));
    mvaddstr(4, 3, _("Anexo:"));
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    draw_clipped(2, 12, recipient, COLS - 16);
    draw_clipped(3, 12, subject, COLS - 16);
    draw_clipped(4, 12, attachment[0] ? attachment : _("nenhum"), COLS - 16);
    attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
    mvhline(5, 2, ACS_HLINE, COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_MUTED));
    draw_clipped(6, 3, notice[0] ? notice :
        _("Editor · Enter nova linha · Shift+Enter/F4 envia · F2 agenda · Esc salva"), COLS - 6);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    for (size_t offset = 0; offset < length;) {
        if (body[offset] == '\n') {
            row++;
            column = 0;
            offset++;
            continue;
        }
        int glyph_width = editor_character_width(body, offset, column);
        if (column + glyph_width > width) {
            row++;
            column = 0;
            glyph_width = editor_character_width(body, offset, column);
        }
        if (row >= *scroll && row < *scroll + (size_t)visible) {
            int screen_row = 7 + (int)(row - *scroll);
            if (body[offset] == '\t') {
                mvhline(screen_row, 3 + column, ' ', glyph_width);
            } else if (g_unichar_isprint(g_utf8_get_char(body + offset))) {
                size_t next = editor_next_offset(body, length, offset);
                mvaddnstr(screen_row, 3 + column, body + offset, (int)(next - offset));
            } else mvaddch(screen_row, 3 + column, ' ');
        }
        column += glyph_width;
        offset = editor_next_offset(body, length, offset);
    }
    attrset(COLOR_PAIR(UI_PAIR_HEADER));
    mvhline(LINES - 1, 0, ' ', COLS);
    draw_clipped(LINES - 1, 2,
        _("Shift+Enter/F4 enviar  ·  Enter nova linha  ·  F2 agendar  ·  Esc salvar"), COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    draw_content_frame(0);
    move(7 + (int)(cursor_row - *scroll), 3 + cursor_column);
    refresh();
}

static int edit_message_body(sqlite3 *db, const char *account_email,
                             const char *recipient, const char *subject,
                             const char *attachment, const char *reply_id,
                             char body[8193])
{
    gchar *valid_body = g_utf8_make_valid(body, -1);
    if (valid_body != NULL) {
        size_t valid_length = strlen(valid_body);
        if (valid_length > 8192) {
            char *limit = g_utf8_find_prev_char(valid_body, valid_body + 8192);
            valid_length = limit != NULL ? (size_t)(limit - valid_body) : 0;
        }
        memcpy(body, valid_body, valid_length);
        body[valid_length] = '\0';
        secure_clear(valid_body, strlen(valid_body));
        g_free(valid_body);
    }
    size_t length = strlen(body), cursor = length, scroll = 0;
    int goal_column = -1, dirty = 0, action = EDITOR_CANCEL;
    const char *notice = "";
    mmask_t previous_mouse_mask = 0;
    (void)mousemask(0, &previous_mouse_mask);
    (void)define_key("\033[13;2u", UI_KEY_SHIFT_ENTER);
    (void)define_key("\033[27u", UI_KEY_KITTY_ESCAPE);
    (void)write(STDOUT_FILENO, "\033[>1u", 5);
    curs_set(1);
    timeout(400);
    for (;;) {
        int width = COLS - 8;
        if (LINES < 14 || COLS < 60) {
            erase();
            mvaddstr(0, 0, _("Aumente o terminal para pelo menos 60x14. Esc salva o rascunho."));
            refresh();
        } else editor_draw(recipient, subject, attachment, body, length, cursor, &scroll, notice);
        wint_t input = 0;
        int type = get_wch(&input);
        if (type == ERR) {
            if (dirty) {
                if (storage_draft_save(db, account_email, recipient, subject, body, reply_id, attachment) == 0)
                    dirty = 0;
                else notice = _("Não foi possível salvar o rascunho; tente novamente.");
            }
            continue;
        }
        if (type == KEY_CODE_YES && input == KEY_RESIZE) continue;
        if ((type == KEY_CODE_YES && input == UI_KEY_KITTY_ESCAPE) ||
            (type == OK && input == 27)) {
            if (storage_draft_save(db, account_email, recipient, subject, body, reply_id, attachment) != 0) {
                notice = _("Não foi possível salvar o rascunho; tente novamente.");
                continue;
            }
            dirty = 0;
            break;
        }
        notice = "";
        if (type == KEY_CODE_YES && (input == UI_KEY_SHIFT_ENTER || input == KEY_F(4))) {
            action = EDITOR_SEND;
            break;
        }
        if (type == KEY_CODE_YES && input == KEY_F(2)) {
            action = EDITOR_SCHEDULE;
            break;
        }
        if (LINES < 14 || COLS < 60) continue;
        if (type == KEY_CODE_YES && (input == KEY_UP || input == KEY_DOWN)) {
            size_t row;
            int column;
            editor_position(body, length, cursor, width, &row, &column);
            if (goal_column < 0) goal_column = column;
            if (input == KEY_UP && row > 0)
                cursor = editor_offset_on_row(body, length, width, row - 1, goal_column);
            else if (input == KEY_DOWN)
                cursor = editor_offset_on_row(body, length, width, row + 1, goal_column);
            continue;
        }
        goal_column = -1;
        if (type == KEY_CODE_YES && input == KEY_LEFT) {
            if (cursor > 0) cursor = (size_t)(g_utf8_find_prev_char(body, body + cursor) - body);
        } else if (type == KEY_CODE_YES && input == KEY_RIGHT) {
            cursor = editor_next_offset(body, length, cursor);
        } else if (type == KEY_CODE_YES && input == KEY_HOME) {
            while (cursor > 0 && body[cursor - 1] != '\n') cursor--;
        } else if (type == KEY_CODE_YES && input == KEY_END) {
            while (cursor < length && body[cursor] != '\n') cursor = editor_next_offset(body, length, cursor);
        } else if ((type == KEY_CODE_YES && (input == KEY_BACKSPACE || input == KEY_DC)) ||
                   (type == OK && (input == 127 || input == 8))) {
            editor_delete(body, &length, &cursor, type == OK || input == KEY_BACKSPACE);
            dirty = 1;
        } else if ((type == KEY_CODE_YES && input == KEY_ENTER) ||
                   (type == OK && (input == '\n' || input == '\r'))) {
            if (editor_insert(body, &length, &cursor, "\n", 1) == 0) dirty = 1;
            else notice = _("Corpo limitado a 8 KiB.");
        } else if (type == OK && (input == '\t' || iswprint(input))) {
            char bytes[MB_LEN_MAX];
            mbstate_t state = {0};
            size_t count = wcrtomb(bytes, (wchar_t)input, &state);
            if (count != (size_t)-1 && editor_insert(body, &length, &cursor, bytes, count) == 0)
                dirty = 1;
            else notice = _("Corpo limitado a 8 KiB.");
        }
    }
    (void)write(STDOUT_FILENO, "\033[<u", 4);
    (void)mousemask(previous_mouse_mask, NULL);
    timeout(-1);
    curs_set(0);
    if (dirty)
        (void)storage_draft_save(db, account_email, recipient, subject, body, reply_id, attachment);
    return action;
}

static void compose_message(sqlite3 *db, Account *account, const char *username,
                            const char *secret, int oauth2, const char *initial_recipient,
                            const char *initial_subject, const char *initial_body,
                            const char *in_reply_to)
{
    char recipient[256] = {0}, subject[513] = {0};
    char attachment_path[512] = {0}, saved_attachment_path[512] = {0};
    char body[8193] = {0}, error[256] = {0};
    char reply_id[256] = {0};
    char saved_recipient[256] = {0}, saved_subject[513] = {0};
    char saved_body[8193] = {0}, saved_reply_id[256] = {0};
    timeout(-1);
    size_t body_length = 0;
    size_t recent_contact_count = 0;
    char recent_contacts[5][256] = {{0}};
    (void)storage_contacts_recent(db, account->email, recent_contacts,
                                  5, &recent_contact_count);
    if (initial_recipient) (void)snprintf(recipient, sizeof(recipient), "%s", initial_recipient);
    if (initial_subject) (void)snprintf(subject, sizeof(subject), "%s", initial_subject);
    if (initial_body) (void)snprintf(body, sizeof(body), "%s", initial_body);
    if (in_reply_to) (void)snprintf(reply_id, sizeof(reply_id), "%s", in_reply_to);
    erase();
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(0, 0, ' ', COLS);
    mvprintw(0, 2, _(" MailCLI · Escrever e-mail "));
    attrset(COLOR_PAIR(UI_PAIR_MUTED));
    if (recent_contact_count > 0)
        draw_clipped(2, 2, _("Destinatários recentes disponíveis com Tab no campo Para."), COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(LINES - 2, 0, ' ', COLS);
    attrset(COLOR_PAIR(UI_PAIR_HEADER));
    mvaddstr(LINES - 2, 2, _("Esc salva o rascunho e volta à caixa de entrada."));
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    if (LINES < 14 || COLS < 60) {
        mvprintw(5, 2, _("Aumente o terminal para pelo menos 60x14."));
        mvprintw(LINES - 1, 2, _("Pressione qualquer tecla para voltar."));
        refresh(); (void)getch(); return;
    }
    int draft_found = storage_draft_load(db, account->email,
        saved_recipient, sizeof(saved_recipient), saved_subject, sizeof(saved_subject),
        saved_body, sizeof(saved_body), saved_reply_id, sizeof(saved_reply_id),
        saved_attachment_path, sizeof(saved_attachment_path)) == 0;
    if (draft_found && (saved_recipient[0] || saved_subject[0] || saved_body[0] || saved_attachment_path[0])) {
        mvaddstr(3, 2, _("Rascunho salvo encontrado."));
        mvaddstr(4, 2, _("Enter recupera · D descarta · Esc volta"));
        refresh();
        int key = getch();
        if (key == 27) return;
        if (key == 'd' || key == 'D') {
            (void)storage_draft_delete(db, account->email);
        } else {
            (void)snprintf(recipient, sizeof(recipient), "%s", saved_recipient);
            (void)snprintf(subject, sizeof(subject), "%s", saved_subject);
            (void)snprintf(body, sizeof(body), "%s", saved_body);
            (void)snprintf(reply_id, sizeof(reply_id), "%s", saved_reply_id);
            (void)snprintf(attachment_path, sizeof(attachment_path), "%s", saved_attachment_path);
        }
    }
    prompt_contact_count = recent_contact_count;
    prompt_contact_next = 0;
    memcpy(prompt_contact_choices, recent_contacts, sizeof(prompt_contact_choices));
    int recipient_result = prompt_value_at(3, 2,
        recent_contact_count ? _("Para (Tab completa contato)") : _("Para (um endereço)"), NULL,
        recipient[0] ? recipient : NULL, recipient, sizeof(recipient));
    prompt_contact_count = 0;
    secure_clear(prompt_contact_choices, sizeof(prompt_contact_choices));
    if (recipient_result == -2) {
        if (recipient[0] || subject[0] || body[0])
            (void)storage_draft_save(db, account->email, recipient, subject, body, reply_id, attachment_path);
        secure_clear(body, sizeof(body));
        return;
    }
    int subject_result = recipient_result == 0
        ? prompt_value_at(4, 2, _("Assunto"), NULL, subject[0] ? subject : NULL,
                          subject, sizeof(subject)) : 1;
    if (subject_result == -2) {
        (void)storage_draft_save(db, account->email, recipient, subject, body, reply_id, attachment_path);
        secure_clear(recipient, sizeof(recipient));
        secure_clear(body, sizeof(body));
        return;
    }
    if (recipient_result != 0 || subject_result != 0) {
        if (recipient[0] || subject[0] || body[0])
            (void)storage_draft_save(db, account->email, recipient, subject, body, reply_id, attachment_path);
        mvprintw(6, 2, _("Composição cancelada."));
        mvprintw(LINES - 1, 2, _("Pressione qualquer tecla para voltar."));
        refresh(); (void)getch(); return;
    }
    int attachment_result = prompt_value_at(5, 2, _("Anexo (caminho do arquivo; Enter ignora)"), NULL,
        attachment_path[0] ? attachment_path : NULL, attachment_path, sizeof(attachment_path));
    if (attachment_result == -2) {
        (void)storage_draft_save(db, account->email, recipient, subject, body, reply_id, attachment_path);
        secure_clear(recipient, sizeof(recipient));
        secure_clear(subject, sizeof(subject));
        secure_clear(body, sizeof(body));
        secure_clear(attachment_path, sizeof(attachment_path));
        return;
    }
    if (attachment_result == 1) attachment_path[0] = '\0';
    (void)storage_draft_save(db, account->email, recipient, subject, body, reply_id, attachment_path);
    int editor_action = edit_message_body(db, account->email, recipient, subject,
        attachment_path, reply_id, body);
    if (editor_action == EDITOR_CANCEL) {
        secure_clear(body, sizeof(body));
        secure_clear(recipient, sizeof(recipient));
        secure_clear(subject, sizeof(subject));
        return;
    }
    body_length = strlen(body);
    char signature[2048] = {0}, empty2[2], empty3[2], empty4[2];
    if (storage_feature_load(db, account->email, "signature", "default", signature, sizeof(signature),
            empty2, sizeof(empty2), empty3, sizeof(empty3), empty4, sizeof(empty4)) == 0 && signature[0]) {
        int added = snprintf(body + body_length, sizeof(body) - body_length,
            "%s-- \n%s", body_length ? "\n\n" : "", signature);
        if (added < 0 || (size_t)added >= sizeof(body) - body_length) {
            draw_notice(LINES - 2, _("A assinatura excede o limite do corpo da mensagem."));
            refresh(); (void)getch();
            secure_clear(signature, sizeof(signature)); secure_clear(body, sizeof(body));
            secure_clear(recipient, sizeof(recipient));
            secure_clear(subject, sizeof(subject)); secure_clear(attachment_path, sizeof(attachment_path));
            return;
        }
        body_length += (size_t)added;
    }
    secure_clear(signature, sizeof(signature));
    if (body_length == 0 && attachment_path[0] == '\0') {
        mvprintw(LINES - 2, 2, _("Mensagem vazia; envio cancelado."));
    } else {
        if (editor_action == EDITOR_SCHEDULE) {
            char send_at[32] = {0};
            if (ui_prompt(_("Schedule date and time (YYYY-MM-DD HH:MM)"), send_at, sizeof(send_at)) == 0) {
                time_t when = parse_ui_datetime(send_at);
                if (when > time(NULL)) {
                    char id[96];
                    static unsigned long schedule_sequence;
                    (void)snprintf(id, sizeof(id), "%lld-%ld-%lu", (long long)when,
                        (long)getpid(), ++schedule_sequence);
                    if (storage_feature_save(db, account->email, "schedule", id,
                            recipient, subject, body, attachment_path) == 0) {
                        (void)storage_draft_delete(db, account->email);
                        draw_notice(LINES - 2, _("Message scheduled."));
                    } else {
                        (void)storage_draft_save(db, account->email, recipient, subject, body,
                            reply_id, attachment_path);
                        draw_notice(LINES - 2, _("Could not schedule the message; draft kept."));
                    }
                } else {
                    (void)storage_draft_save(db, account->email, recipient, subject, body, reply_id, attachment_path);
                    draw_notice(LINES - 2, _("Enter a valid future date and time; draft kept."));
                }
            } else {
                (void)storage_draft_save(db, account->email, recipient, subject, body, reply_id, attachment_path);
                draw_notice(LINES - 2, _("Schedule cancelled; draft kept."));
            }
        } else if (editor_action == EDITOR_SEND) {
            int send_result = smtp_send_background(db, account, username, secret, oauth2,
                recipient, subject, body, reply_id, attachment_path, NULL,
                error, sizeof(error));
            if (send_result > 0) {
                (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
                    _("Enviando mensagem em segundo plano; você pode continuar usando a caixa."));
                inbox_notice_until = time(NULL) + 30;
                secure_clear(body, sizeof(body));
                secure_clear(recipient, sizeof(recipient)); secure_clear(subject, sizeof(subject));
                secure_clear(attachment_path, sizeof(attachment_path));
                timeout(1000);
                return;
            } else {
                (void)storage_draft_save(db, account->email, recipient, subject, body, reply_id, attachment_path);
                draw_notice(LINES - 2, smtp_error_summary(error));
            }
        } else {
            (void)storage_draft_save(db, account->email, recipient, subject, body, reply_id, attachment_path);
            draw_notice(LINES - 2, _("Envio cancelado; rascunho mantido."));
            mvprintw(LINES - 1, 1, _("Pressione qualquer tecla para voltar."));
            refresh(); (void)getch();
            secure_clear(body, sizeof(body));
            secure_clear(recipient, sizeof(recipient)); secure_clear(subject, sizeof(subject));
            secure_clear(attachment_path, sizeof(attachment_path));
            timeout(1000);
            return;
        }
    }
    mvprintw(LINES - 1, 1, _("Pressione qualquer tecla para voltar."));
    refresh(); (void)getch();
    volatile char *wipe = body;
    size_t wipe_length = sizeof(body);
    while (wipe_length--) *wipe++ = '\0';
    secure_clear(recipient, sizeof(recipient));
    secure_clear(subject, sizeof(subject));
    secure_clear(attachment_path, sizeof(attachment_path));
    timeout(1000);
}

static int prompt_value_at(int row, int column, const char *label, const char *suggestion,
                           const char *initial, char *value, size_t capacity)
{
    char entered[256] = {0};
    size_t used = initial ? strlen(initial) : 0;
    size_t input_limit;
    if (capacity < 2 || capacity > (size_t)INT_MAX) return -1;
    timeout(-1);
    move(row, column);
    clrtoeol();
    attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
    if (suggestion != NULL && suggestion[0] != '\0') printw(_("%s [%s] (tecla Enter aceita): "), _(label), suggestion);
    else printw(_("%s: "), _(label));
    int input_column = getcurx(stdscr);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    input_limit = capacity < sizeof(entered) ? capacity : sizeof(entered);
    if (used >= input_limit) used = input_limit - 1;
    if (used > 0) memcpy(entered, initial, used);
    entered[used] = '\0';
    noecho();
    curs_set(1);
    draw_clipped(row, input_column, entered, COLS - input_column - 1);
    refresh();
    for (;;) {
        wint_t input = 0;
        int input_type = get_wch(&input);
        if (input_type == ERR) { curs_set(0); return -1; }
        if (input_type == OK && input == 27) {
            curs_set(0);
            (void)snprintf(value, capacity, "%s", entered);
            return -2;
        }
        if ((input_type == KEY_CODE_YES && input == KEY_ENTER) ||
            (input_type == OK && (input == '\n' || input == '\r'))) break;
        if ((input_type == KEY_CODE_YES && input == KEY_BACKSPACE) ||
            (input_type == OK && (input == 127 || input == 8))) {
            if (used > 0) {
                do { used--; } while (used > 0 && ((unsigned char)entered[used] & 0xc0U) == 0x80U);
                entered[used] = '\0';
            }
        } else if (input_type == OK && input == '\t' && prompt_contact_count > 0) {
            const char *choice = prompt_contact_choices[prompt_contact_next % prompt_contact_count];
            size_t choice_length = strlen(choice);
            if (choice_length < input_limit && choice_length < sizeof(entered)) {
                memcpy(entered, choice, choice_length + 1);
                used = choice_length;
                prompt_contact_next++;
            } else beep();
        } else if (input_type == OK && iswprint((wint_t)input)) {
            char encoded[MB_LEN_MAX];
            mbstate_t state = {0};
            size_t bytes = wcrtomb(encoded, (wchar_t)input, &state);
            if (bytes != (size_t)-1 && used + bytes < input_limit && used + bytes < sizeof(entered)) {
                memcpy(entered + used, encoded, bytes);
                used += bytes;
                entered[used] = '\0';
            } else beep();
        }
        move(row, input_column);
        clrtoeol();
        draw_clipped(row, input_column, entered, COLS - input_column - 1);
        int columns = 0;
        mbstate_t display_state = {0};
        for (size_t offset = 0; offset < used;) {
            wchar_t character;
            size_t bytes = mbrtowc(&character, entered + offset, used - offset, &display_state);
            if (bytes == (size_t)-1 || bytes == (size_t)-2 || bytes == 0) {
                memset(&display_state, 0, sizeof(display_state));
                bytes = 1;
                columns++;
            } else {
                int width = wcwidth(character);
                columns += width > 0 ? width : 1;
            }
            offset += bytes;
        }
        int cursor_column = input_column + columns;
        if (cursor_column >= COLS) cursor_column = COLS - 1;
        move(row, cursor_column);
        refresh();
    }
    curs_set(0);
    if (entered[0] == '\0') {
        if (suggestion == NULL || suggestion[0] == '\0') return 1;
        (void)snprintf(value, capacity, "%s", suggestion);
    } else {
        if (strlen(entered) >= capacity) return -1;
        (void)strcpy(value, entered);
    }
    return 0;
}

static int prompt_value(int row, const char *label, const char *suggestion,
                        char *value, size_t capacity)
{
    return prompt_value_at(row, 2, label, suggestion, NULL, value, capacity);
}

static int parse_port(const char *text, int *port)
{
    char *end = NULL;
    long value;
    if (text == NULL || *text == '\0') return -1;
    value = strtol(text, &end, 10);
    if (end == text || *end != '\0' || value < 1 || value > 65535) return -1;
    *port = (int)value;
    return 0;
}

static int prompt_security(int row, const char *label, MailSecurity default_security, MailSecurity *security)
{
    char value[4] = {0};
    const char *suggestion = default_security == MAIL_SECURITY_IMPLICIT_TLS ? "1" : "2";
    int result = prompt_value(row, label, suggestion, value, sizeof(value));
    if (result != 0) return result;
    if (strcmp(value, "1") == 0) *security = MAIL_SECURITY_IMPLICIT_TLS;
    else if (strcmp(value, "2") == 0) *security = MAIL_SECURITY_STARTTLS;
    else return -1;
    return 0;
}

static void account_form(sqlite3 *db, int *account_count)
{
    char email[256] = {0};
    char imap_host[256] = {0};
    char imap_port_text[8] = {0};
    char imap_port_default[16] = {0};
    char smtp_host[256] = {0};
    char smtp_port_text[8] = {0};
    char smtp_port_default[16] = {0};
    char tls_ca_file[512] = {0};
    MailSecurity imap_security;
    MailSecurity smtp_security;
    int imap_port;
    int smtp_port;
    int result;
    Account account;
    ProviderProfile profile;
    int detected;

    erase();
    attron(A_BOLD);
    mvprintw(1, 2, _("Cadastrar conta de e-mail"));
    attroff(A_BOLD);
    draw_clipped(3, 2, _("Digite o e-mail; mailcli tentará reconhecer o provedor."), COLS - 4);
    if (LINES < 17 || COLS < 60) {
        mvprintw(5, 2, _("Aumente o terminal para pelo menos 60x17 e tente novamente."));
        mvprintw(LINES - 1, 2, _("Pressione qualquer tecla para voltar."));
        refresh();
        (void)getch();
        return;
    }
    if (prompt_value(5, _("E-mail"), NULL, email, sizeof(email)) != 0) {
        mvprintw(11, 2, _("Cadastro cancelado."));
    } else if (!provider_valid_email(email)) {
        mvprintw(11, 2, _("Endereço de e-mail inválido."));
    } else {
        for (size_t i = 0; i < registered_account_count; ++i) {
            if (strcasecmp(email, registered_accounts[i]) == 0) {
                mvprintw(11, 2, _("Esta conta já está cadastrada. Selecione-a na tela inicial."));
                mvprintw(15, 2, _("Pressione qualquer tecla para voltar."));
                refresh();
                (void)getch();
                return;
            }
        }
        detected = provider_detect(email, &profile);
        if (detected < 0) {
            mvprintw(11, 2, _("Endereço de e-mail inválido."));
            mvprintw(15, 2, _("Pressione qualquer tecla para voltar."));
            refresh();
            (void)getch();
            return;
        }
        mvprintw(3, 2, _("Provedor: %s"), profile.name);
        if (detected == 0 && profile.provider == MAIL_PROVIDER_PROTON_UNSUPPORTED) {
            draw_clipped(5, 2, _(profile.login_note), COLS - 4);
            mvprintw(7, 2, _("mailcli não configura a ponte Proton nem acesso OAuth por IMAP."));
            mvprintw(9, 2, _("Pressione qualquer tecla para voltar."));
            refresh();
            (void)getch();
            return;
        }
        if (detected > 0) {
            draw_clipped(4, 2, _(profile.login_note), COLS - 4);
        } else {
            draw_clipped(4, 2, _("Servidores não reconhecidos; informe os dados do provedor."), COLS - 4);
        }
        if (profile.imap_port > 0) (void)snprintf(imap_port_default, sizeof(imap_port_default), "%d", profile.imap_port);
        if (profile.smtp_port > 0) (void)snprintf(smtp_port_default, sizeof(smtp_port_default), "%d", profile.smtp_port);
        imap_security = profile.imap_security == MAIL_SECURITY_IMPLICIT_TLS ? MAIL_SECURITY_IMPLICIT_TLS : MAIL_SECURITY_STARTTLS;
        smtp_security = profile.smtp_security == MAIL_SECURITY_IMPLICIT_TLS ? MAIL_SECURITY_IMPLICIT_TLS : MAIL_SECURITY_STARTTLS;
        if (prompt_value(6, _("Servidor IMAP"), profile.imap_host, imap_host, sizeof(imap_host)) != 0 ||
            prompt_value(7, _("Porta IMAP"), imap_port_default[0] != '\0' ? imap_port_default : NULL, imap_port_text, sizeof(imap_port_text)) != 0 ||
            prompt_value(8, _("Servidor SMTP"), profile.smtp_host, smtp_host, sizeof(smtp_host)) != 0 ||
            prompt_value(9, _("Porta SMTP"), smtp_port_default[0] != '\0' ? smtp_port_default : NULL, smtp_port_text, sizeof(smtp_port_text)) != 0 ||
            prompt_security(10, _("IMAP TLS (1 implícito, 2 STARTTLS)"), imap_security, &imap_security) != 0 ||
            prompt_security(11, _("SMTP TLS (1 implícito, 2 STARTTLS)"), smtp_security, &smtp_security) != 0) {
            mvprintw(11, 2, _("Cadastro cancelado."));
        } else if (parse_port(imap_port_text, &imap_port) != 0 || parse_port(smtp_port_text, &smtp_port) != 0) {
        mvprintw(11, 2, _("Dados inválidos. Confira o endereço e as portas (1 a 65535)."));
        } else {
            account.email = email;
            account.display_name = email;
            account.imap_host = imap_host;
            account.imap_port = imap_port;
            account.smtp_host = smtp_host;
            account.smtp_port = smtp_port;
            account.provider = profile.provider;
            account.imap_security = imap_security;
            account.smtp_security = smtp_security;
            account.tls_ca_file = tls_ca_file;
            account.oauth_client_id = "";
            result = storage_account_add(db, &account);
            if (result == 0) {
                (*account_count)++;
                draw_clipped(13, 2, _("Conta cadastrada sem senha. No primeiro acesso, use a credencial do provedor ou OAuth."), COLS - 4);
            } else {
                mvprintw(13, 2, _("Não foi possível cadastrar. Talvez este e-mail já esteja registrado."));
            }
        }
    }
    mvprintw(15, 2, _("Pressione qualquer tecla para voltar."));
    refresh();
    (void)getch();
}

static int refresh_account_list(sqlite3 *db)
{
    if (storage_accounts_load(db, registered_accounts, MAILCLI_ACCOUNT_LIMIT,
                              &registered_account_count) != 0) return -1;
    for (size_t i = 0; i < registered_account_count; ++i) registered_account_state[i] = -1;
    if (account_selected >= registered_account_count)
        account_selected = registered_account_count ? registered_account_count - 1 : 0;
    if (account_scroll > account_selected) account_scroll = account_selected;
    return 0;
}

static void draw_login_screen(int rows, int cols)
{
    erase();
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(0, 0, ' ', cols);
    mvaddstr(0, 2, " MailCLI ");
    attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
    mvaddstr(2, 2, _("Entrar no correio"));
    attrset(COLOR_PAIR(UI_PAIR_MUTED));
    draw_clipped(3, 2, _("A conta não cria uma senha local. No primeiro acesso, informe a credencial do provedor."), cols - 4);
    if (rows < 12 || cols < 50) {
        draw_clipped(rows / 2, 2, _("Aumente o terminal para pelo menos 50 por 12."), cols - 4);
        mvprintw(rows - 1, 1, _("%c sair"), tui_keys[0]);
        draw_content_frame(0);
        if (cols >= 20) {
            attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
            mvaddstr(1, 2, _(" CONTAS "));
            attrset(COLOR_PAIR(UI_PAIR_BASE));
        }
        refresh();
        return;
    }
    attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
    mvhline(4, 1, ACS_HLINE, cols - 2);
    attrset(COLOR_PAIR(UI_PAIR_MUTED) | A_BOLD);
    mvaddstr(5, 2, _("CONTAS CADASTRADAS"));
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    if (registered_account_count == 0) {
        mvprintw(7, 2, _("Nenhuma conta cadastrada. Pressione %c para adicionar uma."), tui_keys[1]);
    } else {
        size_t visible = rows > 10 ? (size_t)(rows - 10) : 1;
        if (account_selected < account_scroll) account_scroll = account_selected;
        if (account_selected >= account_scroll + visible) account_scroll = account_selected - visible + 1;
        size_t displayed = registered_account_count - account_scroll;
        if (displayed > visible) displayed = visible;
        for (size_t offset = 0; offset < displayed; ++offset) {
            size_t index = account_scroll + offset;
            int row = 6 + (int)offset;
            char saved_password[4096] = {0};
            if (registered_account_state[index] < 0) {
                if (oauth_has_refresh_token(registered_accounts[index]))
                    registered_account_state[index] = 2;
                else if (oauth_password_load(registered_accounts[index], saved_password,
                                             sizeof(saved_password)) == 0)
                    registered_account_state[index] = 1;
                else registered_account_state[index] = 0;
                secure_clear(saved_password, sizeof(saved_password));
            }
            attrset(index == account_selected ? COLOR_PAIR(UI_PAIR_SELECTED) | A_BOLD
                : COLOR_PAIR(UI_PAIR_BASE));
            if (index == account_selected) mvhline(row, 1, ' ', cols - 2);
            mvaddch(row, 2, index == account_selected ? '>' : ' ');
            int state_width = cols >= 72 ? 20 : 0;
            draw_clipped(row, 5, registered_accounts[index], cols - 8 - state_width);
            if (state_width > 0 && registered_account_state[index] > 0)
                mvaddstr(row, cols - state_width - 2,
                    registered_account_state[index] == 2 ? _("OAuth pronto") : _("Senha protegida"));
            attrset(index == account_selected ? COLOR_PAIR(UI_PAIR_SELECTED) | A_BOLD
                : COLOR_PAIR(UI_PAIR_BASE));
        }
    }
    attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
    mvhline(rows - 2, 0, ACS_HLINE, cols);
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    if (cols >= 72)
        mvprintw(rows - 1, 1, _("↑/↓ escolher  Enter online  O offline  %c cadastrar conta  %c sair"),
            tui_keys[1], tui_keys[0]);
    else
        mvprintw(rows - 1, 1, _("↑↓ escolher  Enter online  O offline  %c conta  %c sair"),
            tui_keys[1], tui_keys[0]);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    draw_content_frame(0);
    attrset(COLOR_PAIR(UI_PAIR_ACCENT) | A_BOLD);
    mvaddstr(1, 2, _(" CONTAS "));
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    refresh();
}

static int prompt_secret(int row, const char *label, char *secret, size_t capacity)
{
    if (capacity < 2 || capacity > (size_t)INT_MAX) return -1;
    move(row, 0); clrtoeol();
    draw_clipped(row, 2, label, COLS - 4);
    refresh(); noecho(); curs_set(1); timeout(-1);
    size_t used = 0;
    secret[0] = '\0';
    for (;;) {
        wint_t input = 0;
        int input_type = get_wch(&input);
        if (input_type == ERR) {
            secure_clear(secret, capacity);
            curs_set(0); timeout(1000);
            return -1;
        }
        if (input_type == OK && input == 27) {
            secure_clear(secret, capacity);
            curs_set(0); timeout(1000);
            return -1;
        }
        if ((input_type == KEY_CODE_YES && input == KEY_ENTER) ||
            (input_type == OK && (input == '\n' || input == '\r'))) break;
        if ((input_type == KEY_CODE_YES && input == KEY_BACKSPACE) ||
            (input_type == OK && (input == 127 || input == 8))) {
            if (used > 0) {
                do { used--; } while (used > 0 && ((unsigned char)secret[used] & 0xc0U) == 0x80U);
                secret[used] = '\0';
            }
            continue;
        }
        if (input_type == OK && iswprint((wint_t)input)) {
            char encoded[MB_LEN_MAX];
            mbstate_t state = {0};
            size_t bytes = wcrtomb(encoded, (wchar_t)input, &state);
            if (bytes != (size_t)-1 && used + bytes < capacity) {
                memcpy(secret + used, encoded, bytes);
                used += bytes;
                secret[used] = '\0';
            } else beep();
        }
    }
    curs_set(0); timeout(1000);
    return used == 0 ? 1 : 0;
}

/* Modal event loop: authorization network calls stay in the worker; drawing, keyboard,
 * resize and the Yandex code prompt stay on this thread. */
static int run_auth_dialog(MailSession *session, const char *secret, int oauth,
                           int refresh_only, char *access, size_t capacity,
                           char *error, size_t error_size)
{
    AuthTask *task = auth_task_start(&session->account, session->imap_username,
        secret, oauth, refresh_only);
    if (!task) {
        (void)snprintf(error, error_size, "Não foi possível iniciar a autenticação.");
        return -1;
    }
    int cancelled = 0;
    timeout(100);
    for (;;) {
        char notice[1024];
        int needs_code = 0;
        if (auth_task_poll(task, notice, sizeof(notice), &needs_code)) break;
        erase();
        int rows, cols;
        getmaxyx(stdscr, rows, cols);
        if (rows > 2 && cols > 4) {
            mvaddnstr(1, 2, cancelled ? _("Cancelando autenticação…")
                : _("Autenticando… Esc cancela"), cols - 4);
            size_t offset = 0, length = strlen(notice);
            for (int row = 3; row < rows - 2 && offset < length; ++row) {
                size_t chunk = length - offset;
                if (chunk > (size_t)(cols - 4)) chunk = (size_t)(cols - 4);
                mvaddnstr(row, 2, notice + offset, (int)chunk);
                offset += chunk;
            }
        }
        refresh();
        if (needs_code && !cancelled) {
            char code[1024] = {0};
            if (prompt_secret(rows > 4 ? rows - 2 : 0, _("Código de confirmação: "), code, sizeof(code)) == 0)
                auth_task_code(task, code);
            else { cancelled = 1; auth_task_cancel(task); }
            secure_clear(code, sizeof(code));
            timeout(100);
        }
        int key = getch();
        if ((key == 27 || key == 'q') && !cancelled) {
            cancelled = 1;
            auth_task_cancel(task);
        }
        if (key == KEY_RESIZE) clear();
    }
    AuthResult result = {.status = -1};
    int joined = auth_task_finish(task, &result);
    timeout(1000);
    clear();
    (void)snprintf(error, error_size, "%s", result.error);
    if (joined == 0 && result.status == 0 && strlen(result.secret) < capacity) {
        (void)snprintf(access, capacity, "%s", result.secret);
        if (oauth) {
            session->oauth_access_valid_until = result.valid_until;
            if (strcmp(session->email, rejected_oauth_account) == 0)
                rejected_oauth_account[0] = '\0';
        }
    } else result.status = -1;
    int status = cancelled ? -2 : result.status;
    secure_clear(&result, sizeof(result));
    return status;
}

static int authenticate_imap(MailSession *session, const char *secret)
{
    char error[256] = {0}, authenticated[4096] = {0};
    int result = run_auth_dialog(session, secret, 0, 0, authenticated,
        sizeof(authenticated), error, sizeof(error));
    secure_clear(authenticated, sizeof(authenticated));
    return result;
}

static void clear_session(MailSession *session)
{
    secure_clear(session->secret, sizeof(session->secret));
    memset(session, 0, sizeof(*session));
}

static int session_refresh_token(sqlite3 *db, MailSession *session)
{
    char error[256] = {0};
    if (session->offline) {
        draw_notice(10, _("Esta operação exige conexão; o modo offline continua sem rede."));
        return -1;
    }
    if (!session->oauth2) return 0;
    /* O token emitido durante a entrada já serve para a primeira sincronização.
       Renovar logo em seguida podia invalidar o acesso antes de listar a caixa. */
    if (strcmp(session->email, rejected_oauth_account) == 0) {
        session->oauth_access_valid_until = 0;
        rejected_oauth_account[0] = '\0';
    }
    if (session->oauth_access_valid_until > time(NULL)) return 0;
    (void)db;
    if (run_auth_dialog(session, "", 1, 1, session->secret,
                        sizeof(session->secret), error, sizeof(error)) != 0) {
        draw_notice(10, _("A autorização expirou. Entre novamente para renovar o acesso."));
        return -1;
    }
    return 0;
}

static int oauth_secret_may_be_required(const char *error)
{
    return error != NULL && strstr(error, "invalid_client") != NULL;
}

static const char *oauth_failure_message(MailProvider provider, const char *error)
{
    if (provider == MAIL_PROVIDER_OUTLOOK && error != NULL &&
        (strstr(error, "invalid_client") != NULL || strstr(error, "unauthorized_client") != NULL))
        return _("Microsoft recusou o aplicativo. Confira o identificador, habilite o fluxo de cliente público e permita contas pessoais.");
    if (error != NULL && strstr(error, "redirect_uri_mismatch") != NULL)
        return _("O endereço de retorno não confere. Registre um aplicativo OAuth para computador no Google.");
    if (error != NULL && (strstr(error, "invalid_scope") != NULL ||
                          strstr(error, "insufficient_scope") != NULL))
        return _("Faltam permissões de correio no aplicativo OAuth. Confira os acessos IMAP e SMTP.");
    if (error != NULL && strstr(error, "invalid_grant") != NULL)
        return _("O código ou token expirou ou já foi usado. Inicie uma nova autorização.");
    if (error != NULL && strstr(error, "invalid_client") != NULL)
        return _("O provedor recusou o identificador ou segredo. Confira se pertencem ao mesmo aplicativo.");
    if (provider == MAIL_PROVIDER_YANDEX)
        return _("Yandex recusou a autorização. Confira o segredo e as permissões mail:imap_full e mail:smtp.");
    if (provider == MAIL_PROVIDER_OUTLOOK)
        return _("Microsoft recusou a autorização. Confira o identificador e as permissões da conta pessoal.");
    return _("Não foi possível autorizar. Confira o identificador, o segredo e as permissões do aplicativo.");
}


static void update_inbox(sqlite3 *db, MailSession *session)
{
    if (session->offline) return;
    if (inbox_action_is_active()) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("Aguarde a alteração de mensagem terminar antes de atualizar a caixa."));
        inbox_notice_until = time(NULL) + 4;
        return;
    }
    (void)pthread_mutex_lock(&inbox_sync_task.mutex);
    if (inbox_sync_task.active) {
        (void)pthread_mutex_unlock(&inbox_sync_task.mutex);
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("A sincronização desta pasta já está em andamento."));
        inbox_notice_until = time(NULL) + 4;
        return;
    }
    (void)pthread_mutex_unlock(&inbox_sync_task.mutex);
    if (session_refresh_token(db, session) != 0) return;
    stop_inbox_search();

    (void)pthread_mutex_lock(&inbox_sync_task.mutex);
    mail_session_copy(&inbox_sync_task.session, session);
    (void)snprintf(inbox_sync_task.owner_email, sizeof(inbox_sync_task.owner_email), "%s", session->email);
    (void)snprintf(inbox_sync_task.mailbox, sizeof(inbox_sync_task.mailbox), "%s", inbox_mailbox);
    memcpy(inbox_sync_task.cached_messages, inbox_messages, sizeof(inbox_messages));
    inbox_sync_task.cached_count = inbox_message_count;
    inbox_sync_task.cached_uidvalidity = inbox_uidvalidity;
    /* Snapshot checkpoint on the DB-owning thread, never from the worker. */
    MailSnapshot stored = {0};
    if (mail_mailbox_load(db, session->email, inbox_mailbox, inbox_sync_task.cached_messages,
            MAILCLI_INBOX_LIMIT, &stored) == 0 && stored.uidvalidity == inbox_uidvalidity) {
        inbox_sync_task.cached_uidnext = stored.uidnext;
        inbox_sync_task.cached_highestmodseq = stored.highestmodseq;
    } else {
        inbox_sync_task.cached_uidnext = 0;
        inbox_sync_task.cached_highestmodseq = 0;
    }
    memcpy(inbox_sync_task.cached_messages, inbox_messages, sizeof(inbox_messages));
    memset(&inbox_sync_task.result, 0, sizeof(inbox_sync_task.result));
    inbox_sync_task.done = 0;
    inbox_sync_task.discard_result = 0;
    atomic_store(&inbox_sync_task.cancel_requested, 0);
    inbox_sync_task.active = 1;
    inbox_syncing = 1;
    inbox_sync_error[0] = '\0';
    int thread_result = mail_task_submit(&inbox_sync_task.thread, inbox_sync_worker, &inbox_sync_task, &inbox_sync_task.cancel_requested);
    if (thread_result != 0) {
        inbox_sync_task.active = 0;
        inbox_syncing = 0;
        secure_clear(inbox_sync_task.session.secret, sizeof(inbox_sync_task.session.secret));
        secure_clear(inbox_sync_task.cached_messages, sizeof(inbox_sync_task.cached_messages));
        (void)pthread_mutex_unlock(&inbox_sync_task.mutex);
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Não foi possível iniciar a sincronização."));
        inbox_notice_until = time(NULL) + 8;
        return;
    }
    (void)pthread_mutex_unlock(&inbox_sync_task.mutex);
    (void)snprintf(inbox_notice, sizeof(inbox_notice), _("Atualizando %.78s em segundo plano…"), inbox_mailbox);
    inbox_notice_until = time(NULL) + 6;
}

static const char *sync_error_summary(const char *error)
{
    if (error == NULL || error[0] == '\0') return _("servidor IMAP não concluiu a consulta");
    if (strcmp(error, _("Configuração IMAP inválida.")) == 0 ||
        strcmp(error, _("Configuração de servidor inválida.")) == 0 ||
        strcmp(error, _("Pasta IMAP inválida.")) == 0 ||
        strcmp(error, _("Nome de pasta IMAP inválido.")) == 0 ||
        strcmp(error, _("Nome de pasta IMAP não aceito.")) == 0 ||
        strcmp(error, _("Modo TLS não reconhecido.")) == 0) return error;
    if (strstr(error, "Could not resolve") || strstr(error, "Couldn't resolve"))
        return _("não foi possível localizar o servidor IMAP");
    if (strstr(error, "Failed to connect") || strstr(error, "Couldn't connect"))
        return _("não foi possível conectar ao servidor IMAP");
    if (strstr(error, "timed out") || strstr(error, "Timeout") || strstr(error, "timeout"))
        return _("tempo limite de conexão excedido");
    if (strstr(error, "certificate") || strstr(error, "SSL") || strstr(error, "TLS"))
        return _("falha ao validar a conexão TLS do servidor");
    if (strstr(error, "UIDVALIDITY")) return _("servidor não retornou a identificação da pasta");
    if (strstr(error, "IMAP STATUS")) return _("servidor recusou a consulta de estado da pasta");
    if (strstr(error, "IMAP SEARCH")) return _("servidor recusou a busca de mensagens");
    if (strstr(error, "UID")) return _("servidor recusou o download de uma mensagem");
    return _("erro de rede ou de resposta do servidor IMAP");
}

static const char *smtp_error_summary(const char *error)
{
    if (error == NULL || error[0] == '\0') return _("Falha no envio SMTP; confira a conta e a conexão.");
    if (strcmp(error, _("Destinatário, assunto ou configuração SMTP inválidos.")) == 0 ||
        strcmp(error, _("Invalid Sent mailbox configuration.")) == 0 ||
        strcmp(error, _("Modo TLS não reconhecido.")) == 0) return error;
    if (strstr(error, "Could not resolve") || strstr(error, "Couldn't resolve"))
        return _("Não foi possível localizar o servidor SMTP.");
    if (strstr(error, "Failed to connect") || strstr(error, "Couldn't connect"))
        return _("Não foi possível conectar ao servidor SMTP.");
    if (strstr(error, "timed out") || strstr(error, "Timeout") || strstr(error, "timeout"))
        return _("O servidor SMTP excedeu o tempo de resposta.");
    if (strstr(error, "certificate") || strstr(error, "SSL") || strstr(error, "TLS"))
        return _("Falha ao validar a conexão segura com o servidor SMTP.");
    if (strstr(error, "535") || strstr(error, "Authentication") || strstr(error, "Login denied"))
        return _("O servidor SMTP recusou a autenticação. Confira a senha ou a autorização OAuth.");
    if (strstr(error, "550") || strstr(error, "553") || strstr(error, "RCPT failed"))
        return _("O servidor SMTP recusou o destinatário ou a autorização para enviar.");
    if (strstr(error, "MAIL FROM") || strstr(error, "envelope sender"))
        return _("O servidor SMTP recusou o endereço remetente configurado na conta.");
    if (strstr(error, "DATA") || strstr(error, "554"))
        return _("O servidor SMTP recusou o conteúdo da mensagem.");
    return _("O servidor SMTP recusou o envio. Confira a conta e as permissões de envio.");
}

static void poll_inbox_sync(sqlite3 *db, MailSession *session)
{
    InboxSyncResult result;
    char owner_email[sizeof(inbox_sync_task.owner_email)];
    char mailbox[sizeof(inbox_sync_task.mailbox)];
    int discard_result;
    (void)pthread_mutex_lock(&inbox_sync_task.mutex);
    if (!inbox_sync_task.active || !inbox_sync_task.done) {
        (void)pthread_mutex_unlock(&inbox_sync_task.mutex);
        return;
    }
    if (mail_task_join(inbox_sync_task.thread) != 0) {
        (void)pthread_mutex_unlock(&inbox_sync_task.mutex);
        return;
    }
    result = inbox_sync_task.result;
    (void)snprintf(owner_email, sizeof(owner_email), "%s", inbox_sync_task.owner_email);
    (void)snprintf(mailbox, sizeof(mailbox), "%s", inbox_sync_task.mailbox);
    discard_result = inbox_sync_task.discard_result;
    inbox_sync_task.active = 0;
    inbox_sync_task.done = 0;
    inbox_syncing = 0;
    secure_clear(inbox_sync_task.session.secret, sizeof(inbox_sync_task.session.secret));
    secure_clear(inbox_sync_task.cached_messages, sizeof(inbox_sync_task.cached_messages));
    secure_clear(&inbox_sync_task.result, sizeof(inbox_sync_task.result));
    (void)pthread_mutex_unlock(&inbox_sync_task.mutex);

    int same_session = session != NULL && session->active &&
        strcasecmp(session->email, owner_email) == 0 &&
        mail_mailbox_equal(inbox_mailbox, mailbox);
    if (!discard_result && same_session && result.status == 0 &&
        result.count <= MAILCLI_INBOX_LIMIT && result.uidvalidity != 0) {
        size_t newly_seen = 0;
        for (size_t i = 0; i < result.count; ++i) {
            int existed = 0;
            for (size_t j = 0; j < inbox_message_count; ++j) {
                if (result.messages[i].uid == inbox_messages[j].uid) {
                    existed = 1;
                    break;
                }
            }
            if (!existed) newly_seen++;
        }
        memcpy(inbox_messages, result.messages, result.count * sizeof(*inbox_messages));
        inbox_message_count = result.count;
        inbox_uidvalidity = result.uidvalidity;
        inbox_loaded = 1;
        inbox_is_cache = 0;
        inbox_selected = inbox_scroll = 0;
        (void)snprintf(inbox_account, sizeof(inbox_account), "%s", session->email);
        rebuild_inbox_view();
        if (mail_mailbox_publish(db, session->email, inbox_mailbox, inbox_messages,
                &(MailSnapshot){.status = result.status, .count = result.count,
                    .uidvalidity = result.uidvalidity, .uidnext = result.uidnext,
                    .highestmodseq = result.highestmodseq}) != 0) {
            (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Atualizada, mas não foi possível salvar a cópia local."));
            inbox_notice_until = time(NULL) + 10;
        } else if (newly_seen > 0) {
            (void)snprintf(inbox_notice, sizeof(inbox_notice), _("%zu nova(s) mensagem(ns) em %.64s"), newly_seen, inbox_mailbox);
            inbox_notice_until = time(NULL) + 12;
        }
    } else if (!discard_result && same_session) {
        invalidate_rejected_access(session, result.error);
        const char *reason = result.status == MAIL_SYNC_INCOMPLETE
            ? _("Sincronização incompleta; cache anterior preservado.")
            : sync_error_summary(result.error);
        if (!inbox_message_count) {
            (void)snprintf(inbox_sync_error, sizeof(inbox_sync_error), "%.*s",
                (int)sizeof(inbox_sync_error) - 1, reason);
        }
        (void)snprintf(inbox_notice, sizeof(inbox_notice), _("Falha ao atualizar: %.82s"), reason);
        inbox_notice_until = time(NULL) + 10;
    }
    secure_clear(&result, sizeof(result));
    if (session != NULL && session->active && !same_session)
        update_inbox(db, session);
}

static void stop_inbox_sync(void)
{
    (void)pthread_mutex_lock(&inbox_sync_task.mutex);
    int active = inbox_sync_task.active;
    MailTask *thread = inbox_sync_task.thread;
    if (active) {
        inbox_sync_task.discard_result = 1;
        atomic_store(&inbox_sync_task.cancel_requested, 1);
    }
    (void)pthread_mutex_unlock(&inbox_sync_task.mutex);
    if (!active || mail_task_join(thread) != 0) return;
    (void)pthread_mutex_lock(&inbox_sync_task.mutex);
    inbox_sync_task.active = 0;
    inbox_sync_task.done = 0;
    inbox_syncing = 0;
    secure_clear(inbox_sync_task.session.secret, sizeof(inbox_sync_task.session.secret));
    secure_clear(inbox_sync_task.cached_messages, sizeof(inbox_sync_task.cached_messages));
    secure_clear(&inbox_sync_task.result, sizeof(inbox_sync_task.result));
    (void)pthread_mutex_unlock(&inbox_sync_task.mutex);
}


static int inbox_action_is_active(void)
{
    (void)pthread_mutex_lock(&inbox_action_task.mutex);
    int active = inbox_action_task.active;
    (void)pthread_mutex_unlock(&inbox_action_task.mutex);
    return active;
}

static void stop_inbox_action(void)
{
    (void)pthread_mutex_lock(&inbox_action_task.mutex);
    int active = inbox_action_task.active;
    if (active) atomic_store(&inbox_action_task.cancel_requested, 1);
    MailTask *thread = inbox_action_task.thread;
    if (active) inbox_action_task.discard_result = 1;
    (void)pthread_mutex_unlock(&inbox_action_task.mutex);
    if (!active || mail_task_join(thread) != 0) return;
    (void)pthread_mutex_lock(&inbox_action_task.mutex);
    inbox_action_task.active = 0;
    inbox_action_task.done = 0;
    secure_clear(inbox_action_task.session.secret, sizeof(inbox_action_task.session.secret));
    secure_clear(inbox_action_task.uids, sizeof(inbox_action_task.uids));
    secure_clear(inbox_action_task.changed_uids, sizeof(inbox_action_task.changed_uids));
    inbox_action_task.uid_count = 0;
    inbox_action_task.changed_count = 0;
    inbox_action_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&inbox_action_task.mutex);
}

static void poll_inbox_action(sqlite3 *db, MailSession *session)
{
    (void)pthread_mutex_lock(&inbox_action_task.mutex);
    if (!inbox_action_task.active || !inbox_action_task.done) {
        (void)pthread_mutex_unlock(&inbox_action_task.mutex);
        return;
    }
    if (mail_task_join(inbox_action_task.thread) != 0) {
        (void)pthread_mutex_unlock(&inbox_action_task.mutex);
        return;
    }
    int discard = inbox_action_task.discard_result;
    int status = inbox_action_task.status;
    if (session && strcasecmp(session->email, inbox_action_task.owner_email) == 0)
        invalidate_rejected_access(session, inbox_action_task.error);
    unsigned long changed_uids[MAILCLI_INBOX_LIMIT] = {0};
    size_t changed_count = inbox_action_task.changed_count;
    if (changed_count > MAILCLI_INBOX_LIMIT) changed_count = MAILCLI_INBOX_LIMIT;
    memcpy(changed_uids, inbox_action_task.changed_uids, changed_count * sizeof(changed_uids[0]));
    MailMessageAction action = inbox_action_task.action;
    int remove_items = inbox_action_task.remove_items;
    char owner_email[sizeof(inbox_action_task.owner_email)];
    char mailbox[sizeof(inbox_action_task.mailbox)];
    (void)snprintf(owner_email, sizeof(owner_email), "%s", inbox_action_task.owner_email);
    (void)snprintf(mailbox, sizeof(mailbox), "%s", inbox_action_task.mailbox);
    inbox_action_task.active = 0;
    inbox_action_task.done = 0;
    secure_clear(inbox_action_task.session.secret, sizeof(inbox_action_task.session.secret));
    secure_clear(inbox_action_task.uids, sizeof(inbox_action_task.uids));
    secure_clear(inbox_action_task.changed_uids, sizeof(inbox_action_task.changed_uids));
    inbox_action_task.uid_count = 0;
    inbox_action_task.changed_count = 0;
    inbox_action_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&inbox_action_task.mutex);

    int same_session = session != NULL && session->active &&
        strcasecmp(session->email, owner_email) == 0 &&
        mail_mailbox_equal(inbox_mailbox, mailbox);
    if (discard || !same_session) return;
    if (status != 0) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("Não foi possível alterar a mensagem no servidor."));
        inbox_notice_until = time(NULL) + 8;
        return;
    }
    if (changed_count == 0) return;
    if (remove_items) {
        size_t retained = 0;
        for (size_t i = 0; i < inbox_message_count; ++i) {
            int remove = 0;
            for (size_t j = 0; j < changed_count; ++j)
                if (inbox_messages[i].uid == changed_uids[j]) { remove = 1; break; }
            if (!remove) inbox_messages[retained++] = inbox_messages[i];
        }
        if (retained < inbox_message_count)
            memset(&inbox_messages[retained], 0,
                (inbox_message_count - retained) * sizeof(inbox_messages[0]));
        inbox_message_count = retained;
    } else {
        for (size_t i = 0; i < inbox_message_count; ++i) {
            int changed = 0;
            for (size_t j = 0; j < changed_count; ++j)
                if (inbox_messages[i].uid == changed_uids[j]) { changed = 1; break; }
            if (!changed) continue;
            if (action == MAIL_ACTION_MARK_READ) inbox_messages[i].is_read = 1;
            else if (action == MAIL_ACTION_MARK_UNREAD) inbox_messages[i].is_read = 0;
            else if (action == MAIL_ACTION_STAR) inbox_messages[i].is_starred = 1;
            else if (action == MAIL_ACTION_UNSTAR) inbox_messages[i].is_starred = 0;
        }
    }
    inbox_selected = 0;
    rebuild_inbox_view();
    if (!inbox_remote_search && inbox_uidvalidity != 0 &&
        storage_messages_save_recent_mailbox(db, session->email, inbox_mailbox,
            inbox_uidvalidity, inbox_messages, inbox_message_count) != 0) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("A mensagem mudou no servidor, mas a cópia local não foi atualizada."));
    } else {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), _("%zu messages changed."), changed_count);
    }
    inbox_notice_until = time(NULL) + 5;
    secure_clear(changed_uids, sizeof(changed_uids));
}

static int start_inbox_action(MailSession *session, const unsigned long *uids,
                              size_t uid_count, MailMessageAction action,
                              int remove_items)
{
    if (session == NULL || uids == NULL || uid_count == 0 ||
        uid_count > MAILCLI_INBOX_LIMIT) return -1;
    (void)pthread_mutex_lock(&inbox_action_task.mutex);
    if (inbox_action_task.active) {
        (void)pthread_mutex_unlock(&inbox_action_task.mutex);
        return -1;
    }
    mail_session_copy(&inbox_action_task.session, session);
    (void)snprintf(inbox_action_task.owner_email, sizeof(inbox_action_task.owner_email), "%s", session->email);
    (void)snprintf(inbox_action_task.mailbox, sizeof(inbox_action_task.mailbox), "%s", inbox_mailbox);
    memcpy(inbox_action_task.uids, uids, uid_count * sizeof(uids[0]));
    inbox_action_task.uid_count = uid_count;
    inbox_action_task.changed_count = 0;
    inbox_action_task.action = action;
    inbox_action_task.remove_items = remove_items;
    inbox_action_task.status = -1;
    inbox_action_task.error[0] = '\0';
    inbox_action_task.done = 0;
    inbox_action_task.discard_result = 0;
    atomic_store(&inbox_action_task.cancel_requested, 0);
    inbox_action_task.active = 1;
    int thread_result = mail_task_submit(&inbox_action_task.thread, inbox_action_worker, &inbox_action_task, &inbox_action_task.cancel_requested);
    if (thread_result != 0) {
        inbox_action_task.active = 0;
        secure_clear(inbox_action_task.session.secret, sizeof(inbox_action_task.session.secret));
        secure_clear(inbox_action_task.uids, sizeof(inbox_action_task.uids));
        inbox_action_task.uid_count = 0;
        (void)pthread_mutex_unlock(&inbox_action_task.mutex);
        return -1;
    }
    (void)pthread_mutex_unlock(&inbox_action_task.mutex);
    (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Updating messages on the server…"));
    inbox_notice_until = time(NULL) + 30;
    return 0;
}

static void act_on_selected_message(sqlite3 *db, MailSession *session, MailMessageAction action)
{
    if (session->offline) {
        draw_notice(LINES - 2, _("Esta operação exige conexão; o modo offline continua sem rede."));
        refresh(); (void)getch();
        return;
    }
    if (inbox_sync_is_active() || inbox_search_is_active() || inbox_action_is_active()) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("Aguarde a operação atual terminar antes de alterar mensagens."));
        inbox_notice_until = time(NULL) + 4;
        return;
    }
    if (inbox_visible_count == 0 || inbox_selected >= inbox_visible_count) return;
    if (session_refresh_token(db, session) != 0) { refresh(); (void)getch(); return; }
    unsigned long uid = inbox_messages[inbox_visible_messages[inbox_selected]].uid;
    if (start_inbox_action(session, &uid, 1, action,
            action == MAIL_ACTION_DELETE || action == MAIL_ACTION_ARCHIVE) != 0) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Não foi possível iniciar a alteração da mensagem."));
        inbox_notice_until = time(NULL) + 6;
    }
}

static void snooze_selected_message(sqlite3 *db, MailSession *session)
{
    if (inbox_visible_count == 0 || inbox_selected >= inbox_visible_count) return;
    const MailMessage *message = &inbox_messages[inbox_visible_messages[inbox_selected]];
    time_t wake = time(NULL) + 24 * 60 * 60;
    char name[320], wake_text[32], uid_text[32];
    (void)snprintf(name, sizeof(name), "%s:%lu", inbox_mailbox, message->uid);
    (void)snprintf(wake_text, sizeof(wake_text), "%lld", (long long)wake);
    (void)snprintf(uid_text, sizeof(uid_text), "%lu", message->uid);
    if (storage_feature_save(db, session->email, "snooze", name, wake_text,
            inbox_mailbox, uid_text, "") != 0) {
        draw_notice(LINES - 2, _("Não foi possível adiar a mensagem."));
        refresh(); (void)getch();
        return;
    }
    (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Mensagem adiada por 24 horas."));
    inbox_notice_until = time(NULL) + 5;
    rebuild_inbox_view();
}

static int start_session(sqlite3 *db, const char *email, MailSession *session, int offline)
{
    char mode[32] = {0};
    char password[4096] = {0};
    char access[4096] = {0};
    char client_secret[4096] = {0};
    char error[256] = {0};
    char oauth_storage_warning[256] = {0};
    int rows, cols;
    int saved_password;
    int use_oauth = 0;
    Account *account = &session->account;

    if (offline) {
        if (inbox_sync_is_active()) {
            draw_notice(10, _("Aguarde a sincronização em andamento terminar antes de abrir offline."));
            refresh(); (void)getch();
            return -1;
        }
    }
    clear_session(session);
    if (storage_account_get(db, email, account, session->email, sizeof(session->email),
            session->imap_host, sizeof(session->imap_host), session->smtp_host,
            sizeof(session->smtp_host), session->ca_file, sizeof(session->ca_file),
            session->oauth_client_id, sizeof(session->oauth_client_id)) != 0) {
        draw_notice(10, _("Não foi possível carregar os dados desta conta."));
        refresh(); (void)getch(); return -1;
    }
    if (offline) {
        session->offline = 1;
        goto session_ready;
    }
    if (provider_default_username(account->provider, session->email, 0,
            session->imap_username, sizeof(session->imap_username)) != 0 ||
        provider_default_username(account->provider, session->email, 1,
            session->smtp_username, sizeof(session->smtp_username)) != 0) {
        draw_notice(10, _("Não foi possível determinar o nome de usuário desta conta."));
        refresh(); (void)getch(); return -1;
    }
    (void)oauth_login_mode_load(session->email, mode, sizeof(mode));
    saved_password = oauth_password_load(session->email, password, sizeof(password));
    if (strcmp(mode, "oauth") == 0 ||
        (mode[0] == '\0' && oauth_has_refresh_token(session->email))) {
        use_oauth = 1;
    } else if (strcmp(mode, "password") != 0 && saved_password != 0 &&
               session->oauth_client_id[0] != '\0') {
        char choice[8] = {0};
        mvaddstr(8, 2, _("1 senha do e-mail (salvar)  2 OAuth"));
        int choice_result = prompt_value_at(9, 2, _("Escolha (1/2)"), NULL, NULL,
            choice, sizeof(choice));
        timeout(1000);
        if (choice_result != 0 || (strcmp(choice, "1") != 0 && strcmp(choice, "2") != 0)) {
            secure_clear(password, sizeof(password));
            draw_notice(10, _("Entrada cancelada.")); refresh(); (void)getch(); return -1;
        }
        use_oauth = strcmp(choice, "2") == 0;
    }

    if (use_oauth) {
        secure_clear(password, sizeof(password));
        if (session->oauth_client_id[0] == '\0') {
            secure_clear(access, sizeof(access));
            secure_clear(client_secret, sizeof(client_secret));
            draw_notice(10, _("Configure primeiro o identificador do aplicativo OAuth."));
            refresh(); (void)getch(); return -1;
        }
        if (account->provider != MAIL_PROVIDER_OUTLOOK &&
            (!oauth_client_secret_configured(session->email) ||
             (account->provider == MAIL_PROVIDER_YANDEX && !oauth_has_client_secret(session->email)))) {
            int secret_result = prompt_secret(8,
                account->provider == MAIL_PROVIDER_YANDEX
                    ? _("Segredo do aplicativo OAuth (obrigatório para Yandex): ")
                    : _("Segredo do aplicativo OAuth (Enter se o aplicativo for público): "),
                client_secret, sizeof(client_secret));
            if (secret_result < 0 ||
                (account->provider == MAIL_PROVIDER_YANDEX && secret_result != 0)) {
                secure_clear(password, sizeof(password));
                secure_clear(client_secret, sizeof(client_secret));
                draw_notice(10, _("Informe o segredo do aplicativo OAuth para continuar."));
                refresh(); (void)getch(); return -1;
            }
        }
        draw_notice(10, _("Aguardando a autorização OAuth no navegador..."));
        refresh();
        int oauth_result = run_auth_dialog(session, client_secret, 1, 0,
            access, sizeof(access), error, sizeof(error));
        if (oauth_result != -2 && oauth_result != 0 && account->provider != MAIL_PROVIDER_OUTLOOK && client_secret[0] == '\0' &&
            !oauth_has_client_secret(session->email) && oauth_secret_may_be_required(error)) {
            int secret_result = prompt_secret(8, _("O provedor pode exigir o segredo do aplicativo OAuth: "),
                                              client_secret, sizeof(client_secret));
            if (secret_result == 0) {
                error[0] = '\0';
                oauth_result = run_auth_dialog(session, client_secret, 1, 0,
                    access, sizeof(access), error, sizeof(error));
            }
        }
        if (oauth_result == -2) {
            secure_clear(access, sizeof(access)); secure_clear(client_secret, sizeof(client_secret));
            clear_session(session); return -1;
        }
        if (oauth_result != 0) {
            secure_clear(password, sizeof(password));
            secure_clear(access, sizeof(access));
            secure_clear(client_secret, sizeof(client_secret));
            draw_notice(10, oauth_failure_message(account->provider, error));
            refresh(); (void)getch(); return -1;
        }
        if (error[0] != '\0')
            (void)snprintf(oauth_storage_warning, sizeof(oauth_storage_warning),
                _("O cofre não guardou uma credencial; a sessão vale até sair. %s"), error);
        session->oauth2 = 1;
        (void)snprintf(session->secret, sizeof(session->secret), "%s", access);
        /* The authentication worker already validated IMAP before publishing the token. */
        (void)oauth_login_mode_store(session->email, "oauth");
        for (size_t i = 0; i < registered_account_count; ++i)
            if (strcasecmp(registered_accounts[i], session->email) == 0)
                registered_account_state[i] = 2;
    } else {
        if (saved_password == 0 && password[0] != '\0') {
            (void)snprintf(session->secret, sizeof(session->secret), "%s", password);
            int auth_status = authenticate_imap(session, session->secret);
            if (auth_status == -2) { secure_clear(password, sizeof(password)); clear_session(session); return -1; }
            if (auth_status != 0) {
                volatile char *p = (volatile char *)password;
                for (size_t i = 0; i < sizeof(password); ++i) p[i] = '\0';
                session->secret[0] = '\0';
                saved_password = 1;
            }
        }
        if (session->secret[0] == '\0') {
            if (prompt_secret(8, _("Senha do provedor: "), password, sizeof(password)) != 0) {
                secure_clear(password, sizeof(password));
                draw_notice(10, _("Entrada cancelada.")); refresh(); (void)getch(); return -1;
            }
            (void)snprintf(session->secret, sizeof(session->secret), "%s", password);
            int auth_status = authenticate_imap(session, session->secret);
            if (auth_status == -2) { secure_clear(password, sizeof(password)); clear_session(session); return -1; }
            if (auth_status != 0) {
                secure_clear(password, sizeof(password));
                secure_clear(access, sizeof(access));
                secure_clear(client_secret, sizeof(client_secret));
                session->secret[0] = '\0';
                draw_notice(10, _("A senha foi recusada. Confira e tente novamente."));
                refresh(); (void)getch(); return -1;
            }
            if (oauth_password_store(session->email, session->secret) != 0) {
                draw_notice(10, _("Acesso confirmado. O cofre não está disponível; a senha não foi salva."));
                refresh(); (void)getch();
            } else {
                (void)oauth_login_mode_store(session->email, "password");
                for (size_t i = 0; i < registered_account_count; ++i)
                    if (strcasecmp(registered_accounts[i], session->email) == 0)
                        registered_account_state[i] = 1;
            }
        } else {
            (void)oauth_login_mode_store(session->email, "password");
            for (size_t i = 0; i < registered_account_count; ++i)
                if (strcasecmp(registered_accounts[i], session->email) == 0)
                    registered_account_state[i] = 1;
        }
    }
session_ready:
    secure_clear(password, sizeof(password));
    secure_clear(access, sizeof(access));
    secure_clear(client_secret, sizeof(client_secret));
    session->active = 1;
    inbox_offline_mode = session->offline;
    inbox_offline_empty = 0;
    (void)snprintf(inbox_mailbox, sizeof(inbox_mailbox), "INBOX");
    inbox_category = MAIL_CATEGORY_PRIMARY;
    inbox_unread_only = 0;
    inbox_starred_only = 0;
    (void)snprintf(inbox_account, sizeof(inbox_account), "%s", session->email);
    size_t cached = 0;
    unsigned long cached_uidvalidity = 0;
    if (mail_mailbox_load_recent(db, session->email, inbox_mailbox, inbox_messages,
            MAILCLI_INBOX_LIMIT, &cached, &cached_uidvalidity) == 0 && cached_uidvalidity != 0) {
        inbox_message_count = cached;
        inbox_selected = 0;
        inbox_scroll = 0;
        inbox_loaded = 1;
        inbox_is_cache = 1;
        inbox_uidvalidity = cached_uidvalidity;
        inbox_offline_empty = session->offline && cached == 0;
    } else {
        inbox_message_count = 0;
        inbox_loaded = session->offline;
        inbox_is_cache = session->offline;
        inbox_uidvalidity = 0;
        inbox_offline_empty = session->offline;
    }
    rebuild_inbox_view();
    getmaxyx(stdscr, rows, cols);
    draw_screen(rows, cols, (int)registered_account_count);
    refresh();
    if (!session->offline) update_inbox(db, session);
    if (oauth_storage_warning[0] != '\0') {
        draw_notice(10, oauth_storage_warning);
        refresh(); (void)getch();
    }
    return 0;
}

static void show_mailbox_choices(sqlite3 *db, MailSession *session,
                                 char mailboxes[][256], size_t count)
{
    size_t selected = 0, scroll = 0;
    if (count == 0) return;
    known_mailbox_count = count < 128 ? count : 128;
    for (size_t i = 0; i < known_mailbox_count; ++i)
        (void)snprintf(known_mailboxes[i], sizeof(known_mailboxes[i]), "%s", mailboxes[i]);
    for (size_t i = 0; i < count; ++i)
        if (mail_mailbox_equal(mailboxes[i], inbox_mailbox)) selected = i;
    keypad(stdscr, TRUE);
    for (;;) {
        int rows, cols;
        getmaxyx(stdscr, rows, cols);
        erase();
        mvaddstr(1, 2, _("ESC fecha · ↑/↓ escolhe · Enter abre a pasta"));
        size_t visible = rows > 5 ? (size_t)(rows - 5) : 1;
        if (selected < scroll) scroll = selected;
        if (selected >= scroll + visible) scroll = selected - visible + 1;
        for (size_t i = 0; i < visible && scroll + i < count; ++i) {
            size_t index = scroll + i;
            attrset(index == selected ? COLOR_PAIR(UI_PAIR_SELECTED) | A_BOLD : COLOR_PAIR(UI_PAIR_BASE));
            if (index == selected) mvhline(3 + (int)i, 1, ' ', cols - 2);
            draw_clipped(3 + (int)i, 3, mailboxes[index], cols - 6);
            attrset(COLOR_PAIR(UI_PAIR_BASE));
        }
        refresh();
        int key = getch();
        if (key == KEY_MOUSE) {
            MEVENT event;
            if (getmouse(&event) == OK && event.y >= 3 && event.y < 3 + (int)visible &&
                scroll + (size_t)(event.y - 3) < count) {
                selected = scroll + (size_t)(event.y - 3);
                if (event.bstate & BUTTON1_DOUBLE_CLICKED) key = KEY_ENTER;
                else continue;
            } else continue;
        }
        if (key == 27 || key == 'q' || key == 'Q') return;
        if ((key == KEY_DOWN || key == 'j') && selected + 1 < count) selected++;
        else if ((key == KEY_UP || key == 'k') && selected > 0) selected--;
        else if (key == KEY_ENTER || key == '\n' || key == '\r') {
            if (!mail_mailbox_equal(inbox_mailbox, mailboxes[selected])) {
                stop_inbox_sync();
                (void)snprintf(inbox_mailbox, sizeof(inbox_mailbox), "%s", mailboxes[selected]);
                inbox_all_categories = strcasecmp(inbox_mailbox, "INBOX") != 0;
                inbox_category = MAIL_CATEGORY_PRIMARY;
                inbox_unread_only = inbox_starred_only = 0;
                inbox_filter_from[0] = inbox_filter_subject[0] = '\0';
                inbox_filter_after[0] = inbox_filter_before[0] = '\0';
                inbox_search[0] = '\0';
                inbox_remote_search = 0;
                inbox_sync_error[0] = '\0';
                inbox_message_count = 0;
                inbox_uidvalidity = 0;
                inbox_loaded = 0;
                size_t cached = 0;
                if (mail_mailbox_load_recent(db, session->email, inbox_mailbox,
                        inbox_messages, MAILCLI_INBOX_LIMIT, &cached, &inbox_uidvalidity) == 0 && inbox_uidvalidity) {
                    inbox_message_count = cached;
                    inbox_loaded = 1;
                    inbox_is_cache = 1;
                }
                inbox_offline_empty = session->offline && !inbox_loaded;
                inbox_selected = inbox_scroll = 0;
                rebuild_inbox_view();
                update_inbox(db, session);
            }
            return;
        }
    }
}


static int start_mailbox_list(MailSession *session)
{
    (void)pthread_mutex_lock(&mailbox_list_task.mutex);
    if (mailbox_list_task.active) {
        (void)pthread_mutex_unlock(&mailbox_list_task.mutex);
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("A lista de pastas já está sendo atualizada."));
        inbox_notice_until = time(NULL) + 4;
        return -1;
    }
    mail_session_copy(&mailbox_list_task.session, session);
    (void)snprintf(mailbox_list_task.owner_email, sizeof(mailbox_list_task.owner_email), "%s", session->email);
    memset(mailbox_list_task.mailboxes, 0, sizeof(mailbox_list_task.mailboxes));
    mailbox_list_task.count = 0;
    mailbox_list_task.status = -1;
    mailbox_list_task.error[0] = '\0';
    mailbox_list_task.done = 0;
    mailbox_list_task.discard_result = 0;
    atomic_store(&mailbox_list_task.cancel_requested, 0);
    mailbox_list_task.active = 1;
    if (mail_task_submit(&mailbox_list_task.thread, mailbox_list_worker, &mailbox_list_task, &mailbox_list_task.cancel_requested) != 0) {
        mailbox_list_task.active = 0;
        secure_clear(mailbox_list_task.session.secret, sizeof(mailbox_list_task.session.secret));
        (void)pthread_mutex_unlock(&mailbox_list_task.mutex);
        return -1;
    }
    (void)pthread_mutex_unlock(&mailbox_list_task.mutex);
    (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Listando pastas em segundo plano…"));
    inbox_notice_until = time(NULL) + 30;
    return 0;
}

static void poll_mailbox_list(sqlite3 *db, MailSession *session)
{
    char mailboxes[64][256] = {{0}}, owner_email[256] = {0}, error[256] = {0};
    size_t count = 0;
    int status, discard;
    (void)pthread_mutex_lock(&mailbox_list_task.mutex);
    if (!mailbox_list_task.active || !mailbox_list_task.done) {
        (void)pthread_mutex_unlock(&mailbox_list_task.mutex);
        return;
    }
    if (mail_task_join(mailbox_list_task.thread) != 0) {
        (void)pthread_mutex_unlock(&mailbox_list_task.mutex);
        return;
    }
    status = mailbox_list_task.status;
    count = mailbox_list_task.count;
    discard = mailbox_list_task.discard_result;
    if (count > 64) count = 64;
    memcpy(mailboxes, mailbox_list_task.mailboxes, count * sizeof(mailboxes[0]));
    (void)snprintf(owner_email, sizeof(owner_email), "%s", mailbox_list_task.owner_email);
    (void)snprintf(error, sizeof(error), "%s", mailbox_list_task.error);
    mailbox_list_task.active = 0;
    mailbox_list_task.done = 0;
    secure_clear(&mailbox_list_task.session, sizeof(mailbox_list_task.session));
    secure_clear(mailbox_list_task.mailboxes, sizeof(mailbox_list_task.mailboxes));
    mailbox_list_task.count = 0;
    mailbox_list_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&mailbox_list_task.mutex);
    if (discard || session == NULL || !session->active ||
        strcasecmp(session->email, owner_email) != 0) goto done;
    if (status != 0) invalidate_rejected_access(session, error);
    if (status == 0 && count > 0) show_mailbox_choices(db, session, mailboxes, count);
    else {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%.127s",
            error[0] ? error : _("Não foi possível listar as pastas da conta."));
        inbox_notice_until = time(NULL) + 8;
    }
done:
    secure_clear(mailboxes, sizeof(mailboxes));
    secure_clear(owner_email, sizeof(owner_email));
    secure_clear(error, sizeof(error));
}

static void stop_mailbox_list(void)
{
    (void)pthread_mutex_lock(&mailbox_list_task.mutex);
    int active = mailbox_list_task.active;
    MailTask *thread = mailbox_list_task.thread;
    if (active) {
        mailbox_list_task.discard_result = 1;
        atomic_store(&mailbox_list_task.cancel_requested, 1);
    }
    (void)pthread_mutex_unlock(&mailbox_list_task.mutex);
    if (!active || mail_task_join(thread) != 0) return;
    (void)pthread_mutex_lock(&mailbox_list_task.mutex);
    mailbox_list_task.active = 0;
    mailbox_list_task.done = 0;
    secure_clear(&mailbox_list_task.session, sizeof(mailbox_list_task.session));
    secure_clear(mailbox_list_task.mailboxes, sizeof(mailbox_list_task.mailboxes));
    mailbox_list_task.count = 0;
    mailbox_list_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&mailbox_list_task.mutex);
}

static void choose_mailbox(sqlite3 *db, MailSession *session)
{
    char mailboxes[64][256] = {{0}};
    size_t count = 0;
    if (inbox_action_is_active()) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("Aguarde a alteração de mensagem terminar antes de trocar de pasta."));
        inbox_notice_until = time(NULL) + 4;
        return;
    }
    if (session->offline) {
        if (storage_mailboxes_load_cached(db, session->email, mailboxes, 64, &count) == 0 && count > 0)
            show_mailbox_choices(db, session, mailboxes, count);
        else {
            draw_notice(LINES - 3, _("Não há pastas em cache para esta conta."));
            refresh(); (void)getch();
        }
    } else if (session_refresh_token(db, session) == 0) {
        (void)start_mailbox_list(session);
    }
    secure_clear(mailboxes, sizeof(mailboxes));
}

static void select_mailbox(sqlite3 *db, MailSession *session, const char *mailbox)
{
    if (mail_mailbox_equal(inbox_mailbox, mailbox)) return;
    if (inbox_action_is_active()) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("Aguarde a alteração de mensagem terminar antes de trocar de pasta."));
        inbox_notice_until = time(NULL) + 4;
        return;
    }
    stop_inbox_sync();
    stop_inbox_search();
    inbox_all_categories = strcasecmp(mailbox, "INBOX") != 0;
    inbox_category = MAIL_CATEGORY_PRIMARY;
    inbox_unread_only = 0;
    inbox_starred_only = 0;
    inbox_filter_from[0] = inbox_filter_subject[0] = '\0';
    inbox_filter_after[0] = inbox_filter_before[0] = '\0';
    (void)snprintf(inbox_mailbox, sizeof(inbox_mailbox), "%s", mailbox);
    inbox_search[0] = '\0';
    inbox_remote_search = 0;
    inbox_sync_error[0] = '\0';
    inbox_message_count = 0;
    inbox_uidvalidity = 0;
    inbox_loaded = 0;
    size_t cached = 0;
    if (mail_mailbox_load_recent(db, session->email, inbox_mailbox,
            inbox_messages, MAILCLI_INBOX_LIMIT, &cached, &inbox_uidvalidity) == 0 && inbox_uidvalidity) {
        inbox_message_count = cached;
        inbox_loaded = 1;
        inbox_is_cache = 1;
    }
    inbox_offline_empty = session->offline && !inbox_loaded;
    inbox_selected = inbox_scroll = 0;
    rebuild_inbox_view();
    update_inbox(db, session);
}


static int inbox_search_is_active(void)
{
    (void)pthread_mutex_lock(&inbox_search_task.mutex);
    int active = inbox_search_task.active;
    (void)pthread_mutex_unlock(&inbox_search_task.mutex);
    return active;
}

static void poll_inbox_search(MailSession *session)
{
    (void)pthread_mutex_lock(&inbox_search_task.mutex);
    if (!inbox_search_task.active || !inbox_search_task.done) {
        (void)pthread_mutex_unlock(&inbox_search_task.mutex);
        return;
    }
    if (mail_task_join(inbox_search_task.thread) != 0) {
        (void)pthread_mutex_unlock(&inbox_search_task.mutex);
        return;
    }
    int discard = inbox_search_task.discard_result;
    int status = inbox_search_task.status;
    size_t count = inbox_search_task.count;
    char owner_email[sizeof(inbox_search_task.owner_email)];
    char mailbox[sizeof(inbox_search_task.mailbox)];
    char query[sizeof(inbox_search_task.query)];
    char error[sizeof(inbox_search_task.error)];
    (void)snprintf(owner_email, sizeof(owner_email), "%s", inbox_search_task.owner_email);
    (void)snprintf(mailbox, sizeof(mailbox), "%s", inbox_search_task.mailbox);
    (void)snprintf(query, sizeof(query), "%s", inbox_search_task.query);
    (void)snprintf(error, sizeof(error), "%s", inbox_search_task.error);
    int same_session = session != NULL && session->active &&
        strcasecmp(session->email, owner_email) == 0 &&
        mail_mailbox_equal(inbox_mailbox, mailbox) && strcmp(inbox_search, query) == 0;
    if (!discard && same_session && count <= MAILCLI_INBOX_LIMIT)
        memcpy(inbox_messages, inbox_search_task.messages, count * sizeof(inbox_messages[0]));
    inbox_search_task.active = 0;
    inbox_search_task.done = 0;
    secure_clear(inbox_search_task.session.secret, sizeof(inbox_search_task.session.secret));
    secure_clear(inbox_search_task.messages, sizeof(inbox_search_task.messages));
    inbox_search_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&inbox_search_task.mutex);

    if (discard || !same_session) return;
    if (status != 0 || count > MAILCLI_INBOX_LIMIT) {
        invalidate_rejected_access(session, error);
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%.127s",
            error[0] ? error : _("A busca remota não foi concluída."));
        inbox_notice_until = time(NULL) + 8;
        secure_clear(error, sizeof(error));
        return;
    }
    inbox_message_count = count;
    inbox_all_categories = 1;
    inbox_remote_search = 1;
    inbox_is_cache = 0;
    inbox_selected = inbox_scroll = 0;
    rebuild_inbox_view();
    (void)snprintf(inbox_notice, sizeof(inbox_notice), _("%zu resultado(s) encontrados no servidor."), count);
    inbox_notice_until = time(NULL) + 5;
    secure_clear(error, sizeof(error));
}

static void stop_inbox_search(void)
{
    (void)pthread_mutex_lock(&inbox_search_task.mutex);
    int active = inbox_search_task.active;
    if (active) atomic_store(&inbox_search_task.cancel_requested, 1);
    MailTask *thread = inbox_search_task.thread;
    if (active) inbox_search_task.discard_result = 1;
    (void)pthread_mutex_unlock(&inbox_search_task.mutex);
    if (!active || mail_task_join(thread) != 0) return;
    (void)pthread_mutex_lock(&inbox_search_task.mutex);
    inbox_search_task.active = 0;
    inbox_search_task.done = 0;
    secure_clear(inbox_search_task.session.secret, sizeof(inbox_search_task.session.secret));
    secure_clear(inbox_search_task.messages, sizeof(inbox_search_task.messages));
    inbox_search_task.error[0] = '\0';
    (void)pthread_mutex_unlock(&inbox_search_task.mutex);
}

static void search_remote_mailbox(sqlite3 *db, MailSession *session)
{
    if (session->offline) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("Esta operação exige conexão; o modo offline continua sem rede."));
        inbox_notice_until = time(NULL) + 5;
        return;
    }
    if (inbox_search[0] == '\0') {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("Digite um termo com / antes de buscar no servidor."));
        inbox_notice_until = time(NULL) + 4;
        return;
    }
    if (inbox_search_is_active() || inbox_action_is_active()) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("A busca remota já está em andamento."));
        inbox_notice_until = time(NULL) + 4;
        return;
    }
    if (session_refresh_token(db, session) != 0) return;
    stop_inbox_sync();
    (void)pthread_mutex_lock(&inbox_search_task.mutex);
    mail_session_copy(&inbox_search_task.session, session);
    (void)snprintf(inbox_search_task.owner_email, sizeof(inbox_search_task.owner_email), "%s", session->email);
    (void)snprintf(inbox_search_task.mailbox, sizeof(inbox_search_task.mailbox), "%s", inbox_mailbox);
    (void)snprintf(inbox_search_task.query, sizeof(inbox_search_task.query), "%s", inbox_search);
    inbox_search_task.status = -1;
    inbox_search_task.count = 0;
    inbox_search_task.error[0] = '\0';
    inbox_search_task.done = 0;
    inbox_search_task.discard_result = 0;
    atomic_store(&inbox_search_task.cancel_requested, 0);
    inbox_search_task.active = 1;
    int thread_result = mail_task_submit(&inbox_search_task.thread, inbox_search_worker, &inbox_search_task, &inbox_search_task.cancel_requested);
    if (thread_result != 0) {
        inbox_search_task.active = 0;
        secure_clear(inbox_search_task.session.secret, sizeof(inbox_search_task.session.secret));
        (void)pthread_mutex_unlock(&inbox_search_task.mutex);
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Não foi possível iniciar a busca remota."));
        inbox_notice_until = time(NULL) + 6;
        return;
    }
    (void)pthread_mutex_unlock(&inbox_search_task.mutex);
    (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Buscando mensagens no servidor em segundo plano…"));
    inbox_notice_until = time(NULL) + 30;
}

static int ui_prompt(const char *label, char *value, size_t capacity)
{
    return prompt_value_at(LINES - 3, 2, label, NULL, NULL, value, capacity);
}

static int ui_numbered_menu(const char *title, const char *const *options, size_t count)
{
    if (count == 0 || count > 9 || LINES < (int)count + 6) return -1;
    erase();
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(0, 0, ' ', COLS);
    draw_clipped(0, 2, title, COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    for (size_t i = 0; i < count; ++i) {
        char line[512];
        (void)snprintf(line, sizeof(line), "%zu. %s", i + 1, _(options[i]));
        draw_clipped((int)i + 2, 2, line, COLS - 4);
    }
    attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
    mvhline(LINES - 2, 0, ACS_HLINE, COLS);
    refresh();
    char answer[8] = {0};
    if (ui_prompt(_("Escolha um número"), answer, sizeof(answer)) != 0 ||
        answer[0] < '1' || answer[0] > '9' || answer[1] != '\0') return -1;
    int selected = answer[0] - '1';
    return (size_t)selected < count ? selected : -1;
}

static void show_feature_names(const char *title, char names[][256], size_t count)
{
    erase();
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(0, 0, ' ', COLS);
    draw_clipped(0, 2, title, COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    int row = 2;
    for (size_t i = 0; i < count && row < LINES - 2; ++i, ++row)
        draw_clipped(row, 2, names[i], COLS - 4);
    if (count == 0) draw_clipped(2, 2, _("Nenhum item salvo."), COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
    mvhline(LINES - 2, 0, ACS_HLINE, COLS);
    attrset(COLOR_PAIR(UI_PAIR_MUTED));
    draw_clipped(LINES - 1, 2, _("Pressione qualquer tecla para voltar."), COLS - 4);
    refresh();
    (void)getch();
}

static void show_tui_help(int signed_in)
{
    char lines[16][256] = {{0}};
    size_t count = 0;
    if (!signed_in) {
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("↑/↓ ou J/K: selecionar uma conta"));
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("Enter ou clique duplo: abrir a conta"));
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("O: abrir usando apenas o cache local, sem autenticação"));
        (void)snprintf(lines[count++], sizeof(lines[0]), _("%c: adicionar conta · Q: sair"), tui_keys[1]);
    } else {
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("↑/↓ ou J/K: mover · Enter: abrir mensagem"));
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("Clique seleciona · clique duplo abre · roda move"));
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("1-6: Principal, Social, Promoções, Atualizações, Fóruns, Compras"));
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("/: filtro local · G: busca no servidor"));
        (void)snprintf(lines[count++], sizeof(lines[0]), _("%c: não lidas · %c: sinalizadas · R: alternar leitura · *: sinalizar"), tui_keys[8], tui_keys[9]);
        (void)snprintf(lines[count++], sizeof(lines[0]), _("%c: excluir · %c: arquivar · %c: adiar · %c: agrupar conversas"), tui_keys[10], tui_keys[11], tui_keys[13], tui_keys[14]);
        (void)snprintf(lines[count++], sizeof(lines[0]), _("%c: atualizar · %c: pastas · %c: escrever · %c: trocar conta · %c: recursos"), tui_keys[3], tui_keys[7], tui_keys[4], tui_keys[2], tui_keys[15]);
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("Na mensagem: R responde · F encaminha · A baixa anexos"));
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("Na leitura: arraste para selecionar e copiar texto no terminal"));
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("Ao escrever: Enter nova linha · Shift+Enter/F4 enviar · F2 agendar · Esc salvar"));
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("M: filtros, lote, exportação, assinatura, modelos, envios e backup"));
        (void)snprintf(lines[count++], sizeof(lines[0]), "%s", _("Envios agendados vencidos são enviados enquanto a TUI está aberta."));
    }
    (void)snprintf(lines[count++], sizeof(lines[0]), _("%c: abrir ajuda · %c: sair"), 'H', tui_keys[0]);
    erase();
    attrset(COLOR_PAIR(UI_PAIR_HEADER) | A_BOLD);
    mvhline(0, 0, ' ', COLS);
    draw_clipped(0, 2, _("AJUDA DA TUI"), COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_BASE));
    for (size_t i = 0; i < count && (int)i + 2 < LINES - 2; ++i)
        draw_clipped((int)i + 2, 2, lines[i], COLS - 4);
    attrset(COLOR_PAIR(UI_PAIR_DIVIDER));
    mvhline(LINES - 2, 0, ACS_HLINE, COLS);
    attrset(COLOR_PAIR(UI_PAIR_MUTED));
    draw_clipped(LINES - 1, 2, _("Pressione Esc para fechar a ajuda."), COLS - 4);
    refresh();
    timeout(-1);
    while (getch() != 27) { }
    timeout(1000);
}

static int valid_ui_date(const char *text)
{
    if (strlen(text) != 10 || text[4] != '-' || text[7] != '-') return 0;
    for (size_t i = 0; i < 10; ++i)
        if (i != 4 && i != 7 && !isdigit((unsigned char)text[i])) return 0;
    struct tm parsed = {0};
    char *end = strptime(text, "%Y-%m-%d", &parsed);
    if (!end || *end) return 0;
    char normalized[11];
    return strftime(normalized, sizeof(normalized), "%Y-%m-%d", &parsed) == 10 &&
        strcmp(normalized, text) == 0;
}

static void advanced_filter_dialog(void)
{
    char from[256], subject[256], after[16], before[16];
    (void)snprintf(from, sizeof(from), "%s", inbox_filter_from);
    (void)snprintf(subject, sizeof(subject), "%s", inbox_filter_subject);
    (void)snprintf(after, sizeof(after), "%s", inbox_filter_after);
    (void)snprintf(before, sizeof(before), "%s", inbox_filter_before);
    if (ui_prompt(_("Advanced sender filter (type - to clear)"), from, sizeof(from)) == -2) return;
    if (ui_prompt(_("Advanced subject filter (type - to clear)"), subject, sizeof(subject)) == -2) return;
    if (ui_prompt(_("Date from YYYY-MM-DD (type - to clear)"), after, sizeof(after)) == -2) return;
    if (ui_prompt(_("Date through YYYY-MM-DD (type - to clear)"), before, sizeof(before)) == -2) return;
    if (strcmp(from, "-") == 0) from[0] = '\0';
    if (strcmp(subject, "-") == 0) subject[0] = '\0';
    if (strcmp(after, "-") == 0) after[0] = '\0';
    if (strcmp(before, "-") == 0) before[0] = '\0';
    if ((after[0] && !valid_ui_date(after)) || (before[0] && !valid_ui_date(before))) {
        draw_notice(LINES - 2, _("Enter valid dates in YYYY-MM-DD format."));
        refresh(); (void)getch(); return;
    }
    (void)snprintf(inbox_filter_from, sizeof(inbox_filter_from), "%s", from);
    (void)snprintf(inbox_filter_subject, sizeof(inbox_filter_subject), "%s", subject);
    (void)snprintf(inbox_filter_after, sizeof(inbox_filter_after), "%s", after);
    (void)snprintf(inbox_filter_before, sizeof(inbox_filter_before), "%s", before);
    inbox_saved_filter[0] = '\0';
    inbox_selected = inbox_scroll = 0;
    rebuild_inbox_view();
}

static void saved_filter_menu(sqlite3 *db)
{
    static const char *const choices[] = {"Aplicar filtro salvo", "Salvar filtros atuais", "Excluir filtro salvo", "Listar filtros salvos", "Limpar filtros"};
    char name[256] = {0};
    int action = ui_numbered_menu(_("FILTROS SALVOS"), choices, 5);
    if (action < 0) return;
    if (action == 3) {
        char names[128][256] = {{0}}; size_t count = 0;
        if (storage_feature_list(db, inbox_account, "filter", names, 128, &count) == 0)
            show_feature_names(_("SAVED FILTERS"), names, count);
        return;
    }
    if (action == 4) {
        inbox_filter_from[0] = inbox_filter_subject[0] = inbox_filter_after[0] = inbox_filter_before[0] = '\0';
        inbox_saved_filter[0] = '\0';
        inbox_selected = inbox_scroll = 0;
        rebuild_inbox_view();
        return;
    }
    if (ui_prompt(_("Saved filter name"), name, sizeof(name)) != 0 || name[0] == '\0') return;
    if (action == 1) {
        if (!inbox_filter_from[0] && !inbox_filter_subject[0] && !inbox_filter_after[0] && !inbox_filter_before[0]) {
            draw_notice(LINES - 2, _("Set at least one advanced filter before saving."));
            refresh(); (void)getch(); return;
        }
        if (storage_feature_save(db, inbox_account, "filter", name,
                inbox_filter_from, inbox_filter_subject, inbox_filter_after, inbox_filter_before) == 0)
            draw_notice(LINES - 2, _("Filter saved."));
        else draw_notice(LINES - 2, _("Could not save the filter."));
        refresh(); (void)getch(); return;
    }
    if (action == 2) {
        if (storage_feature_delete(db, inbox_account, "filter", name) == 0)
            draw_notice(LINES - 2, _("Filter deleted."));
        else draw_notice(LINES - 2, _("Saved filter not found."));
        refresh(); (void)getch(); return;
    }
    char from[256] = {0}, subject[256] = {0}, after[16] = {0}, before[16] = {0};
    if (storage_feature_load(db, inbox_account, "filter", name,
            from, sizeof(from), subject, sizeof(subject), after, sizeof(after), before, sizeof(before)) != 0) {
        draw_notice(LINES - 2, _("Saved filter not found.")); refresh(); (void)getch(); return;
    }
    (void)snprintf(inbox_filter_from, sizeof(inbox_filter_from), "%s", from);
    (void)snprintf(inbox_filter_subject, sizeof(inbox_filter_subject), "%s", subject);
    (void)snprintf(inbox_filter_after, sizeof(inbox_filter_after), "%s", after);
    (void)snprintf(inbox_filter_before, sizeof(inbox_filter_before), "%s", before);
    (void)snprintf(inbox_saved_filter, sizeof(inbox_saved_filter), "%s", name);
    inbox_selected = inbox_scroll = 0;
    rebuild_inbox_view();
}

static void batch_visible_messages(sqlite3 *db, MailSession *session)
{
    if (session->offline) {
        draw_notice(LINES - 2, _("Esta operação exige conexão; o modo offline continua sem rede."));
        refresh(); (void)getch();
        return;
    }
    if (inbox_sync_is_active() || inbox_search_is_active() || inbox_action_is_active()) {
        draw_notice(LINES - 2, _("Aguarde a operação atual terminar antes de alterar mensagens."));
        refresh(); (void)getch();
        return;
    }
    static const char *const choices[] = {"Marcar como lida", "Marcar como não lida", "Sinalizar", "Remover sinalização", "Arquivar", "Excluir"};
    int selected_action = ui_numbered_menu(_("AÇÃO EM LOTE"), choices, 6);
    if (selected_action < 0) return;
    MailMessageAction action;
    int remove_items = 0;
    if (selected_action == 0) action = MAIL_ACTION_MARK_READ;
    else if (selected_action == 1) action = MAIL_ACTION_MARK_UNREAD;
    else if (selected_action == 2) action = MAIL_ACTION_STAR;
    else if (selected_action == 3) action = MAIL_ACTION_UNSTAR;
    else if (selected_action == 4) action = MAIL_ACTION_ARCHIVE, remove_items = 1;
    else action = MAIL_ACTION_DELETE, remove_items = 1;
    int threaded = inbox_threaded;
    inbox_threaded = 0;
    rebuild_inbox_view();
    size_t count = inbox_visible_count;
    if (count == 0) { inbox_threaded = threaded; return; }
    char confirmation[128];
    (void)snprintf(confirmation, sizeof(confirmation), _("Apply this action to %zu visible messages? Press Y to confirm."), count);
    draw_notice(LINES - 2, confirmation); refresh(); timeout(-1);
    int answer = getch(); timeout(1000);
    if (answer != 'y' && answer != 'Y' && answer != 's' && answer != 'S') {
        inbox_threaded = threaded; rebuild_inbox_view(); return;
    }
    unsigned long uids[MAILCLI_INBOX_LIMIT];
    size_t uid_count = count;
    for (size_t i = 0; i < count; ++i)
        uids[i] = inbox_messages[inbox_visible_messages[i]].uid;
    if (session_refresh_token(db, session) != 0) {
        inbox_threaded = threaded;
        rebuild_inbox_view();
        draw_notice(LINES - 2, _("Não foi possível renovar a sessão da conta."));
        refresh(); (void)getch(); return;
    }
    if (start_inbox_action(session, uids, uid_count, action, remove_items) != 0) {
        inbox_threaded = threaded;
        rebuild_inbox_view();
        draw_notice(LINES - 2, _("Não foi possível iniciar a ação em lote."));
        refresh(); (void)getch(); return;
    }
    inbox_threaded = threaded;
    inbox_selected = inbox_scroll = 0;
    rebuild_inbox_view();
}

static void template_menu(sqlite3 *db, MailSession *session)
{
    if (session->offline) {
        draw_notice(LINES - 2, _("Esta operação exige conexão; o modo offline continua sem rede."));
        refresh(); (void)getch();
        return;
    }
    static const char *const choices[] = {"Escrever usando um modelo", "Salvar rascunho como modelo", "Excluir modelo", "Listar modelos"};
    char name[256] = {0};
    int action = ui_numbered_menu(_("MODELOS"), choices, 4);
    if (action < 0) return;
    if (action == 3) {
        char names[128][256] = {{0}}; size_t count = 0;
        if (storage_feature_list(db, session->email, "template", names, 128, &count) == 0)
            show_feature_names(_("TEMPLATES"), names, count);
        return;
    }
    if (ui_prompt(_("Template name"), name, sizeof(name)) != 0 || name[0] == '\0') return;
    if (action == 2) {
        draw_notice(LINES - 2, storage_feature_delete(db, session->email, "template", name) == 0
            ? _("Template deleted.") : _("Saved template not found."));
        refresh(); (void)getch(); return;
    }
    if (action == 0) {
        char subject[513] = {0}, body[8193] = {0}, empty3[2], empty4[2];
        if (storage_feature_load(db, session->email, "template", name, subject, sizeof(subject),
                body, sizeof(body), empty3, sizeof(empty3), empty4, sizeof(empty4)) != 0) {
            draw_notice(LINES - 2, _("Saved template not found.")); refresh(); (void)getch(); return;
        }
        compose_message(db, &session->account, session->smtp_username, session->secret,
            session->oauth2, NULL, subject, body, NULL);
        secure_clear(body, sizeof(body));
        return;
    }
    char recipient[256] = {0}, subject[513] = {0}, body[8193] = {0};
    char reply_id[256] = {0}, attachment[512] = {0};
    if (storage_draft_load(db, session->email, recipient, sizeof(recipient), subject, sizeof(subject),
            body, sizeof(body), reply_id, sizeof(reply_id), attachment, sizeof(attachment)) != 0 ||
        (!subject[0] && !body[0])) {
        draw_notice(LINES - 2, _("Save a draft first, then save it as a template.")); refresh(); (void)getch(); return;
    }
    int saved = storage_feature_save(db, session->email, "template", name, subject, body, "", "");
    draw_notice(LINES - 2, saved == 0 ? _("Template saved from the draft.") : _("Could not save the template."));
    refresh(); (void)getch();
    secure_clear(body, sizeof(body));
}

static void signature_menu(sqlite3 *db, MailSession *session)
{
    static const char *const choices[] = {"Ver assinatura atual", "Definir assinatura", "Remover assinatura"};
    int action = ui_numbered_menu(_("ASSINATURA"), choices, 3);
    if (action < 0) return;
    if (action == 0) {
        char signature[2048] = {0}, unused1[2] = {0}, unused2[2] = {0}, unused3[2] = {0};
        if (storage_feature_load(db, session->email, "signature", "default", signature, sizeof(signature),
                unused1, sizeof(unused1), unused2, sizeof(unused2), unused3, sizeof(unused3)) != 0) {
            draw_notice(LINES - 2, _("Nenhuma assinatura configurada.")); refresh(); (void)getch(); return;
        }
        char lines[128][256] = {{0}};
        size_t count = 0;
        const char *start = signature;
        while (*start && count < 128) {
            const char *end = strchr(start, '\n');
            size_t length = end ? (size_t)(end - start) : strlen(start);
            if (length > sizeof(lines[count]) - 1) length = sizeof(lines[count]) - 1;
            memcpy(lines[count], start, length);
            count++;
            start = end ? end + 1 : start + length;
        }
        show_feature_names(_("ASSINATURA ATUAL"), lines, count);
        secure_clear(signature, sizeof(signature));
        return;
    }
    if (action == 1) {
        char signature[2048] = {0};
        if (ui_prompt(_("Nova assinatura (uma linha)"), signature, sizeof(signature)) != 0 || signature[0] == '\0') {
            secure_clear(signature, sizeof(signature));
            return;
        }
        int saved = storage_feature_save(db, session->email, "signature", "default", signature, "", "", "");
        draw_notice(LINES - 2, saved == 0 ? _("Assinatura salva.") : _("Não foi possível salvar a assinatura."));
        refresh(); (void)getch();
        secure_clear(signature, sizeof(signature));
        return;
    }
    draw_notice(LINES - 2, storage_feature_delete(db, session->email, "signature", "default") == 0
        ? _("Assinatura removida.") : _("Nenhuma assinatura configurada."));
    refresh(); (void)getch();
}

static void run_due_scheduled_sends(sqlite3 *db, MailSession *session)
{
    static time_t next_check;
    time_t now = time(NULL);
    if (!session->active || session->offline || now < next_check) return;
    next_check = now + 30;
    if (inbox_action_is_active()) return;
    (void)pthread_mutex_lock(&smtp_send_task.mutex);
    int send_active = smtp_send_task.active;
    (void)pthread_mutex_unlock(&smtp_send_task.mutex);
    if (send_active) return;
    char names[128][256] = {{0}}; size_t count = 0;
    if (storage_feature_list(db, session->email, "schedule", names, 128, &count) != 0) return;
    for (size_t i = 0; i < count; ++i) {
        char *end = NULL;
        long long when = strtoll(names[i], &end, 10);
        if (end == names[i] || when > (long long)now) continue;
        char recipient[256] = {0}, subject[513] = {0}, body[8193] = {0}, attachment[512] = {0}, error[256] = {0};
        if (storage_feature_load(db, session->email, "schedule", names[i], recipient, sizeof(recipient),
                subject, sizeof(subject), body, sizeof(body), attachment, sizeof(attachment)) != 0) continue;
        if (session_refresh_token(db, session) == 0 && smtp_send_background(
                db, &session->account, session->smtp_username, session->secret,
                session->oauth2, recipient, subject, body, NULL,
                attachment[0] ? attachment : NULL, names[i], error, sizeof(error)) > 0) {
            secure_clear(body, sizeof(body));
            break;
        }
        secure_clear(body, sizeof(body));
    }
}

static time_t parse_ui_datetime(const char *text)
{
    struct tm parsed = {0};
    char *end = strptime(text, "%Y-%m-%d %H:%M", &parsed);
    if (!end || *end) return (time_t)-1;
    parsed.tm_isdst = -1;
    return mktime(&parsed);
}

static void scheduled_menu(sqlite3 *db, MailSession *session)
{
    static const char *const choices[] = {"Listar envios agendados", "Cancelar envio agendado"};
    int action = ui_numbered_menu(_("ENVIOS AGENDADOS"), choices, 2);
    if (action < 0) return;
    char names[128][256] = {{0}}; size_t count = 0;
    if (storage_feature_list(db, session->email, "schedule", names, 128, &count) != 0) return;
    if (action == 0) {
        char details[128][256] = {{0}};
        for (size_t i = 0; i < count; ++i) {
            char recipient[256] = {0}, subject[513] = {0}, body[2] = {0}, attachment[2] = {0};
            char *end = NULL;
            long long epoch = strtoll(names[i], &end, 10);
            time_t scheduled = end == names[i] ? (time_t)0 : (time_t)epoch;
            struct tm local;
            char when[32] = "unknown time";
            if (scheduled && localtime_r(&scheduled, &local))
                (void)strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &local);
            if (storage_feature_load(db, session->email, "schedule", names[i], recipient, sizeof(recipient),
                    subject, sizeof(subject), body, sizeof(body), attachment, sizeof(attachment)) == 0)
                (void)snprintf(details[i], sizeof(details[i]), "%.32s · %.48s · %.96s · ID %.32s",
                    when, recipient, subject, names[i]);
            else (void)snprintf(details[i], sizeof(details[i]), "%s · ID %.48s", when, names[i]);
        }
        show_feature_names(_("MENSAGENS AGENDADAS"), details, count);
        return;
    }
    if (action == 1) {
        char id[256] = {0};
        if (ui_prompt(_("Scheduled send ID to cancel"), id, sizeof(id)) != 0) return;
        draw_notice(LINES - 2, storage_feature_delete(db, session->email, "schedule", id) == 0
            ? _("Scheduled send cancelled.") : _("Scheduled send not found."));
        refresh(); (void)getch(); return;
    }
}

static void encrypted_backup_menu(void)
{
    static const char *const choices[] = {"Exportar cópia cifrada", "Importar cópia cifrada"};
    char path[512] = {0};
    int operation = ui_numbered_menu(_("CÓPIA DE SEGURANÇA CIFRADA"), choices, 2);
    if (operation < 0) return;
    if (ui_prompt(_("Backup file path"), path, sizeof(path)) != 0 || path[0] == '\0') return;
    char passphrase[1024] = {0};
    if (prompt_secret(8, _("Backup passphrase: "), passphrase, sizeof(passphrase)) != 0) return;
    MailBackupResult report = {0};
    int result = operation == 0 ? mail_backup_export(active_db, path, passphrase, &report) :
        mail_backup_import(active_db, path, passphrase, &report);
    secure_clear(passphrase, sizeof(passphrase));
    draw_notice(LINES - 2, result != 0 ? report.error : _("Encrypted backup operation completed."));
    refresh(); (void)getch();
}

static int write_export_file(const char *path, const char *format)
{
    int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
        S_IRUSR | S_IWUSR);
    if (descriptor < 0) return -1;
    FILE *file = fdopen(descriptor, "w");
    if (file == NULL) { (void)close(descriptor); (void)unlink(path); return -1; }
    int ok = 1;
    if (strcmp(format, "csv") == 0) {
        if (fputs("uid,read,starred,date,from,subject,body,body_availability\n", file) < 0) ok = 0;
        for (size_t i = 0; ok && i < inbox_visible_count; ++i) {
            const MailMessage *m = &inbox_messages[inbox_visible_messages[i]];
            if (fprintf(file, "%lu,%s,%s,", m->uid, m->is_read ? "true" : "false",
                    m->is_starred ? "true" : "false") < 0) ok = 0;
            const char *fields[] = {m->date, m->from, m->subject, m->body,
                mail_application_body_availability(m)};
            for (size_t j = 0; ok && j < 5; ++j) {
                if (fputc('"', file) == EOF) { ok = 0; break; }
                for (const char *p = fields[j]; *p; ++p) {
                    if (*p == '"' && fputc('"', file) == EOF) { ok = 0; break; }
                    if (fputc(*p, file) == EOF) { ok = 0; break; }
                }
                if (fputc('"', file) == EOF || fputc(j == 4 ? '\n' : ',', file) == EOF) ok = 0;
            }
        }
    } else {
        struct json_object *array = json_object_new_array();
        if (array == NULL) ok = 0;
        for (size_t i = 0; ok && i < inbox_visible_count; ++i) {
            const MailMessage *m = &inbox_messages[inbox_visible_messages[i]];
            struct json_object *item = json_object_new_object();
            if (item == NULL) { ok = 0; break; }
            json_object_object_add(item, "uid", json_object_new_uint64(m->uid));
            json_object_object_add(item, "read", json_object_new_boolean(m->is_read));
            json_object_object_add(item, "starred", json_object_new_boolean(m->is_starred));
            json_object_object_add(item, "date", json_object_new_string(m->date));
            json_object_object_add(item, "from", json_object_new_string(m->from));
            json_object_object_add(item, "subject", json_object_new_string(m->subject));
            json_object_object_add(item, "body", json_object_new_string(m->body));
            json_object_object_add(item, "body_availability",
                json_object_new_string(mail_application_body_availability(m)));
            json_object_object_add(item, "cached_body_bytes", json_object_new_int((int)strlen(m->body)));
            json_object_object_add(item, "cache_body_limit", json_object_new_int(MAILCLI_MESSAGE_BODY_LIMIT - 1));
            json_object_array_add(array, item);
        }
        if (ok && fputs(json_object_to_json_string_ext(array, JSON_C_TO_STRING_PRETTY), file) < 0) ok = 0;
        if (array) json_object_put(array);
    }
    if (fclose(file) != 0) ok = 0;
    if (!ok) (void)unlink(path);
    return ok ? 0 : -1;
}

static void export_menu(sqlite3 *db, MailSession *session)
{
    char format[16] = {0}, path[512] = {0};
    if (ui_prompt(_("Export visible messages: csv, json, or eml"), format, sizeof(format)) != 0) return;
    if (strcmp(format, "eml") == 0) {
        if (inbox_visible_count == 0 || inbox_selected >= inbox_visible_count) return;
        const MailMessage *message = &inbox_messages[inbox_visible_messages[inbox_selected]];
        const char *home = getenv("HOME");
        if (home) (void)snprintf(path, sizeof(path), "%s/Downloads", home);
        if (prompt_value_at(LINES - 3, 2, _("Existing folder for EML export"), NULL,
                path[0] ? path : NULL, path, sizeof(path)) != 0 || path[0] == '\0') return;
        if (session_refresh_token(db, session) == 0 &&
            start_eml_export(session, message->uid, inbox_mailbox, path) == 0) return;
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("Could not start the EML export. Check the session or wait for the current export to finish."));
        inbox_notice_until = time(NULL) + 8;
        return;
    }
    if (strcmp(format, "csv") != 0 && strcmp(format, "json") != 0) {
        draw_notice(LINES - 2, _("Choose csv, json, or eml.")); refresh(); (void)getch(); return;
    }
    if (ui_prompt(_("New output file path (existing files are not overwritten)"), path, sizeof(path)) != 0 || path[0] == '\0') return;
    if (write_export_file(path, format) == 0)
        (void)snprintf(inbox_notice, sizeof(inbox_notice), _("Exported %zu visible messages to %s."), inbox_visible_count, path);
    else (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s", _("Could not create the export file."));
    inbox_notice_until = time(NULL) + 8;
}

static void open_tools_menu(sqlite3 *db, MailSession *session)
{
    static const char *const choices[] = {"Filtros avançados e salvos", "Ações em lote nas mensagens visíveis",
        "Exportar mensagens", "Assinatura de envio", "Modelos de mensagem", "Envios agendados", "Cópia cifrada da conta"};
    int choice = ui_numbered_menu(_("MAIS RECURSOS"), choices, 7);
    if (choice < 0) return;
    switch (choice) {
    case 0: {
        static const char *const filter_choices[] = {"Definir filtros avançados", "Gerenciar filtros salvos", "Limpar todos os filtros"};
        int action = ui_numbered_menu(_("FILTROS"), filter_choices, 3);
        if (action == 0) advanced_filter_dialog();
        else if (action == 1) saved_filter_menu(db);
        else if (action == 2) {
            inbox_filter_from[0] = inbox_filter_subject[0] = inbox_filter_after[0] = inbox_filter_before[0] = '\0';
            inbox_saved_filter[0] = '\0'; inbox_search[0] = '\0';
            inbox_selected = inbox_scroll = 0; rebuild_inbox_view();
        }
        break;
    }
    case 1: batch_visible_messages(db, session); break;
    case 2: export_menu(db, session); break;
    case 3: signature_menu(db, session); break;
    case 4: template_menu(db, session); break;
    case 5: scheduled_menu(db, session); break;
    case 6: encrypted_backup_menu(); break;
    default: break;
    }
}

static int mailbox_matches_nav(int nav, const char *mailbox)
{
    const char *name = strrchr(mailbox, '/');
    if (name == NULL) name = strrchr(mailbox, '.');
    name = name == NULL ? mailbox : name + 1;
    switch (nav) {
    case NAV_INBOX: return strcasecmp(name, "INBOX") == 0;
    case NAV_STARRED: return strcasestr(name, "starred") != NULL || strcasestr(name, "sinalizado") != NULL;
    case NAV_SENT: return strcasestr(name, "sent") != NULL || strcasestr(name, "enviado") != NULL || strcasestr(name, "outbox") != NULL;
    case NAV_DRAFTS: return strcasestr(name, "draft") != NULL || strcasestr(name, "rascunho") != NULL;
    case NAV_SNOOZED: return strcasestr(name, "snooz") != NULL || strcasestr(name, "adiad") != NULL;
    case NAV_PURCHASES: return strcasestr(name, "purchase") != NULL || strcasestr(name, "compra") != NULL;
    case NAV_IMPORTANT: return strcasestr(name, "important") != NULL || strcasestr(name, "importante") != NULL;
    case NAV_SCHEDULED: return strcasestr(name, "scheduled") != NULL || strcasestr(name, "programad") != NULL;
    case NAV_ALL_MAIL: return strcasestr(name, "all mail") != NULL || strcasestr(name, "todos os e-mails") != NULL || strcasestr(name, "allmail") != NULL;
    case NAV_SPAM: return strcasestr(name, "spam") != NULL || strcasestr(name, "junk") != NULL || strcasestr(name, "lixo eletrônico") != NULL;
    case NAV_TRASH: return strcasestr(name, "trash") != NULL || strcasestr(name, "deleted") != NULL || strcasestr(name, "lixeira") != NULL;
    default: return 0;
    }
}

static void activate_sidebar_item(sqlite3 *db, MailSession *session, int nav)
{
    const char *gmail_mailboxes[NAV_COUNT] = {
        "INBOX", "[Gmail]/Starred", NULL, "[Gmail]/Sent Mail", "[Gmail]/Drafts",
        NULL, "[Gmail]/Important", NULL, "[Gmail]/All Mail", "[Gmail]/Spam", "[Gmail]/Trash"
    };
    const char *target = NULL;
    if (nav < 0 || nav >= NAV_COUNT) return;
    if (inbox_action_is_active()) {
        (void)snprintf(inbox_notice, sizeof(inbox_notice), "%s",
            _("Aguarde a alteração de mensagem terminar antes de navegar."));
        inbox_notice_until = time(NULL) + 4;
        return;
    }
    sidebar_selected = nav;
    inbox_remote_search = 0;
    inbox_unread_only = 0;
    inbox_starred_only = 0;
    if (nav == NAV_PURCHASES) {
        select_mailbox(db, session, "INBOX");
        inbox_category = MAIL_CATEGORY_PURCHASES;
        inbox_selected = inbox_scroll = 0;
        rebuild_inbox_view();
        return;
    }
    if (nav == NAV_STARRED) {
        if (session->account.provider == MAIL_PROVIDER_GMAIL)
            target = gmail_mailboxes[nav];
        else for (size_t i = 0; i < known_mailbox_count; ++i) {
            if (mailbox_matches_nav(nav, known_mailboxes[i])) { target = known_mailboxes[i]; break; }
        }
        if (target != NULL) {
            select_mailbox(db, session, target);
            inbox_all_categories = 1;
            inbox_starred_only = 0;
            rebuild_inbox_view();
            return;
        }
        select_mailbox(db, session, "INBOX");
        inbox_category = MAIL_CATEGORY_PRIMARY;
        inbox_starred_only = 1;
        inbox_selected = inbox_scroll = 0;
        rebuild_inbox_view();
        return;
    }
    if (nav == NAV_INBOX) {
        inbox_category = MAIL_CATEGORY_PRIMARY;
        select_mailbox(db, session, "INBOX");
        rebuild_inbox_view();
        return;
    }
    if (session->account.provider == MAIL_PROVIDER_GMAIL)
        target = gmail_mailboxes[nav];
    else for (size_t i = 0; i < known_mailbox_count; ++i) {
        if (mailbox_matches_nav(nav, known_mailboxes[i])) { target = known_mailboxes[i]; break; }
    }
    if (target != NULL) {
        select_mailbox(db, session, target);
        return;
    }
    if (nav == NAV_DRAFTS && storage_draft_load(db, session->email,
            (char[256]){0}, 256, (char[513]){0}, 513, (char[8193]){0}, 8193,
            (char[256]){0}, 256, (char[512]){0}, 512) == 0) {
        if (session->offline) {
            draw_notice(LINES - 2, _("Esta operação exige conexão; o modo offline continua sem rede."));
            refresh(); (void)getch();
            return;
        }
        compose_message(db, &session->account, session->smtp_username,
            session->secret, session->oauth2, NULL, NULL, NULL, NULL);
        return;
    }
    (void)snprintf(inbox_notice, sizeof(inbox_notice), _("Use F para carregar pastas; ‘%.30s’ não está disponível."), _(sidebar_names[nav]));
    inbox_notice_until = time(NULL) + 5;
}

static int handle_mouse_event(MailSession *session, sqlite3 *db, int rows, int cols)
{
    MEVENT event;
    if (getmouse(&event) != OK) return 0;
    int clicked = (event.bstate & (BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED)) != 0;
    int double_clicked = (event.bstate & BUTTON1_DOUBLE_CLICKED) != 0;
    if (!clicked) {
        if ((event.bstate & BUTTON4_PRESSED) && session->active && inbox_selected > 0) {
            inbox_selected--;
            if (inbox_selected < inbox_scroll) inbox_scroll = inbox_selected;
        } else if ((event.bstate & BUTTON5_PRESSED) && session->active && inbox_visible_count > 0) {
            if (inbox_selected + 1 < inbox_visible_count) inbox_selected++;
            size_t visible = rows > 8 ? (size_t)(rows - 8) : 1;
            if (inbox_selected >= inbox_scroll + visible)
                inbox_scroll = inbox_selected - visible + 1;
        }
        return 1;
    }
    if (!session->active) {
        if (event.y >= 6 && (size_t)(event.y - 6) + account_scroll < registered_account_count) {
            account_selected = account_scroll + (size_t)(event.y - 6);
            if (double_clicked) (void)start_session(db, registered_accounts[account_selected], session, 0);
        }
        return 1;
    }
    int sidebar = sidebar_width(rows, cols);
    if (sidebar != 0 && event.x < sidebar) {
        for (int nav = 0; nav < NAV_COUNT; ++nav)
            if (event.y == sidebar_nav_row(nav, rows)) {
                activate_sidebar_item(db, session, nav);
                return 1;
            }
        if (event.y == sidebar_add_row(rows)) {
            int count = (int)registered_account_count;
            account_form(db, &count);
            (void)refresh_account_list(db);
        }
        return 1;
    }
    int content_x = sidebar != 0 ? sidebar + 2 : 2;
    if (event.y == 4 && event.x >= content_x) {
        int column = content_x;
        for (int category = MAIL_CATEGORY_PRIMARY; category <= MAIL_CATEGORY_PURCHASES; ++category) {
            char tab[96];
            (void)snprintf(tab, sizeof(tab), category == (int)inbox_category
                ? "[%d %s %zu] " : " %d %s %zu  ", category + 1, _(category_names[category]), inbox_category_counts[category]);
            int width = utf8_columns(tab);
            if (column + width > cols - 2) break;
            if (event.x >= column && event.x < column + width) {
                inbox_category = (MailCategory)category;
                inbox_all_categories = 0;
                sidebar_selected = category == MAIL_CATEGORY_PURCHASES ? NAV_PURCHASES : NAV_INBOX;
                inbox_selected = inbox_scroll = 0;
                rebuild_inbox_view();
                return 1;
            }
            column += width + 1;
        }
    }
    if (event.y >= 6 && event.y < rows - 2 && inbox_visible_count > 0) {
        size_t visible = rows > 9 ? (size_t)(rows - 9) : 1;
        size_t offset = (size_t)(event.y - 6);
        size_t index = inbox_scroll + offset;
        if (offset < visible && index < inbox_visible_count) {
            inbox_selected = index;
            if (double_clicked)
                show_message(db, session, &inbox_messages[inbox_visible_messages[inbox_selected]]);
        }
    }
    return 1;
}

int ui_run(void)
{
    int key;
    int rows;
    int cols;
    bool running = true;
    time_t next_background_sync = time(NULL) + 120;
    sqlite3 *db = NULL;
    int account_count = 0;
    const char *db_path;
    MailSession session = {0};

    (void)setlocale(LC_ALL, "");
    if (MB_CUR_MAX == 1) (void)setlocale(LC_ALL, "C.UTF-8");
    load_tui_keybindings();
    (void)umask(0077);
    db_path = storage_default_path();
    if (db_path == NULL) return 1;
    if (storage_open(&db, db_path) != 0) {
        fprintf(stderr, "%s\n", storage_last_error());
        return 1;
    }
    if (storage_account_count(db, &account_count) != 0 ||
        refresh_account_list(db) != 0) {
        if (db != NULL) sqlite3_close(db);
        return 1;
    }
    active_db = db;
    if (initscr() == NULL) {
        sqlite3_close(db);
        return 1;
    }
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    timeout(1000);
    curs_set(0);
    (void)mousemask(ALL_MOUSE_EVENTS | REPORT_MOUSE_POSITION, NULL);
    mouseinterval(250);
    init_ui_theme();

    while (running) {
        timeout(1000);
        poll_inbox_sync(db, session.active ? &session : NULL);
        poll_inbox_search(session.active ? &session : NULL);
        poll_inbox_action(db, session.active ? &session : NULL);
        poll_mailbox_list(db, session.active ? &session : NULL);
        poll_eml_export();
        poll_smtp_send(db);
        getmaxyx(stdscr, rows, cols);
        if (session.active) draw_screen(rows, cols, account_count);
        else draw_login_screen(rows, cols);
        key = getch();
        if (key == 'h' || key == 'H') {
            show_tui_help(session.active);
            continue;
        }
        if (session.active && !session.offline && !inbox_remote_search &&
            !inbox_search_is_active() && !inbox_action_is_active() &&
            time(NULL) >= next_background_sync) {
            next_background_sync = time(NULL) + 120;
            update_inbox(db, &session);
            continue;
        }
        if (session.active) run_due_scheduled_sends(db, &session);
        if (key == KEY_MOUSE) {
            (void)handle_mouse_event(&session, db, rows, cols);
            account_count = (int)registered_account_count;
        } else if (tui_key_pressed(key, 0) || key == 3) {
            running = false;
        } else if (!session.active) {
            if ((key == KEY_DOWN || key == 'j') && registered_account_count > 0 &&
                account_selected + 1 < registered_account_count) account_selected++;
            else if ((key == KEY_UP || key == 'k') && account_selected > 0) account_selected--;
            else if (tui_key_pressed(key, 1)) {
                account_form(db, &account_count);
                (void)refresh_account_list(db);
            } else if ((key == KEY_ENTER || key == '\n' || key == '\r' || tui_key_pressed(key, 3)) &&
                       registered_account_count > 0) {
                (void)start_session(db, registered_accounts[account_selected], &session, 0);
            } else if ((key == 'o' || key == 'O') && registered_account_count > 0) {
                (void)start_session(db, registered_accounts[account_selected], &session, 1);
            }
        } else if (tui_key_pressed(key, 2)) {
            stop_inbox_sync();
            stop_inbox_search();
            stop_inbox_action();
            stop_mailbox_list();
            clear_session(&session);
            secure_clear(inbox_messages, sizeof(inbox_messages));
            inbox_loaded = 0;
            inbox_is_cache = 0;
            inbox_offline_mode = 0;
            inbox_offline_empty = 0;
            inbox_message_count = 0;
            inbox_account[0] = '\0';
            inbox_search[0] = '\0';
            inbox_remote_search = 0;
            inbox_visible_count = 0;
            inbox_uidvalidity = 0;
            inbox_notice[0] = '\0';
            inbox_sync_error[0] = '\0';
            inbox_notice_until = 0;
            known_mailbox_count = 0;
        } else if (tui_key_pressed(key, 1)) {
            account_form(db, &account_count);
            (void)refresh_account_list(db);
        } else if (tui_key_pressed(key, 3)) {
            if (session.offline) {
                draw_notice(LINES - 2, _("Esta operação exige conexão; o modo offline continua sem rede."));
                refresh(); (void)getch();
            } else if (inbox_remote_search) search_remote_mailbox(db, &session);
            else update_inbox(db, &session);
        } else if (tui_key_pressed(key, 5)) {
            activate_sidebar_item(db, &session, NAV_INBOX);
        } else if (tui_key_pressed(key, 6)) {
            activate_sidebar_item(db, &session, NAV_PURCHASES);
        } else if (tui_key_pressed(key, 7)) {
            choose_mailbox(db, &session);
        } else if (tui_key_pressed(key, 8)) {
            inbox_unread_only = !inbox_unread_only;
            inbox_selected = inbox_scroll = 0;
            rebuild_inbox_view();
        } else if (tui_key_pressed(key, 9)) {
            inbox_starred_only = !inbox_starred_only;
            inbox_selected = inbox_scroll = 0;
            rebuild_inbox_view();
        } else if (key >= '1' && key <= '6' && strcasecmp(inbox_mailbox, "INBOX") == 0) {
            inbox_category = (MailCategory)(key - '1');
            inbox_all_categories = 0;
            sidebar_selected = inbox_category == MAIL_CATEGORY_PURCHASES ? NAV_PURCHASES : NAV_INBOX;
            inbox_selected = inbox_scroll = 0;
            rebuild_inbox_view();
        } else if (tui_key_pressed(key, 4)) {
            if (session_refresh_token(db, &session) == 0)
                compose_message(db, &session.account, session.smtp_username,
                                session.secret, session.oauth2, NULL, NULL, NULL, NULL);
            else { refresh(); (void)getch(); }
        } else if ((key == 'r' || key == 'R') && inbox_visible_count > 0) {
            const MailMessage *selected = &inbox_messages[inbox_visible_messages[inbox_selected]];
            act_on_selected_message(db, &session,
                selected->is_read ? MAIL_ACTION_MARK_UNREAD : MAIL_ACTION_MARK_READ);
        } else if (key == '*' && inbox_visible_count > 0) {
            const MailMessage *selected = &inbox_messages[inbox_visible_messages[inbox_selected]];
            act_on_selected_message(db, &session,
                selected->is_starred ? MAIL_ACTION_UNSTAR : MAIL_ACTION_STAR);
        } else if (tui_key_pressed(key, 10) && inbox_visible_count > 0) {
            act_on_selected_message(db, &session, MAIL_ACTION_DELETE);
        } else if (tui_key_pressed(key, 11) && inbox_visible_count > 0) {
            act_on_selected_message(db, &session, MAIL_ACTION_ARCHIVE);
        } else if (tui_key_pressed(key, 12)) {
            char query[sizeof(inbox_search)] = {0};
            int column = COLS >= 100 ? COLS / 4 + 2 : 2;
            (void)snprintf(query, sizeof(query), "%s", inbox_search);
            int search_result = prompt_value_at(8, column,
                _("Buscar remetente, assunto ou texto (vazio remove filtro)"), NULL,
                NULL, query, sizeof(query));
            if (search_result != -2) {
                if (search_result == 1) query[0] = '\0';
                (void)snprintf(inbox_search, sizeof(inbox_search), "%s", query);
                inbox_remote_search = 0;
                inbox_selected = 0;
                inbox_scroll = 0;
                rebuild_inbox_view();
            }
        } else if (key == 'g' || key == 'G') {
            search_remote_mailbox(db, &session);
        } else if (tui_key_pressed(key, 13) && inbox_visible_count > 0) {
            snooze_selected_message(db, &session);
        } else if (tui_key_pressed(key, 14)) {
            inbox_threaded = !inbox_threaded;
            inbox_selected = inbox_scroll = 0;
            rebuild_inbox_view();
        } else if (tui_key_pressed(key, 15)) {
            open_tools_menu(db, &session);
        } else if ((key == KEY_DOWN || key == 'j') && inbox_visible_count > 0) {
            if (inbox_selected + 1 < inbox_visible_count) {
                inbox_selected++;
                size_t visible = LINES > 8 ? (size_t)(LINES - 8) : 1;
                if (inbox_selected >= inbox_scroll + visible)
                    inbox_scroll = inbox_selected - visible + 1;
            }
        } else if ((key == KEY_UP || key == 'k') && inbox_selected > 0) {
            inbox_selected--;
            if (inbox_selected < inbox_scroll) inbox_scroll = inbox_selected;
        } else if ((key == KEY_ENTER || key == '\n' || key == '\r') && inbox_visible_count > 0) {
            show_message(db, &session,
                &inbox_messages[inbox_visible_messages[inbox_selected]]);
        } else if (key == KEY_F(1)) {
            char help_line[512];
            (void)snprintf(help_line, sizeof(help_line), _("%c busca local · G busca no servidor · %c não lidas · %c sinalizadas · %c exclui · %c arquiva · %c adia · %c conversas · %c recursos · %c atualiza · %c escreve · %c troca · %c sai"),
                tui_keys[12], tui_keys[8], tui_keys[9], tui_keys[10], tui_keys[11],
                tui_keys[13], tui_keys[14], tui_keys[15], tui_keys[3], tui_keys[4], tui_keys[2], tui_keys[0]);
            draw_notice(LINES - 1, help_line);
            refresh();
            (void)getch();
        }
    }
    stop_inbox_sync();
    stop_inbox_search();
    stop_inbox_action();
    stop_mailbox_list();
    stop_eml_export();
    stop_message_fetch();
    stop_attachment_download();
    stop_smtp_send(db);
    (void)mail_tasks_shutdown();
    endwin();
    clear_session(&session);
    secure_clear(inbox_messages, sizeof(inbox_messages));
    active_db = NULL;
    oauth_clear_session_cache();
    sqlite3_close(db);
    return 0;
}
