#include "network.h"

#include <curl/curl.h>
#include <glib.h>
#include <libxml/HTMLparser.h>
#include <libxml/tree.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <openssl/rand.h>
#include <pthread.h>

#include "network_internal.h"

void copy_header_value(const char *raw, size_t header_length, const char *wanted,
                              char *output, size_t capacity)
{
    size_t wanted_length = strlen(wanted);
    const char *line = raw;
    int collecting = 0;
    output[0] = '\0';
    while ((size_t)(line - raw) < header_length) {
        const char *end = strstr(line, "\n");
        size_t length = end ? (size_t)(end - line) : header_length - (size_t)(line - raw);
        if (length && line[length - 1] == '\r') length--;
        if (length == 0) break;
        if ((size_t)(line - raw) + length < header_length && (line[0] == ' ' || line[0] == '\t')) {
            if (collecting) {
                size_t have = strlen(output);
                if (have + length + 1 < capacity) {
                    output[have++] = ' ';
                    for (size_t i = 0; i < length; ++i) {
                        unsigned char ch = (unsigned char)line[i];
                        output[have + i] = (ch >= 0x20 && ch != 0x7f) ? (char)ch : ' ';
                    }
                    output[have + length] = '\0';
                }
            }
        } else if (length > wanted_length && strncasecmp(line, wanted, wanted_length) == 0 && line[wanted_length] == ':') {
            collecting = 1;
            const char *value = line + wanted_length + 1;
            while (*value == ' ' || *value == '\t') value++;
            size_t value_length = length - (size_t)(value - line);
            if (value_length >= capacity) value_length = capacity - 1;
            for (size_t i = 0; i < value_length; ++i) {
                unsigned char ch = (unsigned char)value[i];
                output[i] = (ch >= 0x20 && ch != 0x7f) ? (char)ch : ' ';
            }
            output[value_length] = '\0';
        } else collecting = 0;
        if (!end) break;
        line = end + 1;
    }
}

static int hex_value(unsigned char ch);
static size_t decode_base64(const char *input, size_t length, char *output, size_t capacity);

static size_t decode_header_q(const char *input, size_t length, char *output, size_t capacity)
{
    size_t used = 0;
    for (size_t i = 0; i < length && used + 1 < capacity; ++i) {
        if (input[i] == '_') output[used++] = ' ';
        else if (input[i] == '=' && i + 2 < length) {
            int high = hex_value((unsigned char)input[i + 1]);
            int low = hex_value((unsigned char)input[i + 2]);
            if (high >= 0 && low >= 0) {
                output[used++] = (char)((high << 4) | low);
                i += 2;
            } else output[used++] = input[i];
        } else output[used++] = input[i];
    }
    output[used] = '\0';
    return used;
}

static void append_header_text(char *output, size_t capacity, size_t *used,
                               const char *text, size_t length)
{
    size_t offset = 0;
    while (offset < length && *used + 1 < capacity) {
        gunichar character = g_utf8_get_char_validated(text + offset, (gssize)(length - offset));
        size_t character_length;
        if (character == (gunichar)-1 || character == (gunichar)-2) {
            unsigned char byte = (unsigned char)text[offset++];
            output[(*used)++] = byte >= 0x20 && byte != 0x7f ? (char)byte : ' ';
            continue;
        }
        character_length = (size_t)(g_utf8_next_char(text + offset) - (text + offset));
        if (*used + character_length >= capacity) break;
        if (character < 0x20 || character == 0x7f) output[(*used)++] = ' ';
        else {
            memcpy(output + *used, text + offset, character_length);
            *used += character_length;
        }
        offset += character_length;
    }
    output[*used] = '\0';
}

static void decode_header_words(const char *input, char *output, size_t capacity)
{
    const char *cursor = input;
    size_t used = 0;
    int previous_encoded = 0;
    if (capacity == 0) return;
    output[0] = '\0';
    while (*cursor != '\0' && used + 1 < capacity) {
        const char *marker = strstr(cursor, "=?");
        if (marker == NULL) {
            append_header_text(output, capacity, &used, cursor, strlen(cursor));
            break;
        }
        size_t plain_length = (size_t)(marker - cursor);
        int only_whitespace = 1;
        for (size_t i = 0; i < plain_length; ++i)
            if (cursor[i] != ' ' && cursor[i] != '\t' && cursor[i] != '\r' && cursor[i] != '\n')
                only_whitespace = 0;
        if (!(previous_encoded && only_whitespace))
            append_header_text(output, capacity, &used, cursor, plain_length);

        const char *charset_start = marker + 2;
        const char *charset_end = strchr(charset_start, '?');
        const char *encoding = charset_end ? charset_end + 1 : NULL;
        const char *payload = encoding && encoding[0] && encoding[1] == '?' ? encoding + 2 : NULL;
        const char *word_end = payload ? strstr(payload, "?=") : NULL;
        if (charset_end == NULL || charset_end == charset_start ||
            (size_t)(charset_end - charset_start) >= 64 || payload == NULL || word_end == NULL ||
            (encoding[0] != 'B' && encoding[0] != 'b' && encoding[0] != 'Q' && encoding[0] != 'q')) {
            append_header_text(output, capacity, &used, marker, 2);
            cursor = marker + 2;
            previous_encoded = 0;
            continue;
        }

        char charset[64];
        size_t charset_length = (size_t)(charset_end - charset_start);
        memcpy(charset, charset_start, charset_length);
        charset[charset_length] = '\0';
        unsigned char decoded[2048];
        size_t encoded_length = (size_t)(word_end - payload);
        size_t decoded_length;
        if (encoding[0] == 'B' || encoding[0] == 'b')
            decoded_length = decode_base64(payload, encoded_length, (char *)decoded, sizeof(decoded));
        else
            decoded_length = decode_header_q(payload, encoded_length, (char *)decoded, sizeof(decoded));

        GError *conversion_error = NULL;
        gsize converted_length = 0;
        gchar *converted = g_convert((const gchar *)decoded, (gssize)decoded_length,
                                     "UTF-8", charset, NULL, &converted_length,
                                     &conversion_error);
        if (converted != NULL) {
            append_header_text(output, capacity, &used, converted, converted_length);
            g_free(converted);
        } else if (g_utf8_validate((const gchar *)decoded, (gssize)decoded_length, NULL)) {
            append_header_text(output, capacity, &used, (const char *)decoded, decoded_length);
        } else {
            append_header_text(output, capacity, &used, marker,
                               (size_t)(word_end + 2 - marker));
        }
        if (conversion_error != NULL) g_error_free(conversion_error);
        cursor = word_end + 2;
        previous_encoded = 1;
    }
}

static int base64_value(unsigned char ch)
{
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    if (ch == '+') return 62;
    if (ch == '/') return 63;
    return -1;
}

