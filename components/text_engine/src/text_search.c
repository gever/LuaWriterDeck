#include "text_doc_internal.h"

#include <ctype.h>
#include <string.h>

static inline unsigned char fold_char(unsigned char c, bool case_sensitive)
{
    return case_sensitive ? c : (unsigned char)tolower(c);
}

static bool match_at(text_doc_t *doc, size_t pos, const char *query, size_t qlen, bool case_sensitive)
{
    for (size_t i = 0; i < qlen; i++) {
        unsigned char a = fold_char((unsigned char)text_doc_char_at(doc, pos + i), case_sensitive);
        unsigned char b = fold_char((unsigned char)query[i], case_sensitive);
        if (a != b) {
            return false;
        }
    }
    return true;
}

int32_t text_doc_find(text_doc_t *doc, const char *query, size_t query_len,
                      size_t start_pos, bool forward, bool case_sensitive)
{
    if (doc == NULL || query == NULL || query_len == 0 || doc->total_len < query_len) {
        return -1;
    }

    size_t max_pos = doc->total_len - query_len;
    unsigned char first = fold_char((unsigned char)query[0], case_sensitive);

    if (forward) {
        if (start_pos > max_pos) {
            start_pos = 0;
        }
        for (size_t p = start_pos; p <= max_pos; p++) {
            if (fold_char((unsigned char)text_doc_char_at(doc, p), case_sensitive) == first &&
                match_at(doc, p, query, query_len, case_sensitive)) {
                return (int32_t)p;
            }
        }
        /* Wrap around from 0 .. start_pos - 1 */
        for (size_t p = 0; p < start_pos && p <= max_pos; p++) {
            if (fold_char((unsigned char)text_doc_char_at(doc, p), case_sensitive) == first &&
                match_at(doc, p, query, query_len, case_sensitive)) {
                return (int32_t)p;
            }
        }
    } else {
        size_t s = (start_pos > max_pos) ? max_pos : start_pos;
        for (size_t i = 0; i <= s; i++) {
            size_t p = s - i;
            if (fold_char((unsigned char)text_doc_char_at(doc, p), case_sensitive) == first &&
                match_at(doc, p, query, query_len, case_sensitive)) {
                return (int32_t)p;
            }
        }
        /* Wrap around from max_pos .. s + 1 */
        for (size_t p = max_pos; p > s; p--) {
            if (fold_char((unsigned char)text_doc_char_at(doc, p), case_sensitive) == first &&
                match_at(doc, p, query, query_len, case_sensitive)) {
                return (int32_t)p;
            }
        }
    }

    return -1;
}
