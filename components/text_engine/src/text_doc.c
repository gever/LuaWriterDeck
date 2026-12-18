#include "text_doc_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "storage_fs.h"

#define INITIAL_ADD_CAP    (64 * 1024)
#define INITIAL_DEL_CAP    (16 * 1024)
#define INITIAL_PIECE_CAP  256
#define MAX_UNDO_OPS       1024
#define COALESCE_WINDOW_MS 1500

static const char *TAG = "text_doc";

void *text_psram_malloc(size_t sz)
{
    if (sz == 0) {
        sz = 1;
    }
    void *p = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(sz);
}

void *text_psram_realloc(void *ptr, size_t sz)
{
    if (sz == 0) {
        free(ptr);
        return NULL;
    }
    void *p = heap_caps_realloc(ptr, sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : realloc(ptr, sz);
}

static uint64_t now_ms(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000LL);
}

static const char *piece_ptr(const text_doc_t *doc, const text_piece_t *pc)
{
    return (pc->src == PIECE_SRC_ORIG) ? (doc->orig_buf + pc->off) : (doc->add_buf + pc->off);
}

static bool ensure_add_cap(text_doc_t *doc, size_t extra)
{
    size_t needed = doc->add_len + extra;
    if (needed <= doc->add_cap) {
        return true;
    }
    size_t new_cap = doc->add_cap ? doc->add_cap : INITIAL_ADD_CAP;
    while (new_cap < needed) {
        new_cap *= 2;
    }
    char *next = (char *)text_psram_realloc(doc->add_buf, new_cap);
    if (next == NULL) {
        return false;
    }
    doc->add_buf = next;
    doc->add_cap = new_cap;
    return true;
}

static bool ensure_del_cap(text_doc_t *doc, size_t extra)
{
    size_t needed = doc->del_len + extra;
    if (needed <= doc->del_cap) {
        return true;
    }
    size_t new_cap = doc->del_cap ? doc->del_cap : INITIAL_DEL_CAP;
    while (new_cap < needed) {
        new_cap *= 2;
    }
    char *next = (char *)text_psram_realloc(doc->del_buf, new_cap);
    if (next == NULL) {
        return false;
    }
    doc->del_buf = next;
    doc->del_cap = new_cap;
    return true;
}

static bool ensure_piece_cap(text_doc_t *doc, size_t needed)
{
    if (needed <= doc->piece_cap) {
        return true;
    }
    size_t new_cap = doc->piece_cap ? doc->piece_cap : INITIAL_PIECE_CAP;
    while (new_cap < needed) {
        new_cap *= 2;
    }
    text_piece_t *next = (text_piece_t *)text_psram_realloc(doc->pieces, new_cap * sizeof(text_piece_t));
    if (next == NULL) {
        return false;
    }
    doc->pieces = next;
    doc->piece_cap = new_cap;
    return true;
}

static void push_undo(text_doc_t *doc, const text_undo_op_t *op)
{
    if (doc->undo_cap == 0) {
        doc->undo_cap = 128;
        doc->undo_ops = (text_undo_op_t *)text_psram_malloc(doc->undo_cap * sizeof(text_undo_op_t));
    }
    if (doc->undo_ops == NULL) {
        return;
    }

    /* Coalesce contiguous single-character forward typing into word-like chunks */
    if (doc->undo_count > 0 && op->is_insert && op->len == 1) {
        text_undo_op_t *prev = &doc->undo_ops[doc->undo_count - 1];
        char ch = doc->add_buf[op->buf_off];
        if (prev->is_insert &&
            op->pos == prev->pos + prev->len &&
            op->buf_off == prev->buf_off + prev->len &&
            (op->timestamp_ms - prev->timestamp_ms) <= COALESCE_WINDOW_MS &&
            ch != ' ' && ch != '\n' && ch != '\t') {
            prev->len += 1;
            prev->cursor_after = op->cursor_after;
            prev->timestamp_ms = op->timestamp_ms;
            return;
        }
    }

    if (doc->undo_count >= MAX_UNDO_OPS) {
        memmove(doc->undo_ops, doc->undo_ops + 1, (MAX_UNDO_OPS - 1) * sizeof(text_undo_op_t));
        doc->undo_count = MAX_UNDO_OPS - 1;
    } else if (doc->undo_count >= doc->undo_cap) {
        size_t next_cap = doc->undo_cap * 2;
        if (next_cap > MAX_UNDO_OPS) {
            next_cap = MAX_UNDO_OPS;
        }
        text_undo_op_t *next = (text_undo_op_t *)text_psram_realloc(doc->undo_ops, next_cap * sizeof(text_undo_op_t));
        if (next == NULL) {
            return;
        }
        doc->undo_ops = next;
        doc->undo_cap = next_cap;
    }
    doc->undo_ops[doc->undo_count++] = *op;
}

