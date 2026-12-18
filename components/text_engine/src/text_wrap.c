#include "text_doc_internal.h"

#include <stdlib.h>
#include <string.h>

#define WRAP_CHUNK_BYTES 512

static bool ensure_wrap_cap(text_doc_t *doc, size_t needed)
{
    if (needed <= doc->wrap_cap) {
        return true;
    }
    size_t next_cap = doc->wrap_cap ? doc->wrap_cap : 256;
    while (next_cap < needed) {
        next_cap *= 2;
    }
    wrap_line_t *next = (wrap_line_t *)text_psram_realloc(doc->wrap_lines, next_cap * sizeof(wrap_line_t));
    if (next == NULL) {
        return false;
    }
    doc->wrap_lines = next;
    doc->wrap_cap = next_cap;
    return true;
}

static int glyph_advance(const rlcd_font_t *font, uint8_t ch)
{
    if (ch == '\t') {
        return rlcd_font_get_glyph(font, ' ')->x_advance * 4;
    }
    return rlcd_font_get_glyph(font, ch)->x_advance;
}

static bool push_wrap_line(wrap_line_t **out_lines, size_t *out_cap, size_t *count,
                           uint32_t start, uint32_t len, uint8_t hard_nl)
{
    if (*count >= *out_cap) {
        size_t nc = (*out_cap > 0) ? (*out_cap * 2) : 64;
        wrap_line_t *nl = (wrap_line_t *)text_psram_realloc(*out_lines, nc * sizeof(wrap_line_t));
        if (nl == NULL) {
            return false;
        }
        *out_lines = nl;
        *out_cap = nc;
    }
    (*out_lines)[(*count)++] = (wrap_line_t){.start = start, .len = len, .hard_nl = hard_nl};
    return true;
}

/*
 * Wrap bytes in [range_start, range_end) into `*out_lines`.
 * If `emit_trailing_empty` is true and the last line ended with '\n' (or range is empty),
 * emits a final zero-length line at `range_end`.
 */
static size_t wrap_range(text_doc_t *doc, size_t range_start, size_t range_end,
                         bool emit_trailing_empty,
                         wrap_line_t **out_lines, size_t *out_cap)
{
    const rlcd_font_t *font = doc->wrap_font;
    uint16_t max_w = doc->wrap_width_px;
    size_t count = 0;

    size_t line_start = range_start;
    int line_px = 0;
    size_t last_space_next = 0; /* Byte offset immediately after last whitespace on this line */
    bool has_space = false;

    char buf[WRAP_CHUNK_BYTES + 1];
    size_t pos = range_start;
    bool ended_with_nl = false;

    while (pos < range_end) {
        size_t chunk = range_end - pos;
        if (chunk > WRAP_CHUNK_BYTES) {
            chunk = WRAP_CHUNK_BYTES;
        }
        size_t got = text_doc_read_slice(doc, pos, chunk, buf);
        if (got == 0) {
            break;
        }

        size_t i = 0;
        while (i < got) {
            size_t cur_pos = pos + i;
            uint8_t ch = (uint8_t)buf[i];
            ended_with_nl = false;

            if (ch == '\n') {
                if (!push_wrap_line(out_lines, out_cap, &count,
                                    (uint32_t)line_start, (uint32_t)(cur_pos - line_start), 1)) {
                    return count;
                }
                line_start = cur_pos + 1;
                line_px = 0;
                has_space = false;
                ended_with_nl = true;
                i++;
                continue;
            }

            int adv = glyph_advance(font, ch);
            if (line_px + adv > (int)max_w && cur_pos > line_start) {
                if (has_space && last_space_next > line_start && last_space_next <= cur_pos) {
                    if (!push_wrap_line(out_lines, out_cap, &count,
                                        (uint32_t)line_start, (uint32_t)(last_space_next - line_start), 0)) {
                        return count;
                    }
                    line_start = last_space_next;
                    /* Re-measure from line_start up to cur_pos */
                    has_space = false;
                    line_px = 0;
                    if (line_start >= pos) {
                        size_t j = line_start - pos;
                        while (j < i) {
                            line_px += glyph_advance(font, (uint8_t)buf[j]);
                            j++;
                        }
                    } else {
                        for (size_t p = line_start; p < cur_pos; p++) {
                            line_px += glyph_advance(font, (uint8_t)text_doc_char_at(doc, p));
                        }
                    }
                    /* Don't advance i: re-test ch on the new line */
                    continue;
                } else {
                    if (!push_wrap_line(out_lines, out_cap, &count,
                                        (uint32_t)line_start, (uint32_t)(cur_pos - line_start), 0)) {
                        return count;
                    }
                    line_start = cur_pos;
                    line_px = adv;
                    has_space = (ch == ' ' || ch == '\t');
                    if (has_space) {
                        last_space_next = cur_pos + 1;
                    }
                    i++;
                    continue;
                }
            }

            line_px += adv;
            if (ch == ' ' || ch == '\t') {
                has_space = true;
                last_space_next = cur_pos + 1;
            }
            i++;
        }
        pos += got;
    }

    if (line_start < range_end) {
        push_wrap_line(out_lines, out_cap, &count,
                       (uint32_t)line_start, (uint32_t)(range_end - line_start), 0);
    } else if (emit_trailing_empty && (count == 0 || ended_with_nl)) {
        push_wrap_line(out_lines, out_cap, &count, (uint32_t)range_end, 0, 0);
    }

    return count;
}

