#include "voice_prefix.h"

#include <stdint.h>
#include <string.h>

/*
 * Default aliases.  Keep the first entry as the canonical role name and add
 * only common homophone mis-recognitions here.
 */
static const char *const s_default_aliases[] = {
    "橙小伴", /* glyph-check: ignore */
    "成小伴", /* glyph-check: ignore */
    "程小伴", /* glyph-check: ignore */
    "陈小伴", /* glyph-check: ignore */
};

static bool is_ascii_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static bool is_ascii_punctuation(unsigned char c)
{
    switch (c) {
    case '#':
    case '$':
    case '%':
    case '&':
    case ',':
    case '.':
    case '!':
    case '?':
    case ';':
    case ':':
    case '\'':
    case '"':
    case '(':
    case ')':
    case '*':
    case '+':
    case '[':
    case ']':
    case '{':
    case '}':
    case '<':
    case '>':
    case '=':
    case '@':
    case '^':
    case '-':
    case '_':
    case '/':
    case '\\':
    case '~':
    case '`':
    case '|':
        return true;
    default:
        return false;
    }
}

static bool utf8_next(const char *text, uint32_t *codepoint, size_t *length)
{
    const unsigned char *p = (const unsigned char *)text;
    unsigned char first = p[0];

    if (first < 0x80u) {
        *codepoint = first;
        *length = 1;
        return true;
    }

    size_t bytes;
    uint32_t value;
    if ((first & 0xE0u) == 0xC0u) {
        bytes = 2;
        value = first & 0x1Fu;
    } else if ((first & 0xF0u) == 0xE0u) {
        bytes = 3;
        value = first & 0x0Fu;
    } else if ((first & 0xF8u) == 0xF0u) {
        bytes = 4;
        value = first & 0x07u;
    } else {
        return false;
    }

    for (size_t i = 1; i < bytes; i++) {
        unsigned char b = p[i];
        if ((b & 0xC0u) != 0x80u) {
            return false;
        }
        value = (value << 6) | (b & 0x3Fu);
    }

    if ((bytes == 2 && value < 0x80u) ||
        (bytes == 3 && value < 0x800u) ||
        (bytes == 4 && (value < 0x10000u || value > 0x10FFFFu)) ||
        (value >= 0xD800u && value <= 0xDFFFu)) {
        return false;
    }

    *codepoint = value;
    *length = bytes;
    return true;
}

static bool is_skippable_codepoint(uint32_t cp)
{
    if (cp <= 0x7Fu) {
        unsigned char c = (unsigned char)cp;
        return is_ascii_space(c) || is_ascii_punctuation(c);
    }

    switch (cp) {
    /* Common Chinese full-width / typographic punctuation. */
    case 0x00A0u: /* no-break space */
    case 0x00B7u: /* middle dot */
    case 0x2010u:
    case 0x2011u:
    case 0x2012u:
    case 0x2013u:
    case 0x2014u:
    case 0x2015u:
    case 0x2018u:
    case 0x2019u:
    case 0x201Cu:
    case 0x201Du:
    case 0x2026u: /* ellipsis */
    case 0x3000u: /* ideographic space */
    case 0x3001u: /* 、 */
    case 0x3002u: /* 。 */
    case 0x3008u:
    case 0x3009u:
    case 0x300Au: /* 《 */
    case 0x300Bu: /* 》 */
    case 0x300Cu:
    case 0x300Du:
    case 0x300Eu:
    case 0x300Fu:
    case 0x3010u: /* 【 */
    case 0x3011u: /* 】 */
    case 0x3014u:
    case 0x3015u:
    case 0x3016u:
    case 0x3017u:
    case 0x301Cu:
    case 0xFEFFu: /* BOM / zero-width no-break space */
    case 0xFF01u: /* ！ */
    case 0xFF08u: /* （ */
    case 0xFF09u: /* ） */
    case 0xFF0Cu: /* ， */
    case 0xFF0Eu: /* ． */
    case 0xFF1Au: /* ： */
    case 0xFF1Bu: /* ； */
    case 0xFF1Fu: /* ？ */
    case 0xFF3Bu: /* ［ */
    case 0xFF3Du: /* ］ */
    case 0xFF5Bu: /* ｛ */
    case 0xFF5Du: /* ｝ */
        return true;
    default:
        return false;
    }
}

bool voice_prefix_match_with_aliases(const char *text,
                                     const char *const *aliases,
                                     size_t alias_count)
{
    if (text == NULL || aliases == NULL || alias_count == 0) {
        return false;
    }

    const char *start = text;
    while (*start != '\0') {
        uint32_t cp = 0;
        size_t length = 0;
        if (!utf8_next(start, &cp, &length)) {
            break;
        }
        if (!is_skippable_codepoint(cp)) {
            break;
        }
        start += length;
    }

    if (*start == '\0') {
        return false;
    }

    for (size_t i = 0; i < alias_count; i++) {
        const char *alias = aliases[i];
        if (alias == NULL || alias[0] == '\0') {
            continue;
        }
        size_t alias_len = strlen(alias);
        if (strncmp(start, alias, alias_len) == 0) {
            return true;
        }
    }
    return false;
}

bool voice_prefix_match(const char *text)
{
    return voice_prefix_match_with_aliases(
        text, s_default_aliases, sizeof(s_default_aliases) / sizeof(s_default_aliases[0]));
}