static void push_redo(text_doc_t *doc, const text_undo_op_t *op)
{
    if (doc->redo_cap == 0) {
        doc->redo_cap = 128;
        doc->redo_ops = (text_undo_op_t *)text_psram_malloc(doc->redo_cap * sizeof(text_undo_op_t));
    }
    if (doc->redo_ops == NULL) {
        return;
    }
    if (doc->redo_count >= MAX_UNDO_OPS) {
        memmove(doc->redo_ops, doc->redo_ops + 1, (MAX_UNDO_OPS - 1) * sizeof(text_undo_op_t));
        doc->redo_count = MAX_UNDO_OPS - 1;
    } else if (doc->redo_count >= doc->redo_cap) {
        size_t next_cap = doc->redo_cap * 2;
        if (next_cap > MAX_UNDO_OPS) {
            next_cap = MAX_UNDO_OPS;
        }
        text_undo_op_t *next = (text_undo_op_t *)text_psram_realloc(doc->redo_ops, next_cap * sizeof(text_undo_op_t));
        if (next == NULL) {
            return;
        }
        doc->redo_ops = next;
        doc->redo_cap = next_cap;
    }
    doc->redo_ops[doc->redo_count++] = *op;
}

/* Locate piece index containing `pos` (or piece_count if pos == total_len). Sets *out_start. */
static size_t find_piece(text_doc_t *doc, size_t pos, size_t *out_start)
{
    if (pos >= doc->total_len) {
        *out_start = doc->total_len;
        return doc->piece_count;
    }

    size_t idx = 0;
    size_t start = 0;

    if (doc->hint_idx < doc->piece_count) {
        if (doc->hint_start <= pos) {
            idx = doc->hint_idx;
            start = doc->hint_start;
        } else if (doc->hint_idx > 0) {
            idx = doc->hint_idx;
            start = doc->hint_start;
            while (idx > 0 && start > pos) {
                idx--;
                start -= doc->pieces[idx].len;
            }
        }
    }

    while (idx < doc->piece_count && start + doc->pieces[idx].len <= pos) {
        start += doc->pieces[idx].len;
        idx++;
    }

    doc->hint_idx = idx;
    doc->hint_start = start;
    *out_start = start;
    return idx;
}