static size_t decode_base64(const char *input, size_t length, char *output, size_t capacity)
{
    unsigned char quartet[4];
    size_t quartet_size = 0, used = 0;
    if (input == NULL || output == NULL || capacity == 0) return SIZE_MAX;
    for (size_t i = 0; i < length; ++i) {
        unsigned char ch = (unsigned char)input[i];
        if (isspace(ch)) continue;
        if (ch != '=' && base64_value(ch) < 0) return SIZE_MAX;
        quartet[quartet_size++] = ch;
        if (quartet_size == 4) {
            int a = base64_value(quartet[0]), b = base64_value(quartet[1]);
            int c = quartet[2] == '=' ? 0 : base64_value(quartet[2]);
            int d = quartet[3] == '=' ? 0 : base64_value(quartet[3]);
            if (a < 0 || b < 0 || c < 0 || d < 0 || quartet[0] == '=' || quartet[1] == '=' ||
                (quartet[2] == '=' && quartet[3] != '=') ||
                (quartet[2] == '=' && (b & 15) != 0) ||
                (quartet[3] == '=' && quartet[2] != '=' && (c & 3) != 0)) return SIZE_MAX;
            size_t count = quartet[2] == '=' ? 1U : (quartet[3] == '=' ? 2U : 3U);
            if (count > capacity - 1U - used) return SIZE_MAX;
            output[used++] = (char)((a << 2) | (b >> 4));
            if (count > 1U) output[used++] = (char)((b << 4) | (c >> 2));
            if (count > 2U) output[used++] = (char)((c << 6) | d);
            quartet_size = 0;
            if (count != 3U) {
                for (++i; i < length; ++i)
                    if (!isspace((unsigned char)input[i])) return SIZE_MAX;
                break;
            }
        }
    }
    if (quartet_size != 0) return SIZE_MAX;
    output[used] = '\0';
    return used;
}

static int hex_value(unsigned char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    ch = (unsigned char)tolower(ch);
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

static size_t decode_quoted_printable(const char *input, size_t length,
                                      char *output, size_t capacity)
{
    size_t used = 0;
    if (input == NULL || output == NULL || capacity == 0) return SIZE_MAX;
    for (size_t i = 0; i < length; ++i) {
        if (input[i] == '=' && i + 1 < length && input[i + 1] == '\r') {
            i++;
            if (i + 1 < length && input[i + 1] == '\n') i++;
        } else if (input[i] == '=' && i + 1 < length && input[i + 1] == '\n') {
            i++;
        } else if (input[i] == '=' && i + 2 < length) {
            int hi = hex_value((unsigned char)input[i + 1]);
            int lo = hex_value((unsigned char)input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                if (used >= capacity - 1U) return SIZE_MAX;
                output[used++] = (char)((hi << 4) | lo);
                i += 2;
            } else return SIZE_MAX;
        } else if (input[i] == '=') return SIZE_MAX;
        else {
            if (used >= capacity - 1U) return SIZE_MAX;
            output[used++] = input[i];
        }
    }
    output[used] = '\0';
    return used;
}

static size_t decode_transfer(const char *encoding, const char *input, size_t length,
                              char *output, size_t capacity)
{
    if (encoding == NULL || input == NULL || output == NULL || capacity == 0) return SIZE_MAX;
    while (isspace((unsigned char)*encoding)) encoding++;
    if (*encoding == '\0' || strcasecmp(encoding, "7bit") == 0 ||
        strcasecmp(encoding, "8bit") == 0 || strcasecmp(encoding, "binary") == 0) {
        if (length > capacity - 1U) return SIZE_MAX;
        memcpy(output, input, length);
        output[length] = '\0';
        return length;
    }
    if (strcasecmp(encoding, "base64") == 0)
        return decode_base64(input, length, output, capacity);
    if (strcasecmp(encoding, "quoted-printable") == 0)
        return decode_quoted_printable(input, length, output, capacity);
    return SIZE_MAX;
}

/* Some mail generators put Outlook conditional comments in text/plain or
 * entity-escaped HTML text. Remove only those directives, leaving prose and
 * ordinary literal tags alone. */
static size_t conditional_markup_length(const char *text, size_t length, size_t offset)
{
    if (offset + 2 >= length || text[offset] != '<' || text[offset + 1] != '!') return 0;
    const char *start = text + offset;
    if (offset + 5 <= length && memcmp(start, "<!-->", 5) == 0) return 5;
    if (offset + 4 <= length && memcmp(start, "<!--", 4) == 0) {
        const char *content = start + 4;
        while ((size_t)(content - start) < 128 && content < text + length &&
               (*content == ' ' || *content == '\t')) content++;
        int opening = (size_t)(text + length - content) >= 3 &&
            g_ascii_strncasecmp(content, "[if", 3) == 0;
        int closing = (size_t)(text + length - content) >= 6 &&
            g_ascii_strncasecmp(content, "[endif", 6) == 0;
        if (!opening && !closing && (size_t)(text + length - content) >= 5 &&
            memcmp(content, "<![", 3) == 0) {
            content += 2;
            size_t remaining = (size_t)(text + length - content);
            opening = remaining >= 3 && g_ascii_strncasecmp(content, "[if", 3) == 0;
            closing = remaining >= 6 && g_ascii_strncasecmp(content, "[endif", 6) == 0;
        }
        if (opening || closing) {
            const char *end = memchr(content, ']',
                (size_t)(text + length - content) < 128 ?
                    (size_t)(text + length - content) : 128);
            if (end == NULL) return 0;
            end++;
            if (end < text + length && *end == '>') end++;
            if (end + 3 <= text + length && memcmp(end, "-->", 3) == 0) end += 3;
            else if (end + 5 <= text + length && memcmp(end, "<!-->", 5) == 0) end += 5;
            return (size_t)(end - start);
        }
        return 0;
    }
    if (offset + 4 <= length && memcmp(start, "<![", 3) == 0 &&
        ((offset + 5 <= length && g_ascii_strncasecmp(start + 3, "if", 2) == 0) ||
         (offset + 8 <= length && g_ascii_strncasecmp(start + 3, "endif", 5) == 0))) {
        size_t end = offset + 3;
        while (end < length && end - offset <= 128 && text[end] != '>' && text[end] != '\n') end++;
        if (end < length && text[end] == '>') return end - offset + 1;
    }
    return 0;
}

static size_t strip_conditional_markup(char *text)
{
    size_t length = strlen(text), read_at = 0, written = 0;
    while (read_at < length) {
        size_t line_start = written;
        int removed = 0;
        while (read_at < length && text[read_at] != '\n') {
            size_t marker = conditional_markup_length(text, length, read_at);
            if (marker > 0) {
                read_at += marker;
                removed = 1;
            } else text[written++] = text[read_at++];
        }
        if (removed) {
            size_t trimmed = written;
            while (trimmed > line_start &&
                   (text[trimmed - 1] == ' ' || text[trimmed - 1] == '\t')) trimmed--;
            int only_space = 1;
            for (size_t i = line_start; i < trimmed; ++i)
                if (text[i] != ' ' && text[i] != '\t') { only_space = 0; break; }
            if (only_space) written = line_start;
            else written = trimmed;
        }
        if (read_at < length && text[read_at] == '\n') {
            read_at++;
            if (written > line_start || !removed) text[written++] = '\n';
        }
    }
    text[written] = '\0';
    return written;
}

void network_sanitize_display_text(char *text)
{
    if (text != NULL) (void)strip_conditional_markup(text);
}

static size_t html_append_codepoint(char *output, size_t capacity, size_t used, unsigned long value)
{
    char encoded[6];
    int length;
    if (value == 0 || value > 0x10ffffUL || (value >= 0xd800UL && value <= 0xdfffUL)) value = 0xfffdUL;
    if (value <= 0x7fUL) { encoded[0] = (char)value; length = 1; }
    else if (value <= 0x7ffUL) {
        encoded[0] = (char)(0xc0U | (value >> 6));
        encoded[1] = (char)(0x80U | (value & 0x3fU)); length = 2;
    } else if (value <= 0xffffUL) {
        encoded[0] = (char)(0xe0U | (value >> 12));
        encoded[1] = (char)(0x80U | ((value >> 6) & 0x3fU));
        encoded[2] = (char)(0x80U | (value & 0x3fU)); length = 3;
    } else {
        encoded[0] = (char)(0xf0U | (value >> 18));
        encoded[1] = (char)(0x80U | ((value >> 12) & 0x3fU));
        encoded[2] = (char)(0x80U | ((value >> 6) & 0x3fU));
        encoded[3] = (char)(0x80U | (value & 0x3fU)); length = 4;
    }
    if (capacity == 0 || used + (size_t)length >= capacity) return used;
    memcpy(output + used, encoded, (size_t)length);
    return used + (size_t)length;
}

static int html_entity_value(const char *entity, size_t length, unsigned long *value)
{
    struct Entity { const char *name; unsigned long value; };
    static const struct Entity named[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''},
        {"nbsp", ' '}, {"#39", '\''}, {"copy", 0xa9}, {"reg", 0xae},
        {"ndash", 0x2013}, {"mdash", 0x2014}, {"hellip", 0x2026},
        {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201c},
        {"rdquo", 0x201d}, {"euro", 0x20ac}, {"zwnj", 0x200c},
        {"zwj", 0x200d}, {"lrm", 0x200e}, {"rlm", 0x200f},
        {"shy", 0x00ad}, {"ensp", 0x2002}, {"emsp", 0x2003},
        {"thinsp", 0x2009}, {"bull", 0x2022}, {"middot", 0x00b7},
        {"trade", 0x2122}, {"times", 0x00d7}, {"divide", 0x00f7},
        {"plusmn", 0x00b1}, {"cent", 0x00a2}, {"pound", 0x00a3},
        {"yen", 0x00a5}, {"sect", 0x00a7}, {"para", 0x00b6},
        {"laquo", 0x00ab}, {"raquo", 0x00bb}, {"deg", 0x00b0},
        {"sup1", 0x00b9}, {"sup2", 0x00b2}, {"sup3", 0x00b3},
        {"frac12", 0x00bd}, {"frac14", 0x00bc}, {"frac34", 0x00be}
    };
    if (length > 1 && entity[0] == '#') {
        char number[16];
        size_t offset = 1;
        int base = 10;
        if (offset < length && (entity[offset] == 'x' || entity[offset] == 'X')) {
            base = 16; offset++;
        }
        if (length - offset == 0 || length - offset >= sizeof(number)) return 0;
        memcpy(number, entity + offset, length - offset);
        number[length - offset] = '\0';
        char *end = NULL;
        errno = 0;
        unsigned long parsed = strtoul(number, &end, base);
        if (errno != 0 || end == number || *end != '\0') return 0;
        *value = parsed;
        return 1;
    }
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); ++i) {
        if (strlen(named[i].name) == length && strncasecmp(entity, named[i].name, length) == 0) {
            *value = named[i].value;
            return 1;
        }
    }
    return 0;
}

