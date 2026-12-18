#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Per-glyph bitmap metrics (1-bit packed MSB-first row-major bitmap).
 */
typedef struct {
    uint16_t data_offset; /* Byte offset into font->bitmap */
    uint8_t width;        /* Bitmap width in pixels */
    uint8_t height;       /* Bitmap height in pixels */
    int8_t x_offset;      /* Horizontal bearing from cursor X */
    int8_t y_offset;      /* Vertical bearing from line top */
    uint8_t x_advance;    /* Cursor advance in pixels */
} rlcd_glyph_t;

/**
 * Font descriptor supporting both fixed-width and proportional bitmap fonts,
 * built-in or dynamically loaded from storage.
 */
typedef struct {
    const char *name;           /* Unique font ID, e.g. "mono-16" */
    const char *display_name;   /* Human-friendly name, e.g. "DejaVu Mono 16" */
    uint8_t line_height;        /* Recommended line advance in pixels */
    uint8_t baseline;           /* Baseline offset from line top */
    uint8_t first_char;         /* First supported codepoint (typically 0x20) */
    uint8_t last_char;          /* Last supported codepoint (typically 0x7E) */
    bool monospace;             /* True if every glyph shares x_advance */
    const rlcd_glyph_t *glyphs; /* Array of (last_char - first_char + 1) entries */
    const uint8_t *bitmap;      /* Packed 1-bit MSB-first row-major glyph bitmaps */
} rlcd_font_t;

/** Register built-in fonts and initialize the font registry. */
void rlcd_fonts_init(void);

/** Register an additional font (e.g., loaded from LittleFS/SD). Returns false if full or duplicate. */
bool rlcd_font_register(const rlcd_font_t *font);

/** Find a registered font by name (case-sensitive). Returns NULL if not found. */
const rlcd_font_t *rlcd_font_find(const char *name);

/** Return the default font ("mono-20b"). */
const rlcd_font_t *rlcd_font_default(void);

/** Enumerate registered fonts. */
size_t rlcd_font_count(void);
const rlcd_font_t *rlcd_font_at(size_t index);

/** Look up glyph metrics for an ASCII/Latin byte; falls back to '?' or space. */
const rlcd_glyph_t *rlcd_font_get_glyph(const rlcd_font_t *font, uint8_t ch);

/** Measure pixel width of a UTF-8/ASCII string using the given font. */
int rlcd_font_measure_text(const rlcd_font_t *font, const char *text);

#ifdef __cplusplus
}
#endif