static esp_err_t raw_insert_from_add(text_doc_t *doc, size_t pos, uint32_t add_off, size_t len)
{
    if (len == 0) {
        return ESP_OK;
    }
    if (pos > doc->total_len) {
        pos = doc->total_len;
    }

    size_t p_start = 0;
    size_t idx = find_piece(doc, pos, &p_start);

    /* Fast path: append directly to end of preceding ADD piece */
    if (idx > 0 && pos == p_start) {
        text_piece_t *prev = &doc->pieces[idx - 1];
        if (prev->src == PIECE_SRC_ADD && prev->off + prev->len == add_off) {
            prev->len += (uint32_t)len;
            doc->total_len += len;
            doc->dirty = true;
            doc->edit_seq++;
            doc->hint_idx = idx - 1;
            doc->hint_start = p_start - (prev->len - len);
            return ESP_OK;
        }
    }

    if (idx == doc->piece_count || pos == p_start) {
        if (!ensure_piece_cap(doc, doc->piece_count + 1)) {
            return ESP_ERR_NO_MEM;
        }
        memmove(&doc->pieces[idx + 1], &doc->pieces[idx],
                (doc->piece_count - idx) * sizeof(text_piece_t));
        doc->pieces[idx] = (text_piece_t){
            .src = PIECE_SRC_ADD,
            .off = add_off,
            .len = (uint32_t)len,
        };
        doc->piece_count++;
    } else {
        /* Split piece[idx] into left + new + right */
        if (!ensure_piece_cap(doc, doc->piece_count + 2)) {
            return ESP_ERR_NO_MEM;
        }
        text_piece_t orig = doc->pieces[idx];
        uint32_t left_len = (uint32_t)(pos - p_start);
        uint32_t right_len = orig.len - left_len;

        memmove(&doc->pieces[idx + 3], &doc->pieces[idx + 1],
                (doc->piece_count - idx - 1) * sizeof(text_piece_t));
        doc->pieces[idx] = (text_piece_t){.src = orig.src, .off = orig.off, .len = left_len};
        doc->pieces[idx + 1] = (text_piece_t){.src = PIECE_SRC_ADD, .off = add_off, .len = (uint32_t)len};
        doc->pieces[idx + 2] = (text_piece_t){.src = orig.src, .off = orig.off + left_len, .len = right_len};
        doc->piece_count += 2;
    }

    doc->total_len += len;
    doc->dirty = true;
    doc->edit_seq++;
    doc->hint_idx = 0;
    doc->hint_start = 0;
    return ESP_OK;
}

static esp_err_t raw_delete(text_doc_t *doc, size_t pos, size_t len)
{
    if (len == 0 || pos >= doc->total_len) {
        return ESP_OK;
    }
    if (pos + len > doc->total_len) {
        len = doc->total_len - pos;
    }

    size_t end = pos + len;
    size_t start_off = 0;
    size_t idx = find_piece(doc, pos, &start_off);

    size_t rem = len;
    while (rem > 0 && idx < doc->piece_count) {
        text_piece_t *pc = &doc->pieces[idx];
        size_t p_end = start_off + pc->len;
        size_t del_in_piece_off = (pos > start_off) ? (pos - start_off) : 0;
        size_t avail = pc->len - del_in_piece_off;
        size_t take = (rem < avail) ? rem : avail;

        if (del_in_piece_off == 0 && take == pc->len) {
            /* Remove entire piece */
            memmove(&doc->pieces[idx], &doc->pieces[idx + 1],
                    (doc->piece_count - idx - 1) * sizeof(text_piece_t));
            doc->piece_count--;
        } else if (del_in_piece_off == 0) {
            pc->off += (uint32_t)take;
            pc->len -= (uint32_t)take;
            start_off += pc->len;
            idx++;
        } else if (del_in_piece_off + take == pc->len) {
            pc->len -= (uint32_t)take;
            start_off = p_end - take;
            idx++;
        } else {
            /* Split middle deletion */
            if (!ensure_piece_cap(doc, doc->piece_count + 1)) {
                return ESP_ERR_NO_MEM;
            }
            pc = &doc->pieces[idx];
            text_piece_t right = {
                .src = pc->src,
                .off = pc->off + (uint32_t)(del_in_piece_off + take),
                .len = pc->len - (uint32_t)(del_in_piece_off + take),
            };
            pc->len = (uint32_t)del_in_piece_off;
            memmove(&doc->pieces[idx + 2], &doc->pieces[idx + 1],
                    (doc->piece_count - idx - 1) * sizeof(text_piece_t));
            doc->pieces[idx + 1] = right;
            doc->piece_count++;
            break;
        }
        rem -= take;
        (void)end;
    }

    doc->total_len -= len;
    doc->dirty = true;
    doc->edit_seq++;
    doc->hint_idx = 0;
    doc->hint_start = 0;
    return ESP_OK;
}