static size_t html_to_text_fallback(const char *html, size_t length, char *output, size_t capacity)
{
    size_t used = 0;
    int pending_space = 0;
    if (output == NULL || capacity == 0 || length > (size_t)G_MAXSSIZE) return 0;
    output[0] = '\0';
    if (html == NULL) return 0;
    for (size_t i = 0; i < length && used + 1 < capacity;) {
        if (html[i] == '<') {
            if (i + 3 < length && memcmp(html + i, "<!--", 4) == 0) {
                const char *end = g_strstr_len(html + i + 4, (gssize)(length - i - 4), "-->");
                if (end == NULL) break;
                i = (size_t)(end - html) + 3;
                continue;
            }
            size_t close = i + 1;
            while (close < length && html[close] != '>') close++;
            if (close == length) { i++; continue; }
            size_t name = i + 1;
            while (name < close && isspace((unsigned char)html[name])) name++;
            int closing = name < close && html[name] == '/';
            if (closing) name++;
            size_t name_end = name;
            while (name_end < close && (isalnum((unsigned char)html[name_end]) || html[name_end] == '-')) name_end++;
            size_t name_length = name_end - name;
            if ((!closing && ((name_length == 5 && strncasecmp(html + name, "style", 5) == 0) ||
                              (name_length == 6 && strncasecmp(html + name, "script", 6) == 0) ||
                              (name_length == 4 && strncasecmp(html + name, "head", 4) == 0)))) {
                char end_tag[12];
                (void)snprintf(end_tag, sizeof(end_tag), "</%.*s", (int)name_length, html + name);
                const char *end = g_strstr_len(html + close + 1, (gssize)(length - close - 1), end_tag);
                if (end == NULL) break;
                const char *end_close = memchr(end, '>', length - (size_t)(end - html));
                if (end_close == NULL) break;
                i = (size_t)(end_close - html) + 1;
                pending_space = 1;
                continue;
            }
            int is_br = name_length == 2 && strncasecmp(html + name, "br", 2) == 0;
            int block = (name_length == 1 && strncasecmp(html + name, "p", 1) == 0) ||
                (name_length == 3 && strncasecmp(html + name, "div", 3) == 0) ||
                (name_length == 2 && (strncasecmp(html + name, "li", 2) == 0 ||
                    strncasecmp(html + name, "tr", 2) == 0 || strncasecmp(html + name, "h1", 2) == 0 ||
                    strncasecmp(html + name, "h2", 2) == 0 || strncasecmp(html + name, "h3", 2) == 0 || is_br));
            if (block && (closing || is_br)) {
                while (used > 0 && output[used - 1] == ' ') used--;
                if (used > 0 && output[used - 1] != '\n' && used + 1 < capacity) output[used++] = '\n';
            } else if (name_length == 2 && strncasecmp(html + name, "td", 2) == 0 && closing) {
                pending_space = 1;
            } else pending_space = 1;
            i = close + 1;
            continue;
        }
        if (html[i] == '&') {
            size_t end = i + 1;
            while (end < length && end - i <= 16 && html[end] != ';' &&
                   (isalnum((unsigned char)html[end]) || html[end] == '#')) end++;
            if (end < length && html[end] == ';' && end > i + 1) {
                unsigned long value;
                if (html_entity_value(html + i + 1, end - i - 1, &value)) {
                    if (value <= 0x20UL) pending_space = 1;
                    else if (value <= 0x10ffffUL &&
                             g_unichar_type((gunichar)value) == G_UNICODE_FORMAT && value != 0x200dUL) {
                        /* Drop invisible formatting controls that pollute plain-text mail bodies. */
                    }
                    else {
                        if (pending_space && used > 0 && output[used - 1] != '\n' &&
                            output[used - 1] != ' ' && used + 1 < capacity) output[used++] = ' ';
                        pending_space = 0;
                        used = html_append_codepoint(output, capacity, used, value);
                    }
                    i = end + 1;
                    continue;
                }
            }
        }
        if ((unsigned char)html[i] >= 0x80U) {
            gunichar character = g_utf8_get_char_validated(html + i, (gssize)(length - i));
            if (character != (gunichar)-1 && character != (gunichar)-2 &&
                g_unichar_type(character) == G_UNICODE_FORMAT && character != 0x200dU) {
                i = (size_t)(g_utf8_next_char(html + i) - html);
                continue;
            }
        }
        unsigned char ch = (unsigned char)html[i++];
        if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ') {
            pending_space = 1;
            continue;
        }
        if (ch < 0x20 || ch == 0x7f) continue;
        if (pending_space && used > 0 && output[used - 1] != '\n' && output[used - 1] != ' ' && used + 1 < capacity)
            output[used++] = ' ';
        pending_space = 0;
        output[used++] = (char)ch;
    }
    while (used > 0 && (output[used - 1] == ' ' || output[used - 1] == '\n')) used--;
    output[used] = '\0';
    return used;
}