void text_wrap_invalidate(text_doc_t *doc)
{
    if (doc) {
        doc->wrap_seq = 0;
    }
}

void text_wrap_on_edit(text_doc_t *doc, size_t pos, size_t old_len, size_t new_len)
{
    if (doc == NULL || doc->wrap_seq == 0 || doc->wrap_lines == NULL || doc->wrap_font == NULL) {
        return;
    }

    /* Fall back to full rebuild on large multi-line edits */
    if (old_len > 256 || new_len > 256) {
        doc->wrap_seq = 0;
        return;
    }

    int32_t delta = (int32_t)new_len - (int32_t)old_len;

    /* Find enclosing paragraph boundaries in the NEW document */
    size_t para_start = pos;
    while (para_start > 0 && text_doc_char_at(doc, para_start - 1) != '\n') {
        para_start--;
    }

    size_t para_end = pos + new_len;
    while (para_end < doc->total_len && text_doc_char_at(doc, para_end) != '\n') {
        para_end++;
    }
    bool has_nl_at_end = (para_end < doc->total_len && text_doc_char_at(doc, para_end) == '\n');
    size_t new_para_slice_end = has_nl_at_end ? (para_end + 1) : para_end;
    size_t old_para_slice_end = (size_t)((int32_t)new_para_slice_end - delta);

    /* Find L0 = first wrap line with start == para_start via binary search */
    size_t lo = 0, hi = doc->wrap_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (doc->wrap_lines[mid].start < para_start) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    size_t l0 = lo;
    if (l0 >= doc->wrap_count || doc->wrap_lines[l0].start != para_start) {
        doc->wrap_seq = 0;
        return;
    }

    /* Find L1 = first wrap line belonging to the NEXT paragraph (old start >= old_para_slice_end) */
    size_t l1 = l0 + 1;
    if (new_para_slice_end == doc->total_len) {
        l1 = doc->wrap_count;
    } else {
        while (l1 < doc->wrap_count && doc->wrap_lines[l1].start < old_para_slice_end) {
            l1++;
        }
    }

    wrap_line_t *rep = NULL;
    size_t rep_cap = 0;
    bool trailing_empty = (new_para_slice_end == doc->total_len);
    size_t rep_count = wrap_range(doc, para_start, new_para_slice_end, trailing_empty, &rep, &rep_cap);
    if (rep_count == 0) {
        free(rep);
        doc->wrap_seq = 0;
        return;
    }

    size_t old_span = l1 - l0;
    size_t new_total = doc->wrap_count - old_span + rep_count;
    if (!ensure_wrap_cap(doc, new_total)) {
        free(rep);
        doc->wrap_seq = 0;
        return;
    }

    size_t tail_count = doc->wrap_count - l1;
    if (tail_count > 0 && rep_count != old_span) {
        memmove(&doc->wrap_lines[l0 + rep_count], &doc->wrap_lines[l1],
                tail_count * sizeof(wrap_line_t));
    }

    memcpy(&doc->wrap_lines[l0], rep, rep_count * sizeof(wrap_line_t));
    free(rep);

    if (delta != 0) {
        for (size_t i = l0 + rep_count; i < new_total; i++) {
            doc->wrap_lines[i].start = (uint32_t)((int32_t)doc->wrap_lines[i].start + delta);
        }
    }

    doc->wrap_count = new_total;
    doc->wrap_seq = doc->edit_seq;
}