text_doc_t *text_doc_create(void)
{
    text_doc_t *doc = (text_doc_t *)text_psram_malloc(sizeof(text_doc_t));
    if (doc == NULL) {
        return NULL;
    }
    memset(doc, 0, sizeof(*doc));
    doc->edit_seq = 1;
    return doc;
}

void text_doc_destroy(text_doc_t *doc)
{
    if (doc == NULL) {
        return;
    }
    free(doc->orig_buf);
    free(doc->add_buf);
    free(doc->del_buf);
    free(doc->pieces);
    free(doc->undo_ops);
    free(doc->redo_ops);
    free(doc->wrap_lines);
    free(doc);
}

static size_t emit_ascii(char *out, size_t w, const char *s)
{
    while (*s != '\0') {
        out[w++] = *s++;
    }
    return w;
}

static size_t map_codepoint_ascii(uint32_t cp, char *out, size_t w)
{
    switch (cp) {
    case 0x00A0: out[w++] = ' '; return w;
    case 0x00AB:
    case 0x00BB:
    case 0x201C:
    case 0x201D:
    case 0x201E:
    case 0x2033: out[w++] = '"'; return w;
    case 0x2018:
    case 0x2019:
    case 0x201A:
    case 0x2032: out[w++] = '\''; return w;
    case 0x2010:
    case 0x2011:
    case 0x2012:
    case 0x2013:
    case 0x2212: out[w++] = '-'; return w;
    case 0x2014:
    case 0x2015: return emit_ascii(out, w, "--");
    case 0x2026: return emit_ascii(out, w, "...");
    case 0x2022: out[w++] = '*'; return w;
    case 0x2122: return emit_ascii(out, w, "TM");
    case 0x00C6: return emit_ascii(out, w, "AE");
    case 0x00E6: return emit_ascii(out, w, "ae");
    case 0x00DF: return emit_ascii(out, w, "ss");
    case 0x0152: return emit_ascii(out, w, "OE");
    case 0x0153: return emit_ascii(out, w, "oe");
    default: break;
    }

    if (cp >= 0x00C0 && cp <= 0x00FF) {
        static const char latin1_map[64] =
            "AAAAAAACEEEEIIII"
            "DNOOOOOxOUUUUYPs"
            "aaaaaaaceeeeiiii"
            "dnooooo/ouuuuypy";
        out[w++] = latin1_map[cp - 0x00C0];
        return w;
    }

    out[w++] = '?';
    return w;
}

/*
 * Normalize loaded text in-place: strip UTF-8 BOM & '\r', and reduce UTF-8
 * punctuation / Latin-1 letters to plain ASCII. Every replacement is <= its
 * UTF-8 byte length so in-place compaction never overflows `buf`.
 */
