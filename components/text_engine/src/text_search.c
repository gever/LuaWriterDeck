#include "text_doc_internal.h"

#include <ctype.h>
#include <string.h>

static inline const char *piece_data(const text_doc_t *doc, const text_piece_t *pc)
{
    return (pc->src == PIECE_SRC_ORIG) ? (doc->orig_buf + pc->off) : (doc->add_buf + pc->off);
}

static bool match_at_piece(const text_doc_t *doc, size_t idx, size_t off_in_piece,
                           const char *query, size_t qlen, bool case_sensitive)
{
    size_t qi = 0;
    size_t cur_idx = idx;
    size_t cur_off = off_in_piece;

    while (qi < qlen && cur_idx < doc->piece_count) {
        const text_piece_t *pc = &doc->pieces[cur_idx];
        if (cur_off >= pc->len) {
            cur_idx++;
            cur_off = 0;
            continue;
        }
        const char *pbuf = piece_data(doc, pc);
        size_t avail = pc->len - cur_off;
        size_t need = qlen - qi;
        size_t cmp_len = (avail < need) ? avail : need;

        if (case_sensitive) {
            if (memcmp(pbuf + cur_off, query + qi, cmp_len) != 0) {
                return false;
            }
        } else {
            for (size_t k = 0; k < cmp_len; k++) {
                if (tolower((unsigned char)pbuf[cur_off + k]) !=
                    tolower((unsigned char)query[qi + k])) {
                    return false;
                }
            }
        }
        qi += cmp_len;
        cur_idx++;
        cur_off = 0;
    }

    return qi == qlen;
}

static int32_t search_forward_range(const text_doc_t *doc, const char *query, size_t qlen,
                                    size_t range_start, size_t range_end, bool case_sensitive)
{
    if (range_start > range_end || doc->piece_count == 0) {
        return -1;
    }

    unsigned char first_lo = case_sensitive ? (unsigned char)query[0] : (unsigned char)tolower((unsigned char)query[0]);
    unsigned char first_hi = case_sensitive ? (unsigned char)query[0] : (unsigned char)toupper((unsigned char)query[0]);

    size_t idx = 0;
    size_t p_start = 0;
    while (idx < doc->piece_count && p_start + doc->pieces[idx].len <= range_start) {
        p_start += doc->pieces[idx].len;
        idx++;
    }

    for (; idx < doc->piece_count && p_start <= range_end; idx++) {
        const text_piece_t *pc = &doc->pieces[idx];
        if (pc->len == 0) {
            continue;
        }
        const char *pbuf = piece_data(doc, pc);
        size_t lo = (range_start > p_start) ? (range_start - p_start) : 0;
        size_t hi = range_end - p_start;
        if (hi >= pc->len) {
            hi = pc->len - 1;
        }

        if (case_sensitive) {
            size_t j = lo;
            while (j <= hi) {
                const char *hit = (const char *)memchr(pbuf + j, first_lo, hi - j + 1);
                if (hit == NULL) {
                    break;
                }
                size_t hit_off = (size_t)(hit - pbuf);
                if (qlen == 1 || match_at_piece(doc, idx, hit_off, query, qlen, true)) {
                    return (int32_t)(p_start + hit_off);
                }
                j = hit_off + 1;
            }
        } else {
            for (size_t j = lo; j <= hi; j++) {
                unsigned char c = (unsigned char)pbuf[j];
                if ((c == first_lo || c == first_hi) &&
                    (qlen == 1 || match_at_piece(doc, idx, j, query, qlen, false))) {
                    return (int32_t)(p_start + j);
                }
            }
        }

        p_start += pc->len;
    }

    return -1;
}

static int32_t search_backward_range(const text_doc_t *doc, const char *query, size_t qlen,
                                     size_t range_start, size_t range_end, bool case_sensitive)
{
    if (range_start > range_end || doc->piece_count == 0) {
        return -1;
    }

    unsigned char first_lo = case_sensitive ? (unsigned char)query[0] : (unsigned char)tolower((unsigned char)query[0]);
    unsigned char first_hi = case_sensitive ? (unsigned char)query[0] : (unsigned char)toupper((unsigned char)query[0]);

    size_t idx = 0;
    size_t p_start = 0;
    while (idx + 1 < doc->piece_count && p_start + doc->pieces[idx].len <= range_end) {
        p_start += doc->pieces[idx].len;
        idx++;
    }

    while (true) {
        const text_piece_t *pc = &doc->pieces[idx];
        if (pc->len > 0) {
            const char *pbuf = piece_data(doc, pc);
            size_t lo = (range_start > p_start) ? (range_start - p_start) : 0;
            size_t hi = range_end - p_start;
            if (hi >= pc->len) {
                hi = pc->len - 1;
            }

            if (lo <= hi) {
                size_t j = hi;
                while (true) {
                    unsigned char c = (unsigned char)pbuf[j];
                    if ((c == first_lo || c == first_hi) &&
                        (qlen == 1 || match_at_piece(doc, idx, j, query, qlen, case_sensitive))) {
                        return (int32_t)(p_start + j);
                    }
                    if (j == lo) {
                        break;
                    }
                    j--;
                }
            }
        }

        if (p_start <= range_start || idx == 0) {
            break;
        }
        idx--;
        p_start -= doc->pieces[idx].len;
    }

    return -1;
}

int32_t text_doc_find(text_doc_t *doc, const char *query, size_t query_len,
                      size_t start_pos, bool forward, bool case_sensitive)
{
    if (doc == NULL || query == NULL || query_len == 0 || doc->total_len < query_len) {
        return -1;
    }

    size_t max_pos = doc->total_len - query_len;

    if (forward) {
        if (start_pos > max_pos) {
            start_pos = 0;
        }
        int32_t hit = search_forward_range(doc, query, query_len, start_pos, max_pos, case_sensitive);
        if (hit >= 0) {
            return hit;
        }
        if (start_pos > 0) {
            return search_forward_range(doc, query, query_len, 0, start_pos - 1, case_sensitive);
        }
    } else {
        size_t s = (start_pos > max_pos) ? max_pos : start_pos;
        int32_t hit = search_backward_range(doc, query, query_len, 0, s, case_sensitive);
        if (hit >= 0) {
            return hit;
        }
        if (s < max_pos) {
            return search_backward_range(doc, query, query_len, s + 1, max_pos, case_sensitive);
        }
    }

    return -1;
}