size_t text_doc_layout(text_doc_t *doc, const rlcd_font_t *font, uint16_t max_width_px)
{
    if (doc == NULL) {
        return 0;
    }
    if (font == NULL) {
        font = rlcd_font_default();
    }
    if (max_width_px < 16) {
        max_width_px = 16;
    }

    if (doc->wrap_seq == doc->edit_seq &&
        doc->wrap_font == font &&
        doc->wrap_width_px == max_width_px &&
        doc->wrap_count > 0) {
        return doc->wrap_count;
    }

    doc->wrap_font = font;
    doc->wrap_width_px = max_width_px;
    doc->wrap_count = wrap_range(doc, 0, doc->total_len, true, &doc->wrap_lines, &doc->wrap_cap);
    doc->wrap_seq = doc->edit_seq;
    return doc->wrap_count;
}

size_t text_doc_line_count(text_doc_t *doc)
{
    return doc ? doc->wrap_count : 0;
}

bool text_doc_get_line(text_doc_t *doc, size_t line_idx,
                       char *out_buf, size_t buf_cap,
                       size_t *out_start, size_t *out_len)
{
    if (doc == NULL || line_idx >= doc->wrap_count) {
        return false;
    }
    wrap_line_t wl = doc->wrap_lines[line_idx];
    if (out_start) {
        *out_start = wl.start;
    }
    if (out_len) {
        *out_len = wl.len;
    }
    if (out_buf && buf_cap > 0) {
        size_t copy = (wl.len < buf_cap - 1) ? wl.len : (buf_cap - 1);
        text_doc_read_slice(doc, wl.start, copy, out_buf);
    }
    return true;
}

void text_doc_pos_to_line_col(text_doc_t *doc, size_t pos,
                              size_t *out_line, size_t *out_col_bytes, int *out_col_px)
{
    if (doc == NULL || doc->wrap_count == 0) {
        if (out_line) *out_line = 0;
        if (out_col_bytes) *out_col_bytes = 0;
        if (out_col_px) *out_col_px = 0;
        return;
    }
    if (pos > doc->total_len) {
        pos = doc->total_len;
    }

    size_t lo = 0, hi = doc->wrap_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (doc->wrap_lines[mid].start <= pos) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    size_t line = (lo > 0) ? (lo - 1) : 0;
    wrap_line_t wl = doc->wrap_lines[line];

    size_t col_bytes = (pos >= wl.start) ? (pos - wl.start) : 0;
    if (col_bytes > wl.len) {
        col_bytes = wl.len;
    }

    if (out_line) {
        *out_line = line;
    }
    if (out_col_bytes) {
        *out_col_bytes = col_bytes;
    }
    if (out_col_px) {
        int px = 0;
        if (doc->wrap_font != NULL && col_bytes > 0) {
            char tmp[256];
            size_t done = 0;
            while (done < col_bytes) {
                size_t chunk = col_bytes - done;
                if (chunk > sizeof(tmp) - 1) {
                    chunk = sizeof(tmp) - 1;
                }
                text_doc_read_slice(doc, wl.start + done, chunk, tmp);
                for (size_t i = 0; i < chunk; i++) {
                    px += glyph_advance(doc->wrap_font, (uint8_t)tmp[i]);
                }
                done += chunk;
            }
        }
        *out_col_px = px;
    }
}

size_t text_doc_line_px_to_pos(text_doc_t *doc, size_t line_idx, int target_px)
{
    if (doc == NULL || doc->wrap_count == 0) {
        return 0;
    }
    if (line_idx >= doc->wrap_count) {
        line_idx = doc->wrap_count - 1;
    }
    wrap_line_t wl = doc->wrap_lines[line_idx];
    if (target_px <= 0 || wl.len == 0 || doc->wrap_font == NULL) {
        return wl.start;
    }

    int px = 0;
    for (size_t i = 0; i < wl.len; i++) {
        int adv = glyph_advance(doc->wrap_font, (uint8_t)text_doc_char_at(doc, wl.start + i));
        if (px + adv / 2 >= target_px) {
            return wl.start + i;
        }
        px += adv;
    }
    return wl.start + wl.len;
}