static size_t normalize_to_plain_ascii(char *buf, size_t len)
{
    size_t r = 0;
    size_t w = 0;

    if (len >= 3 && (uint8_t)buf[0] == 0xEF && (uint8_t)buf[1] == 0xBB && (uint8_t)buf[2] == 0xBF) {
        r = 3;
    }

    while (r < len) {
        uint8_t b = (uint8_t)buf[r];
        if (b == '\r') {
            r++;
            continue;
        }
        if (b < 0x80) {
            buf[w++] = (char)b;
            r++;
            continue;
        }

        uint32_t cp = 0;
        size_t seq_len = 0;
        if ((b & 0xE0) == 0xC0 && r + 1 < len && ((uint8_t)buf[r + 1] & 0xC0) == 0x80) {
            cp = ((uint32_t)(b & 0x1F) << 6) | ((uint8_t)buf[r + 1] & 0x3F);
            seq_len = 2;
        } else if ((b & 0xF0) == 0xE0 && r + 2 < len &&
                   ((uint8_t)buf[r + 1] & 0xC0) == 0x80 &&
                   ((uint8_t)buf[r + 2] & 0xC0) == 0x80) {
            cp = ((uint32_t)(b & 0x0F) << 12) |
                 ((uint32_t)((uint8_t)buf[r + 1] & 0x3F) << 6) |
                 ((uint8_t)buf[r + 2] & 0x3F);
            seq_len = 3;
        } else if ((b & 0xF8) == 0xF0 && r + 3 < len &&
                   ((uint8_t)buf[r + 1] & 0xC0) == 0x80 &&
                   ((uint8_t)buf[r + 2] & 0xC0) == 0x80 &&
                   ((uint8_t)buf[r + 3] & 0xC0) == 0x80) {
            cp = ((uint32_t)(b & 0x07) << 18) |
                 ((uint32_t)((uint8_t)buf[r + 1] & 0x3F) << 12) |
                 ((uint32_t)((uint8_t)buf[r + 2] & 0x3F) << 6) |
                 ((uint8_t)buf[r + 3] & 0x3F);
            seq_len = 4;
        }

        if (seq_len > 0) {
            w = map_codepoint_ascii(cp, buf, w);
            r += seq_len;
        } else {
            buf[w++] = '?';
            r++;
        }
    }

    buf[w] = '\0';
    return w;
}

esp_err_t text_doc_load(text_doc_t *doc, const char *path)
{
    if (doc == NULL || path == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char *buf = NULL;
    size_t len = 0;
    esp_err_t err = storage_read_file(path, &buf, &len);
    if (err == ESP_ERR_NOT_FOUND) {
        buf = (char *)text_psram_malloc(1);
        if (buf == NULL) {
            return ESP_ERR_NO_MEM;
        }
        buf[0] = '\0';
        len = 0;
    } else if (err != ESP_OK) {
        return err;
    }

    len = normalize_to_plain_ascii(buf, len);

    free(doc->orig_buf);
    doc->orig_buf = buf;
    doc->orig_len = len;
    doc->add_len = 0;
    doc->del_len = 0;
    doc->piece_count = 0;
    doc->total_len = len;
    doc->hint_idx = 0;
    doc->hint_start = 0;
    doc->undo_count = 0;
    doc->redo_count = 0;
    doc->dirty = false;
    doc->edit_seq++;
    doc->cached_wc_seq = 0;

    if (len > 0) {
        if (!ensure_piece_cap(doc, 1)) {
            return ESP_ERR_NO_MEM;
        }
        doc->pieces[0] = (text_piece_t){
            .src = PIECE_SRC_ORIG,
            .off = 0,
            .len = (uint32_t)len,
        };
        doc->piece_count = 1;
    }

    text_wrap_invalidate(doc);
    ESP_LOGI(TAG, "Loaded '%s' (%u bytes)", path, (unsigned)len);
    return ESP_OK;
}

esp_err_t text_doc_save_atomic(text_doc_t *doc, const char *path)
{
    if (doc == NULL || path == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char tmp_path[272];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp_path)) {
        return ESP_ERR_INVALID_SIZE;
    }

    FILE *f = fopen(tmp_path, "wb");
    if (f == NULL) {
        ESP_LOGE(TAG, "Failed to open %s for save", tmp_path);
        return ESP_FAIL;
    }

    for (size_t i = 0; i < doc->piece_count; i++) {
        const text_piece_t *pc = &doc->pieces[i];
        if (pc->len > 0) {
            const char *src = piece_ptr(doc, pc);
            if (fwrite(src, 1, pc->len, f) != pc->len) {
                fclose(f);
                unlink(tmp_path);
                return ESP_FAIL;
            }
        }
    }

    if (fflush(f) != 0 || fsync(fileno(f)) != 0) {
        fclose(f);
        unlink(tmp_path);
        return ESP_FAIL;
    }
    fclose(f);

    if (rename(tmp_path, path) != 0) {
        unlink(tmp_path);
        return ESP_FAIL;
    }

    doc->dirty = false;
    ESP_LOGI(TAG, "Saved '%s' (%u bytes)", path, (unsigned)doc->total_len);
    return ESP_OK;
}