typedef struct {
    char *output;
    size_t capacity;
    size_t used;
    int pending_space;
    unsigned pre_depth;
} HtmlTextOutput;

static void html_text_newline(HtmlTextOutput *text)
{
    while (text->used > 0 && text->output[text->used - 1] == ' ') text->used--;
    if (text->used > 0 && text->output[text->used - 1] != '\n' &&
        text->used + 1 < text->capacity) text->output[text->used++] = '\n';
    text->pending_space = 0;
}

static void html_text_append(HtmlTextOutput *text, const xmlChar *content)
{
    if (content == NULL) return;
    const char *bytes = (const char *)content;
    size_t length = strlen(bytes);
    for (size_t i = 0; i < length && text->used + 1 < text->capacity;) {
        gunichar character = g_utf8_get_char_validated(bytes + i, (gssize)(length - i));
        size_t width = character == (gunichar)-1 || character == (gunichar)-2
            ? 1 : (size_t)(g_utf8_next_char(bytes + i) - (bytes + i));
        if (character == (gunichar)-1 || character == (gunichar)-2) {
            character = '?';
        }
        if (g_unichar_isspace(character)) {
            if (text->pre_depth > 0 && (character == '\n' || character == '\r'))
                html_text_newline(text);
            else text->pending_space = 1;
        } else if (character >= 0x20 && character != 0x7f &&
                   (g_unichar_type(character) != G_UNICODE_FORMAT || character == 0x200d)) {
            if (text->pending_space && text->used > 0 && text->output[text->used - 1] != '\n' &&
                text->used + 1 < text->capacity) text->output[text->used++] = ' ';
            text->pending_space = 0;
            if (text->used + width >= text->capacity) break;
            if (character == '?' && (unsigned char)bytes[i] >= 0x80U)
                text->output[text->used++] = '?';
            else {
                memcpy(text->output + text->used, bytes + i, width);
                text->used += width;
            }
        }
        i += width;
    }
    text->output[text->used] = '\0';
}

static int html_block_element(const xmlChar *name)
{
    static const char *const blocks[] = {
        "p", "div", "li", "tr", "pre", "blockquote", "h1", "h2", "h3", "h4", "h5", "h6", "section", "article"
    };
    for (size_t i = 0; i < sizeof(blocks) / sizeof(blocks[0]); ++i)
        if (xmlStrcasecmp(name, BAD_CAST blocks[i]) == 0) return 1;
    return 0;
}

static void html_render_nodes(xmlNode *node, HtmlTextOutput *text, unsigned depth)
{
    if (depth > 128) return;
    for (; node != NULL; node = node->next) {
        if (node->type == XML_TEXT_NODE || node->type == XML_CDATA_SECTION_NODE) {
            html_text_append(text, node->content);
            continue;
        }
        if (node->type != XML_ELEMENT_NODE) continue;
        const xmlChar *name = node->name;
        if (xmlStrcasecmp(name, BAD_CAST "head") == 0 ||
            xmlStrcasecmp(name, BAD_CAST "style") == 0 ||
            xmlStrcasecmp(name, BAD_CAST "script") == 0 ||
            xmlStrcasecmp(name, BAD_CAST "template") == 0 ||
            xmlStrcasecmp(name, BAD_CAST "svg") == 0) continue;
        if (xmlStrcasecmp(name, BAD_CAST "br") == 0) {
            html_text_newline(text);
            continue;
        }
        if (xmlStrcasecmp(name, BAD_CAST "li") == 0) {
            html_text_newline(text);
            html_text_append(text, BAD_CAST "• ");
        }
        int preformatted = xmlStrcasecmp(name, BAD_CAST "pre") == 0;
        if (preformatted) {
            html_text_newline(text);
            text->pre_depth++;
        }
        if (node->children != NULL) html_render_nodes(node->children, text, depth + 1);
        if (preformatted) text->pre_depth--;
        if (html_block_element(name)) html_text_newline(text);
        else if (xmlStrcasecmp(name, BAD_CAST "td") == 0) text->pending_space = 1;
    }
}

size_t network_html_to_text(const char *html, size_t length, char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) return 0;
    output[0] = '\0';
    if (html == NULL || length > INT_MAX) return 0;
    if (!g_utf8_validate(html, (gssize)length, NULL)) {
        (void)html_to_text_fallback(html, length, output, capacity);
        return strip_conditional_markup(output);
    }
    htmlDocPtr document = htmlReadMemory(html, (int)length, NULL, "UTF-8",
        HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING | HTML_PARSE_NONET | HTML_PARSE_NODEFDTD);
    if (document == NULL) {
        (void)html_to_text_fallback(html, length, output, capacity);
        return strip_conditional_markup(output);
    }
    HtmlTextOutput text = {.output = output, .capacity = capacity};
    html_render_nodes(xmlDocGetRootElement(document), &text, 0);
    xmlFreeDoc(document);
    while (text.used > 0 && (output[text.used - 1] == ' ' || output[text.used - 1] == '\n'))
        text.used--;
    output[text.used] = '\0';
    return strip_conditional_markup(output);
}

static const char *find_mime_bytes(const char *data, size_t data_length,
                                   const char *needle, size_t needle_length)
{
    if (data == NULL || needle == NULL || needle_length == 0 || needle_length > data_length)
        return NULL;
    return memmem(data, data_length, needle, needle_length);
}

/* MIME delimiters only count at line starts, with a legal delimiter suffix. */
static const char *find_mime_boundary(const char *data, size_t data_length,
                                      const char *delimiter, size_t delimiter_length)
{
    size_t offset = 0;
    while (offset <= data_length && delimiter_length <= data_length - offset) {
        size_t line_start = offset;
        const char *candidate = find_mime_bytes(data + offset, data_length - offset,
            delimiter, delimiter_length);
        if (candidate == NULL) return NULL;
        offset = (size_t)(candidate - data);
        line_start = offset;
        if (line_start == 0 || data[line_start - 1] == '\n') {
            size_t suffix = line_start + delimiter_length;
            int closing = suffix + 1U < data_length && data[suffix] == '-' &&
                data[suffix + 1U] == '-';
            if (closing) suffix += 2U;
            while (suffix < data_length && (data[suffix] == ' ' || data[suffix] == '\t')) suffix++;
            if (suffix == data_length || data[suffix] == '\n' ||
                (data[suffix] == '\r' && suffix + 1U < data_length && data[suffix + 1U] == '\n'))
                return candidate;
        }
        offset = line_start + delimiter_length;
    }
    return NULL;
}

