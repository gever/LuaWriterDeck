#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "rlcd_font.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct text_doc text_doc_t;

text_doc_t *text_doc_create(void);
void text_doc_destroy(text_doc_t *doc);

esp_err_t text_doc_load(text_doc_t *doc, const char *path);
esp_err_t text_doc_save_atomic(text_doc_t *doc, const char *path);
/** Allocate a PSRAM buffer containing the full normalized document text (caller must free). */
esp_err_t text_doc_export_buf(const text_doc_t *doc, char **out_buf, size_t *out_len);

/* ==================== Write-Ahead Journal (WAL) ==================== */

/** Bind a WAL file path to `doc` (creates lazily on first edit). */
void text_doc_set_wal(text_doc_t *doc, const char *wal_path, const char *doc_path);
/** Flush and fsync any pending WAL records to Flash. */
esp_err_t text_doc_wal_sync(text_doc_t *doc);
/** Close and remove the bound WAL file. */
void text_doc_wal_clear(text_doc_t *doc);

/** Inspect a WAL file without applying it; returns ESP_OK if header is valid. */
esp_err_t text_doc_wal_inspect(const char *wal_path,
                               char *out_doc_path, size_t doc_path_cap,
                               size_t *out_rec_count);

/** Replay valid WAL records onto an already-loaded `doc`. */
esp_err_t text_doc_wal_replay(text_doc_t *doc, const char *wal_path,
                              size_t *out_ops, size_t *out_last_cursor);

size_t text_doc_len(const text_doc_t *doc);
bool text_doc_dirty(const text_doc_t *doc);
uint32_t text_doc_word_count(text_doc_t *doc);

esp_err_t text_doc_insert(text_doc_t *doc, size_t pos, const char *str, size_t len);
esp_err_t text_doc_delete(text_doc_t *doc, size_t pos, size_t len);

/** Undo/Redo return true and set *out_cursor if an operation was applied. */
bool text_doc_undo(text_doc_t *doc, size_t *out_cursor);
bool text_doc_redo(text_doc_t *doc, size_t *out_cursor);

/** Read up to `len` bytes starting at `pos` into `out_buf` (null-terminated). Returns bytes copied. */
size_t text_doc_read_slice(text_doc_t *doc, size_t pos, size_t len, char *out_buf);

/** Word navigation helpers (ctrl+left / ctrl+right). */
size_t text_doc_prev_word(text_doc_t *doc, size_t pos);
size_t text_doc_next_word(text_doc_t *doc, size_t pos);

/* ==================== Word-Wrap Layout Cache ==================== */

/** Ensure wrap layout is computed for `(font, max_width_px)`. Returns visual line count (>= 1). */
size_t text_doc_layout(text_doc_t *doc, const rlcd_font_t *font, uint16_t max_width_px);
size_t text_doc_line_count(text_doc_t *doc);

/** Get 0-based visual line `line_idx`: fills `out_buf` (up to `buf_cap - 1`), plus byte start & len. */
bool text_doc_get_line(text_doc_t *doc, size_t line_idx,
                       char *out_buf, size_t buf_cap,
                       size_t *out_start, size_t *out_len);

/** Map byte offset -> 0-based visual line index, byte column, and pixel X offset. */
void text_doc_pos_to_line_col(text_doc_t *doc, size_t pos,
                              size_t *out_line, size_t *out_col_bytes, int *out_col_px);

/** Map 0-based visual line + target pixel X -> byte offset. */
size_t text_doc_line_px_to_pos(text_doc_t *doc, size_t line_idx, int target_px);

/* ==================== Fast Native Search ==================== */

/**
 * Search for `query` starting at `start_pos`.
 * Returns match byte offset, or -1 if not found.
 */
int32_t text_doc_find(text_doc_t *doc, const char *query, size_t query_len,
                      size_t start_pos, bool forward, bool case_sensitive);

#ifdef __cplusplus
}
#endif
