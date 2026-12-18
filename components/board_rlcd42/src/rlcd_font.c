#include "rlcd_font.h"

#include <string.h>

#include "../fonts/font_fixed_18.h"
#include "../fonts/font_mono_16.h"
#include "../fonts/font_mono_16b.h"
#include "../fonts/font_mono_18.h"
#include "../fonts/font_mono_20b.h"
#include "../fonts/font_mono_22.h"
#include "../fonts/font_mono_22b.h"
#include "../fonts/font_x11_10x20.h"
#include "../fonts/font_x11_9x18.h"

#define MAX_REGISTERED_FONTS 16

static const rlcd_font_t *s_fonts[MAX_REGISTERED_FONTS];
static size_t s_font_count = 0;
static bool s_initialized = false;

void rlcd_fonts_init(void)
{
    if (s_initialized) {
        return;
    }
    s_initialized = true;
    rlcd_font_register(&font_mono_16b);
    rlcd_font_register(&font_mono_16);
    rlcd_font_register(&font_fixed_18);
    rlcd_font_register(&font_x11_9x18);
    rlcd_font_register(&font_mono_18);
    rlcd_font_register(&font_mono_20b);
    rlcd_font_register(&font_x11_10x20);
    rlcd_font_register(&font_mono_22);
    rlcd_font_register(&font_mono_22b);
}

bool rlcd_font_register(const rlcd_font_t *font)
{
    if (font == NULL || font->name == NULL || s_font_count >= MAX_REGISTERED_FONTS) {
        return false;
    }
    for (size_t i = 0; i < s_font_count; i++) {
        if (strcmp(s_fonts[i]->name, font->name) == 0) {
            return false;
        }
    }
    s_fonts[s_font_count++] = font;
    return true;
}

const rlcd_font_t *rlcd_font_find(const char *name)
{
    if (!s_initialized) {
        rlcd_fonts_init();
    }
    if (name == NULL) {
        return rlcd_font_default();
    }
    for (size_t i = 0; i < s_font_count; i++) {
        if (strcmp(s_fonts[i]->name, name) == 0) {
            return s_fonts[i];
        }
    }
    return NULL;
}

const rlcd_font_t *rlcd_font_default(void)
{
    if (!s_initialized) {
        rlcd_fonts_init();
    }
    const rlcd_font_t *def = rlcd_font_find("mono-20b");
    return def ? def : (s_font_count > 0 ? s_fonts[0] : NULL);
}

size_t rlcd_font_count(void)
{
    if (!s_initialized) {
        rlcd_fonts_init();
    }
    return s_font_count;
}

const rlcd_font_t *rlcd_font_at(size_t index)
{
    if (!s_initialized) {
        rlcd_fonts_init();
    }
    return (index < s_font_count) ? s_fonts[index] : NULL;
}

const rlcd_glyph_t *rlcd_font_get_glyph(const rlcd_font_t *font, uint8_t ch)
{
    if (ch >= font->first_char && ch <= font->last_char) {
        return &font->glyphs[ch - font->first_char];
    }
    if ('?' >= font->first_char && '?' <= font->last_char) {
        return &font->glyphs['?' - font->first_char];
    }
    return &font->glyphs[0];
}

int rlcd_font_measure_text(const rlcd_font_t *font, const char *text)
{
    if (text == NULL) {
        return 0;
    }
    if (font == NULL) {
        font = rlcd_font_default();
    }
    int width = 0;
    const unsigned char *p = (const unsigned char *)text;
    while (*p != '\0') {
        uint8_t ch = *p++;
        if (ch == '\t') {
            width += rlcd_font_get_glyph(font, ' ')->x_advance * 4;
        } else {
            width += rlcd_font_get_glyph(font, ch)->x_advance;
        }
    }
    return width;
}