static int extract_mime_part(const char *headers, size_t header_length,
                             const char *payload, size_t payload_length,
                             char *output, size_t capacity, unsigned depth, int html_part)
{
    char content_type[256] = {0}, encoding[64] = {0}, disposition[128] = {0};
    if (output == NULL || capacity == 0) return 0;
    copy_header_value(headers, header_length, "Content-Type", content_type, sizeof(content_type));
    copy_header_value(headers, header_length, "Content-Transfer-Encoding", encoding, sizeof(encoding));
    copy_header_value(headers, header_length, "Content-Disposition", disposition, sizeof(disposition));
    if (strcasestr(disposition, "attachment") != NULL) return 0;
    if (depth < 8 && strcasestr(content_type, "multipart/") != NULL) {
        char *boundary = strcasestr(content_type, "boundary=");
        if (boundary != NULL) {
            boundary += 9;
            char delimiter[200];
            size_t n = 0;
            if (*boundary == '"') {
                boundary++;
                while (boundary[n] && boundary[n] != '"' && n + 3 < sizeof(delimiter)) n++;
            } else {
                while (boundary[n] && boundary[n] != ';' && boundary[n] != ' ' && n + 3 < sizeof(delimiter)) n++;
            }
            if (n > 0) {
                delimiter[0] = '-'; delimiter[1] = '-';
                memcpy(delimiter + 2, boundary, n); delimiter[n + 2] = '\0';
                size_t delimiter_length = n + 2;
                const char *part = payload;
                const char *payload_end = payload + payload_length;
                while (part < payload_end) {
                    const char *start = find_mime_boundary(part,
                        (size_t)(payload_end - part), delimiter, delimiter_length);
                    if (start == NULL) break;
                    start += delimiter_length;
                    size_t remaining = (size_t)(payload_end - start);
                    if (remaining >= 2 && start[0] == '-' && start[1] == '-') break;
                    if (remaining >= 2 && start[0] == '\r' && start[1] == '\n') start += 2;
                    else if (remaining >= 1 && start[0] == '\n') start++;
                    const char *next = find_mime_boundary(start,
                        (size_t)(payload_end - start), delimiter, delimiter_length);
                    if (next == NULL) break;
                    const char *split = find_mime_bytes(start, (size_t)(next - start),
                        "\r\n\r\n", 4);
                    size_t split_size = 4;
                    if (split == NULL) {
                        split = find_mime_bytes(start, (size_t)(next - start), "\n\n", 2);
                        split_size = 2;
                    }
                    if (split != NULL) {
                        size_t part_header_length = (size_t)(split - start);
                        const char *part_body = split + split_size;
                        size_t part_body_length = (size_t)(next - part_body);
                        if (extract_mime_part(start, part_header_length, part_body,
                                part_body_length, output, capacity, depth + 1, html_part)) return 1;
                    }
                    part = next;
                }
            }
        }
        return 0;
    }
    if (!html_part && (strncasecmp(content_type, "text/plain", 10) == 0 || content_type[0] == '\0')) {
        char *decoded = malloc(payload_length + 1);
        if (decoded == NULL) return 0;
        size_t decoded_size = decode_transfer(encoding, payload, payload_length,
            decoded, payload_length + 1);
        if (decoded_size == SIZE_MAX) { free(decoded); return 0; }
        char charset[80] = {0};
        const char *charset_start = strcasestr(content_type, "charset=");
        if (charset_start != NULL) {
            charset_start += 8;
            size_t charset_length = 0;
            if (*charset_start == '\"' || *charset_start == '\'') {
                char quote = *charset_start++;
                while (charset_start[charset_length] && charset_start[charset_length] != quote &&
                       charset_length + 1 < sizeof(charset)) charset_length++;
            } else {
                while (charset_start[charset_length] && charset_start[charset_length] != ';' &&
                       !isspace((unsigned char)charset_start[charset_length]) &&
                       charset_length + 1 < sizeof(charset)) charset_length++;
            }
            if (charset_length > 0) {
                memcpy(charset, charset_start, charset_length);
                charset[charset_length] = '\0';
            }
        }
        gchar *utf8 = NULL;
        gsize utf8_length = 0;
        GError *conversion_error = NULL;
        if (charset[0] != '\0' && g_ascii_strcasecmp(charset, "utf-8") != 0 &&
            g_ascii_strcasecmp(charset, "us-ascii") != 0)
            utf8 = g_convert(decoded, (gssize)decoded_size, "UTF-8", charset,
                             NULL, &utf8_length, &conversion_error);
        if (conversion_error != NULL) g_error_free(conversion_error);
        const char *text = utf8 != NULL ? utf8 : decoded;
        size_t text_length = utf8 != NULL ? (size_t)utf8_length : decoded_size;
        if (text_length == 0) {
            if (utf8 != NULL) g_free(utf8);
            free(decoded);
            return 0;
        }
        if (strcasestr(text, "<html") || strcasestr(text, "<body") ||
            strcasestr(text, "<style") || strcasestr(text, "<table"))
            (void)network_html_to_text(text, text_length, output, capacity);
        else {
            size_t copy_size = text_length < capacity - 1 ? text_length : capacity - 1;
            size_t used = 0;
            for (size_t i = 0; i < copy_size && used + 1 < capacity; ++i) {
                unsigned char ch = (unsigned char)text[i];
                if (ch == '\r') continue;
                output[used++] = (ch < 0x20 && ch != '\n' && ch != '\t') || ch == 0x7f
                    ? ' ' : (char)ch;
            }
            output[used] = '\0';
        }
        (void)strip_conditional_markup(output);
        if (utf8 != NULL) g_free(utf8);
        free(decoded);
        return 1;
    }
    if (html_part && strncasecmp(content_type, "text/html", 9) == 0) {
        char *decoded = malloc(payload_length + 1);
        if (decoded == NULL) return 0;
        size_t decoded_size = decode_transfer(encoding, payload, payload_length,
                                              decoded, payload_length + 1);
        if (decoded_size == SIZE_MAX) { free(decoded); return 0; }
        char charset[80] = {0};
        const char *charset_start = strcasestr(content_type, "charset=");
        if (charset_start != NULL) {
            charset_start += 8;
            size_t charset_length = 0;
            if (*charset_start == '\"' || *charset_start == '\'') {
                char quote = *charset_start++;
                while (charset_start[charset_length] && charset_start[charset_length] != quote &&
                       charset_length + 1 < sizeof(charset)) charset_length++;
            } else {
                while (charset_start[charset_length] && charset_start[charset_length] != ';' &&
                       !isspace((unsigned char)charset_start[charset_length]) &&
                       charset_length + 1 < sizeof(charset)) charset_length++;
            }
            if (charset_length > 0) {
                memcpy(charset, charset_start, charset_length);
                charset[charset_length] = '\0';
            }
        }
        gchar *utf8 = NULL;
        gsize utf8_length = 0;
        GError *conversion_error = NULL;
        if (charset[0] != '\0' && g_ascii_strcasecmp(charset, "utf-8") != 0 &&
            g_ascii_strcasecmp(charset, "us-ascii") != 0)
            utf8 = g_convert(decoded, (gssize)decoded_size, "UTF-8", charset,
                             NULL, &utf8_length, &conversion_error);
        if (conversion_error != NULL) g_error_free(conversion_error);
        (void)network_html_to_text(utf8 != NULL ? utf8 : decoded,
            utf8 != NULL ? (size_t)utf8_length : decoded_size, output, capacity);
        if (utf8 != NULL) g_free(utf8);
        free(decoded);
        return 1;
    }
    return 0;
}