size_t text_doc_len(const text_doc_t *doc)
{
    return doc ? doc->total_len : 0;
}

bool text_doc_dirty(const text_doc_t *doc)
{
    return doc ? doc->dirty : false;
}

uint32_t text_doc_word_count(text_doc_t *doc)
{
    if (doc == NULL) {
        return 0;
    }
    if (doc->cached_wc_seq == doc->edit_seq) {
        return doc->cached_wc;
    }

    uint32_t wc = 0;
    bool in_word = false;
    for (size_t i = 0; i < doc->piece_count; i++) {
        const text_piece_t *pc = &doc->pieces[i];
        const char *p = piece_ptr(doc, pc);
        for (uint32_t j = 0; j < pc->len; j++) {
            unsigned char ch = (unsigned char)p[j];
            if (isspace(ch)) {
                in_word = false;
            } else if (!in_word) {
                in_word = true;
                wc++;
            }
        }
    }

    doc->cached_wc = wc;
    doc->cached_wc_seq = doc->edit_seq;
    return wc;
}

esp_err_t text_doc_insert(text_doc_t *doc, size_t pos, const char *str, size_t len)
{
    if (doc == NULL || (str == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return ESP_OK;
    }
    if (pos > doc->total_len) {
        pos = doc->total_len;
    }
    if (!ensure_add_cap(doc, len)) {
        return ESP_ERR_NO_MEM;
    }

    uint32_t add_off = (uint32_t)doc->add_len;
    memcpy(doc->add_buf + add_off, str, len);
    doc->add_len += len;

    esp_err_t err = raw_insert_from_add(doc, pos, add_off, len);
    if (err != ESP_OK) {
        return err;
    }

    text_undo_op_t op = {
        .is_insert = true,
        .pos = (uint32_t)pos,
        .len = (uint32_t)len,
        .buf_off = add_off,
        .cursor_before = (uint32_t)pos,
        .cursor_after = (uint32_t)(pos + len),
        .timestamp_ms = now_ms(),
    };
    push_undo(doc, &op);
    doc->redo_count = 0;

    text_wrap_on_edit(doc, pos, 0, len);
    return ESP_OK;
}

esp_err_t text_doc_delete(text_doc_t *doc, size_t pos, size_t len)
{
    if (doc == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len == 0 || pos >= doc->total_len) {
        return ESP_OK;
    }
    if (pos + len > doc->total_len) {
        len = doc->total_len - pos;
    }
    if (!ensure_del_cap(doc, len + 1)) {
        return ESP_ERR_NO_MEM;
    }

    uint32_t del_off = (uint32_t)doc->del_len;
    text_doc_read_slice(doc, pos, len, doc->del_buf + del_off);
    doc->del_len += len;

    esp_err_t err = raw_delete(doc, pos, len);
    if (err != ESP_OK) {
        return err;
    }

    text_undo_op_t op = {
        .is_insert = false,
        .pos = (uint32_t)pos,
        .len = (uint32_t)len,
        .buf_off = del_off,
        .cursor_before = (uint32_t)(pos + len),
        .cursor_after = (uint32_t)pos,
        .timestamp_ms = now_ms(),
    };
    push_undo(doc, &op);
    doc->redo_count = 0;

    text_wrap_on_edit(doc, pos, len, 0);
    return ESP_OK;
}

bool text_doc_undo(text_doc_t *doc, size_t *out_cursor)
{
    if (doc == NULL || doc->undo_count == 0) {
        return false;
    }

    text_undo_op_t op = doc->undo_ops[--doc->undo_count];
    if (op.is_insert) {
        if (raw_delete(doc, op.pos, op.len) != ESP_OK) {
            return false;
        }
        text_wrap_on_edit(doc, op.pos, op.len, 0);
    } else {
        if (!ensure_add_cap(doc, op.len)) {
            return false;
        }
        uint32_t add_off = (uint32_t)doc->add_len;
        memcpy(doc->add_buf + add_off, doc->del_buf + op.buf_off, op.len);
        doc->add_len += op.len;
        if (raw_insert_from_add(doc, op.pos, add_off, op.len) != ESP_OK) {
            return false;
        }
        op.buf_off = add_off;
        text_wrap_on_edit(doc, op.pos, 0, op.len);
    }

    push_redo(doc, &op);
    if (out_cursor) {
        *out_cursor = op.cursor_before;
    }
    return true;
}

bool text_doc_redo(text_doc_t *doc, size_t *out_cursor)
{
    if (doc == NULL || doc->redo_count == 0) {
        return false;
    }

    text_undo_op_t op = doc->redo_ops[--doc->redo_count];
    if (op.is_insert) {
        if (raw_insert_from_add(doc, op.pos, op.buf_off, op.len) != ESP_OK) {
            return false;
        }
        text_wrap_on_edit(doc, op.pos, 0, op.len);
    } else {
        if (raw_delete(doc, op.pos, op.len) != ESP_OK) {
            return false;
        }
        text_wrap_on_edit(doc, op.pos, op.len, 0);
    }

    push_undo(doc, &op);
    if (out_cursor) {
        *out_cursor = op.cursor_after;
    }
    return true;
}

size_t text_doc_read_slice(text_doc_t *doc, size_t pos, size_t len, char *out_buf)
{
    if (doc == NULL || out_buf == NULL) {
        return 0;
    }
    if (pos >= doc->total_len || len == 0) {
        out_buf[0] = '\0';
        return 0;
    }
    if (pos + len > doc->total_len) {
        len = doc->total_len - pos;
    }

    size_t p_start = 0;
    size_t idx = find_piece(doc, pos, &p_start);
    size_t copied = 0;

    while (copied < len && idx < doc->piece_count) {
        const text_piece_t *pc = &doc->pieces[idx];
        size_t in_off = (pos + copied) - p_start;
        size_t avail = pc->len - in_off;
        size_t take = (len - copied < avail) ? (len - copied) : avail;

        memcpy(out_buf + copied, piece_ptr(doc, pc) + in_off, take);
        copied += take;
        p_start += pc->len;
        idx++;
    }

    out_buf[copied] = '\0';
    return copied;
}

char text_doc_char_at(text_doc_t *doc, size_t pos)
{
    if (doc == NULL || pos >= doc->total_len) {
        return '\0';
    }
    size_t p_start = 0;
    size_t idx = find_piece(doc, pos, &p_start);
    if (idx >= doc->piece_count) {
        return '\0';
    }
    const text_piece_t *pc = &doc->pieces[idx];
    return piece_ptr(doc, pc)[pos - p_start];
}

size_t text_doc_prev_word(text_doc_t *doc, size_t pos)
{
    if (doc == NULL || pos == 0) {
        return 0;
    }
    if (pos > doc->total_len) {
        pos = doc->total_len;
    }
    while (pos > 0 && isspace((unsigned char)text_doc_char_at(doc, pos - 1))) {
        pos--;
    }
    while (pos > 0 && !isspace((unsigned char)text_doc_char_at(doc, pos - 1))) {
        pos--;
    }
    return pos;
}

size_t text_doc_next_word(text_doc_t *doc, size_t pos)
{
    if (doc == NULL) {
        return 0;
    }
    size_t n = doc->total_len;
    if (pos >= n) {
        return n;
    }
    while (pos < n && !isspace((unsigned char)text_doc_char_at(doc, pos))) {
        pos++;
    }
    while (pos < n && isspace((unsigned char)text_doc_char_at(doc, pos))) {
        pos++;
    }
    return pos;
}
