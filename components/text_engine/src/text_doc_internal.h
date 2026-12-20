#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "rlcd_font.h"
#include "text_doc.h"

#define PIECE_SRC_ORIG 0
#define PIECE_SRC_ADD  1

typedef struct {
    uint8_t src;
    uint32_t off;
    uint32_t len;
} text_piece_t;

typedef struct {
    bool is_insert;
    uint32_t pos;
    uint32_t len;
    uint32_t buf_off;
    uint32_t cursor_before;
    uint32_t cursor_after;
    uint64_t timestamp_ms;
} text_undo_op_t;

typedef struct {
    uint32_t start;
    uint32_t len;
    uint8_t hard_nl;
} wrap_line_t;

struct text_doc {
    char *orig_buf;
    size_t orig_len;

    char *add_buf;
    size_t add_len;
    size_t add_cap;

    char *del_buf;
    size_t del_len;
    size_t del_cap;

    text_piece_t *pieces;
    size_t piece_count;
    size_t piece_cap;
    size_t total_len;

    /* Piece lookup cache */
    size_t hint_idx;
    size_t hint_start;

    /* Undo / Redo stacks */
    text_undo_op_t *undo_ops;
    size_t undo_count;
    size_t undo_cap;

    text_undo_op_t *redo_ops;
    size_t redo_count;
    size_t redo_cap;

    bool dirty;
    uint32_t edit_seq;

    /* Word-count cache */
    uint32_t cached_wc;
    uint32_t cached_wc_seq;

    /* Word-wrap layout cache */
    wrap_line_t *wrap_lines;
    size_t wrap_count;
    size_t wrap_cap;
    const rlcd_font_t *wrap_font;
    uint16_t wrap_width_px;
    uint32_t wrap_seq;

    /* Write-ahead journal (WAL) */
    char wal_path[256];
    char doc_path[256];
    FILE *wal_fp;
    uint32_t base_len;
    uint32_t base_crc;
    bool wal_replaying;
    bool wal_dirty_fsync;
    uint32_t wal_ops_since_fsync;
    uint64_t wal_last_fsync_ms;
};

void *text_psram_malloc(size_t sz);
void *text_psram_realloc(void *ptr, size_t sz);
char text_doc_char_at(text_doc_t *doc, size_t pos);
void text_wrap_invalidate(text_doc_t *doc);
void text_wrap_on_edit(text_doc_t *doc, size_t pos, size_t old_len, size_t new_len);