static int text_contains_any(const char *text, const char *const values[], size_t count)
{
    if (text == NULL) return 0;
    for (size_t i = 0; i < count; ++i)
        if (strcasestr(text, values[i]) != NULL) return 1;
    return 0;
}

MailCategory network_classify_message_category(const char *raw, size_t header_length,
                                                const char *from, const char *subject,
                                                int gmail_extensions)
{
    char list_id[256] = {0}, list_post[256] = {0}, unsubscribe[256] = {0};
    char precedence[64] = {0}, auto_submitted[64] = {0};
    if (gmail_extensions) {
        const char *labels = strcasestr(raw, "X-GM-LABELS");
        const char *labels_end = labels ? strchr(labels, ')') : NULL;
        if (labels && (size_t)(labels - raw) < header_length && labels_end &&
            (size_t)(labels_end - raw) < header_length) {
            if (strcasestr(labels, "CATEGORY_SOCIAL") && strcasestr(labels, "CATEGORY_SOCIAL") < labels_end)
                return MAIL_CATEGORY_SOCIAL;
            if (strcasestr(labels, "CATEGORY_PROMOTIONS") && strcasestr(labels, "CATEGORY_PROMOTIONS") < labels_end)
                return MAIL_CATEGORY_PROMOTIONS;
            if (strcasestr(labels, "CATEGORY_UPDATES") && strcasestr(labels, "CATEGORY_UPDATES") < labels_end)
                return MAIL_CATEGORY_UPDATES;
            if (strcasestr(labels, "CATEGORY_FORUMS") && strcasestr(labels, "CATEGORY_FORUMS") < labels_end)
                return MAIL_CATEGORY_FORUMS;
            if (strcasestr(labels, "CATEGORY_PURCHASES") && strcasestr(labels, "CATEGORY_PURCHASES") < labels_end)
                return MAIL_CATEGORY_PURCHASES;
            if (strcasestr(labels, "CATEGORY_PERSONAL") && strcasestr(labels, "CATEGORY_PERSONAL") < labels_end)
                return MAIL_CATEGORY_PRIMARY;
        }
    }
    copy_header_value(raw, header_length, "List-ID", list_id, sizeof(list_id));
    copy_header_value(raw, header_length, "List-Post", list_post, sizeof(list_post));
    copy_header_value(raw, header_length, "List-Unsubscribe", unsubscribe, sizeof(unsubscribe));
    copy_header_value(raw, header_length, "Precedence", precedence, sizeof(precedence));
    copy_header_value(raw, header_length, "Auto-Submitted", auto_submitted, sizeof(auto_submitted));
    if (list_id[0] || list_post[0]) return MAIL_CATEGORY_FORUMS;
    static const char *const social_domains[] = {
        "facebook.com", "instagram.com", "linkedin.com", "twitter.com", "x.com",
        "tiktok.com", "snapchat.com", "pinterest.com", "reddit.com"
    };
    if (text_contains_any(from, social_domains, sizeof(social_domains) / sizeof(social_domains[0])))
        return MAIL_CATEGORY_SOCIAL;
    static const char *const purchase_terms[] = {
        "compra", "pedido", "order", "purchase", "invoice", "nota fiscal", "rastreio", "tracking"
    };
    if (text_contains_any(subject, purchase_terms, sizeof(purchase_terms) / sizeof(purchase_terms[0])))
        return MAIL_CATEGORY_PURCHASES;
    static const char *const promotion_terms[] = {
        "promoção", "promocao", "oferta", "desconto", "cupom", "sale", "deal", "newsletter"
    };
    if (unsubscribe[0] || strcasestr(precedence, "bulk") ||
        text_contains_any(subject, promotion_terms, sizeof(promotion_terms) / sizeof(promotion_terms[0])))
        return MAIL_CATEGORY_PROMOTIONS;
    static const char *const update_terms[] = {
        "recibo", "pedido", "entrega", "fatura", "verificação", "verificacao",
        "segurança", "seguranca", "alerta", "confirmação", "confirmacao", "código", "codigo"
    };
    if (auto_submitted[0] || text_contains_any(from, (const char *const[]){"no-reply", "noreply", "notification"}, 3) ||
        text_contains_any(subject, update_terms, sizeof(update_terms) / sizeof(update_terms[0])))
        return MAIL_CATEGORY_UPDATES;
    return MAIL_CATEGORY_PRIMARY;
}

void parse_message(unsigned long uid, const char *raw, MailMessage *message,
                          int gmail_extensions)
{
    const char *separator = strstr(raw, "\r\n\r\n");
    size_t separator_size = 4;
    if (separator == NULL) { separator = strstr(raw, "\n\n"); separator_size = 2; }
    message->uid = uid;
    message->is_read = 0;
    message->is_starred = 0;
    message->from[0] = message->subject[0] = message->date[0] = message->body[0] = '\0';
    message->message_id[0] = '\0';
    size_t header_length = separator == NULL ? strlen(raw) : (size_t)(separator - raw);
    const char *header_end = raw + header_length;
    const char *flags = strcasestr(raw, "FLAGS (");
    if (flags != NULL && flags < header_end) {
        const char *flags_end = strchr(flags, ')');
        if (flags_end != NULL && flags_end < header_end) {
            size_t flags_length = (size_t)(flags_end - flags);
            message->is_read = strncasecmp(flags, "FLAGS (", 7) == 0 &&
                strcasestr(flags, "\\Seen") != NULL &&
                (size_t)(strcasestr(flags, "\\Seen") - flags) < flags_length;
            const char *starred = strcasestr(flags, "\\Flagged");
            message->is_starred = starred != NULL &&
                (size_t)(starred - flags) < flags_length;
        }
    }
    char from_header[sizeof(message->from)] = {0};
    char subject_header[sizeof(message->subject)] = {0};
    copy_header_value(raw, header_length, "From", from_header, sizeof(from_header));
    copy_header_value(raw, header_length, "Subject", subject_header, sizeof(subject_header));
    decode_header_words(from_header, message->from, sizeof(message->from));
    decode_header_words(subject_header, message->subject, sizeof(message->subject));
    message->category = network_classify_message_category(raw, header_length,
        message->from, message->subject, gmail_extensions);
    copy_header_value(raw, header_length, "Date", message->date, sizeof(message->date));
    copy_header_value(raw, header_length, "Message-ID", message->message_id, sizeof(message->message_id));
    const char *body = separator == NULL ? "" : separator + separator_size;
    size_t body_length = strlen(body);
    if (body_length > 0 && network_extract_text_body(raw, strlen(raw),
            message->body, sizeof(message->body)) == 0)
        (void)snprintf(message->body, sizeof(message->body), "(Mensagem sem parte de texto legível.)");
}

size_t network_extract_text_body(const char *raw, size_t raw_length,
                                 char *output, size_t capacity)
{
    const char *separator;
    size_t separator_size = 4;
    size_t header_length;
    const char *body;
    size_t body_length;
    if (output == NULL || capacity == 0) return 0;
    output[0] = '\0';
    if (raw == NULL || raw_length > (size_t)G_MAXSSIZE) return 0;
    separator = find_mime_bytes(raw, raw_length, "\r\n\r\n", 4);
    if (separator == NULL) {
        separator = find_mime_bytes(raw, raw_length, "\n\n", 2);
        separator_size = 2;
    }
    if (separator == NULL) return 0;
    header_length = (size_t)(separator - raw);
    body = separator + separator_size;
    body_length = raw_length - header_length - separator_size;
    const char *first_line_end = memchr(raw, '\n', raw_length);
    if (first_line_end != NULL && first_line_end - raw < 256 &&
        find_mime_bytes(raw, (size_t)(first_line_end - raw), " FETCH ", 7) != NULL &&
        memchr(raw, '{', (size_t)(first_line_end - raw)) != NULL &&
        body_length >= 3 && body[body_length - 3] == ')' &&
        body[body_length - 2] == '\r' && body[body_length - 1] == '\n')
        body_length -= 3;
    if (body_length == 0) return 0;
    if (!extract_mime_part(raw, header_length, body, body_length,
            output, capacity, 0, 0) &&
        !extract_mime_part(raw, header_length, body, body_length,
            output, capacity, 0, 1)) return 0;
    return strlen(output);
}

static int mime_parameter_value(const char *header, const char *wanted,
                                char *value, size_t capacity)
{
    const char *cursor = header;
    if (header == NULL || wanted == NULL || value == NULL || capacity == 0) return 0;
    value[0] = '\0';
    while ((cursor = strchr(cursor, ';')) != NULL) {
        const char *key = ++cursor;
        while (*cursor == ' ' || *cursor == '\t') cursor++;
        key = cursor;
        while (*cursor && *cursor != '=' && *cursor != ';' && *cursor != '\r' && *cursor != '\n') cursor++;
        const char *key_end = cursor;
        while (key_end > key && (key_end[-1] == ' ' || key_end[-1] == '\t')) key_end--;
        if (*cursor != '=') continue;
        cursor++;
        while (*cursor == ' ' || *cursor == '\t') cursor++;
        size_t key_length = (size_t)(key_end - key);
        int matches = strlen(wanted) == key_length && strncasecmp(key, wanted, key_length) == 0;
        char quote = (*cursor == '"' || *cursor == '\'') ? *cursor++ : '\0';
        size_t used = 0;
        while (*cursor && (quote ? *cursor != quote : *cursor != ';' && *cursor != '\r' && *cursor != '\n')) {
            if (quote && *cursor == '\\' && cursor[1] != '\0') cursor++;
            if (matches) {
                if (used + 1 >= capacity) return -1;
                value[used++] = *cursor;
            }
            cursor++;
        }
        if (matches) {
            while (used > 0 && (value[used - 1] == ' ' || value[used - 1] == '\t')) used--;
            value[used] = '\0';
            return used > 0 ? 1 : 0;
        }
        if (*cursor == ';') continue;
        if (*cursor == '\0') break;
    }
    return 0;
}

static int decode_rfc2231_value(const char *encoded, char *output, size_t capacity)
{
    const char *first_quote = strchr(encoded, '\'');
    const char *second_quote = first_quote ? strchr(first_quote + 1, '\'') : NULL;
    if (!first_quote || !second_quote || first_quote == encoded) return -1;
    size_t charset_length = (size_t)(first_quote - encoded);
    if (!((charset_length == 5 && strncasecmp(encoded, "UTF-8", 5) == 0) ||
          (charset_length == 8 && strncasecmp(encoded, "US-ASCII", 8) == 0) ||
          (charset_length == 10 && strncasecmp(encoded, "ISO-8859-1", 10) == 0))) return -1;
    char charset[32];
    const char *cursor = second_quote + 1;
    size_t used = 0;
    gchar *utf8 = NULL;
    gsize bytes_read = 0, bytes_written = 0;
    GError *conversion_error = NULL;
    memcpy(charset, encoded, charset_length);
    charset[charset_length] = '\0';
    char decoded[512];
    while (*cursor) {
        unsigned char byte = (unsigned char)*cursor++;
        if (byte == '%') {
            int high, low;
            if (cursor[0] == '\0' || cursor[1] == '\0' ||
                !g_ascii_isxdigit(cursor[0]) || !g_ascii_isxdigit(cursor[1])) return -1;
            high = g_ascii_xdigit_value(cursor[0]);
            low = g_ascii_xdigit_value(cursor[1]);
            byte = (unsigned char)((high << 4) | low);
            cursor += 2;
        }
        if (byte == '\0' || used + 1 >= sizeof(decoded)) return -1;
        decoded[used++] = (char)byte;
    }
    if (used == 0) return -1;
    decoded[used] = '\0';
    utf8 = g_convert(decoded, (gssize)used, "UTF-8", charset,
                     &bytes_read, &bytes_written, &conversion_error);
    if (conversion_error != NULL) g_error_free(conversion_error);
    if (utf8 == NULL || bytes_read != used || bytes_written >= capacity) {
        g_free(utf8);
        return -1;
    }
    memcpy(output, utf8, bytes_written);
    output[bytes_written] = '\0';
    g_free(utf8);
    return 0;
}

static int decode_rfc2231_segments(const char *header, const char *base_name,
                                   char *output, size_t capacity)
{
    char joined[512] = {0};
    char key[64], part[512];
    size_t used = 0;
    unsigned segments = 0;
    if (header == NULL || base_name == NULL) return 0;
    for (unsigned index = 0; index < 16; ++index) {
        int key_length = snprintf(key, sizeof(key), "%s*%u*", base_name, index);
        if (key_length < 0 || (size_t)key_length >= sizeof(key)) return -1;
        int result = mime_parameter_value(header, key, part, sizeof(part));
        if (result != 1) {
            if (index == 0) return 0;
            key_length = snprintf(key, sizeof(key), "%s*%u", base_name, index);
            if (key_length < 0 || (size_t)key_length >= sizeof(key)) return -1;
            if (mime_parameter_value(header, key, part, sizeof(part)) == 1) return -1;
            for (unsigned later = index + 1; later < 16; ++later) {
                key_length = snprintf(key, sizeof(key), "%s*%u*", base_name, later);
                if (key_length < 0 || (size_t)key_length >= sizeof(key)) return -1;
                if (mime_parameter_value(header, key, part, sizeof(part)) == 1) return -1;
            }
            break;
        }
        size_t part_length = strlen(part);
        if (part_length >= sizeof(joined) - used) return -1;
        memcpy(joined + used, part, part_length);
        used += part_length;
        joined[used] = '\0';
        segments++;
    }
    if (segments == 0) return 0;
    int key_length = snprintf(key, sizeof(key), "%s*16*", base_name);
    if (key_length < 0 || (size_t)key_length >= sizeof(key)) return -1;
    if (mime_parameter_value(header, key, part, sizeof(part)) == 1) return -1;
    return decode_rfc2231_value(joined, output, capacity) == 0 ? 1 : -1;
}

int network_decode_mime_filename(const char *content_disposition,
                                 const char *content_type,
                                 char *output, size_t capacity)
{
    char value[512];
    int result;
    if (output == NULL || capacity == 0) return -1;
    output[0] = '\0';
    result = mime_parameter_value(content_disposition, "filename*", value, sizeof(value));
    if (result == 1 && decode_rfc2231_value(value, output, capacity) == 0) return 1;
    result = decode_rfc2231_segments(content_disposition, "filename", output, capacity);
    if (result == 1) return 1;
    result = mime_parameter_value(content_disposition, "filename", value, sizeof(value));
    if (result == 1) goto plain_value;
    result = mime_parameter_value(content_type, "name*", value, sizeof(value));
    if (result == 1 && decode_rfc2231_value(value, output, capacity) == 0) return 1;
    result = decode_rfc2231_segments(content_type, "name", output, capacity);
    if (result == 1) return 1;
    result = mime_parameter_value(content_type, "name", value, sizeof(value));
    if (result != 1) return 0;
plain_value:
    if (strlen(value) >= capacity) return -1;
    (void)snprintf(output, capacity, "%s", value);
    return 1;
}

static int write_attachment_file(const char *directory, unsigned long uid, const char *name,
                                 const char *encoding, const char *payload, size_t payload_length,
                                 char filenames[][256], size_t capacity, size_t *count)
{
    char safe_name[256] = {0};
    char path[PATH_MAX];
    char *decoded;
    size_t decoded_size;
    const char *base = name;
    for (const char *p = name; *p; ++p) if (*p == '/' || *p == '\\') base = p + 1;
    size_t used = 0;
    for (const unsigned char *p = (const unsigned char *)base; *p && used + 1 < sizeof(safe_name); ++p) {
        if (isalnum(*p) || *p == '.' || *p == '_' || *p == '-') safe_name[used++] = (char)*p;
        else safe_name[used++] = '_';
    }
    safe_name[used] = '\0';
    if (used == 0 || strcmp(safe_name, ".") == 0 || strcmp(safe_name, "..") == 0 ||
        *count >= capacity) return -1;
    if (payload_length > 14U * 1024U * 1024U) return -1;
    decoded = malloc(payload_length + 1U);
    if (decoded == NULL) return -1;
    decoded_size = decode_transfer(encoding, payload, payload_length, decoded, payload_length + 1U);
    if (decoded_size == SIZE_MAX || decoded_size > 10U * 1024U * 1024U) { free(decoded); return -1; }
    int n = snprintf(path, sizeof(path), "%s/%lu-%zu-%s", directory, uid, *count + 1, safe_name);
    if (n < 0 || (size_t)n >= sizeof(path)) { free(decoded); return -1; }
    int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (descriptor < 0) { free(decoded); return -1; }
    size_t offset = 0;
    while (offset < decoded_size) {
        ssize_t written = write(descriptor, decoded + offset, decoded_size - offset);
        if (written > 0) offset += (size_t)written;
        else if (written < 0 && errno == EINTR) continue;
        else { close(descriptor); unlink(path); free(decoded); return -1; }
    }
    free(decoded);
    if (close(descriptor) != 0) { unlink(path); return -1; }
    (void)snprintf(filenames[*count], sizeof(filenames[*count]), "%s", safe_name);
    (*count)++;
    return 0;
}

void remove_saved_attachments(const char *directory, unsigned long uid,
                                    char filenames[][256], size_t *count)
{
    if (filenames == NULL || count == NULL) return;
    for (size_t i = 0; i < *count; ++i) {
        char path[PATH_MAX];
        int n = snprintf(path, sizeof(path), "%s/%lu-%zu-%s",
            directory, uid, i + 1, filenames[i]);
        if (n >= 0 && (size_t)n < sizeof(path)) (void)unlink(path);
        filenames[i][0] = '\0';
    }
    *count = 0;
}

int save_mime_attachments(const char *headers, size_t header_length,
                                 const char *payload, size_t payload_length,
                                 const char *directory, unsigned long uid,
                                 char filenames[][256], size_t capacity, size_t *count,
                                 unsigned depth)
{
    char content_type[512] = {0}, disposition[512] = {0}, encoding[64] = {0};
    copy_header_value(headers, header_length, "Content-Type", content_type, sizeof(content_type));
    copy_header_value(headers, header_length, "Content-Disposition", disposition, sizeof(disposition));
    copy_header_value(headers, header_length, "Content-Transfer-Encoding", encoding, sizeof(encoding));
    if (depth < 8 && strcasestr(content_type, "multipart/") != NULL) {
        char *boundary = strcasestr(content_type, "boundary=");
        if (boundary == NULL) return 0;
        boundary += 9;
        char delimiter[256];
        size_t boundary_length = 0;
        if (*boundary == '"') {
            boundary++;
            while (boundary[boundary_length] && boundary[boundary_length] != '"' && boundary_length + 3 < sizeof(delimiter)) boundary_length++;
        } else {
            while (boundary[boundary_length] && boundary[boundary_length] != ';' && boundary[boundary_length] != ' ' && boundary_length + 3 < sizeof(delimiter)) boundary_length++;
        }
        if (boundary_length == 0) return 0;
        delimiter[0] = '-'; delimiter[1] = '-';
        memcpy(delimiter + 2, boundary, boundary_length);
        delimiter[boundary_length + 2] = '\0';
        size_t delimiter_length = boundary_length + 2;
        const char *part = payload;
        const char *payload_end = payload + payload_length;
        while (part < payload_end && *count < capacity) {
            const char *start = find_mime_boundary(part,
                (size_t)(payload_end - part), delimiter, delimiter_length);
            if (start == NULL) break;
            start += delimiter_length;
            size_t remaining = (size_t)(payload_end - start);
            if (remaining >= 2 && start[0] == '-' && start[1] == '-') break;
            if (remaining >= 2 && start[0] == '\r' && start[1] == '\n') start += 2;
            else if (remaining >= 1 && start[0] == '\n') start++;
            const char *next = find_mime_boundary(start,
                (size_t)(payload_end - start), delimiter, delimiter_length);
            if (next == NULL) break;
            const char *split = find_mime_bytes(start, (size_t)(next - start),
                "\r\n\r\n", 4);
            size_t separator_size = 4;
            if (split == NULL) {
                split = find_mime_bytes(start, (size_t)(next - start), "\n\n", 2);
                separator_size = 2;
            }
            if (split != NULL) {
                const char *part_body = split + separator_size;
                size_t part_headers = (size_t)(split - start);
                size_t part_body_size = (size_t)(next - part_body);
                /* The CRLF immediately before a boundary frames the MIME part; keep
                 * any earlier CR/LF bytes because they may belong to a binary file. */
                if (part_body_size >= 2 && part_body[part_body_size - 2] == '\r' &&
                    part_body[part_body_size - 1] == '\n') part_body_size -= 2;
                else if (part_body_size >= 1 && part_body[part_body_size - 1] == '\n') part_body_size--;
                if (save_mime_attachments(start, part_headers, part_body, part_body_size,
                        directory, uid, filenames, capacity, count, depth + 1) != 0)
                    return -1;
            }
            part = next;
        }
        return 0;
    }
    char filename[256] = {0};
    if (network_decode_mime_filename(disposition, content_type, filename, sizeof(filename)) != 1)
        return 0;
    char decoded_filename[sizeof(filename)] = {0};
    decode_header_words(filename, decoded_filename, sizeof(decoded_filename));
    if (write_attachment_file(directory, uid, decoded_filename, encoding, payload, payload_length,
            filenames, capacity, count) != 0) return -1;
    return 0;
}

