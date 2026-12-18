#include "ble_hid_kbd.h"

#include <stddef.h>

typedef struct {
    uint8_t usage;
    char normal;
    char shifted;
    const char *name;
} hid_key_entry_t;

static const hid_key_entry_t s_keymap[] = {
    {0x04, 'a', 'A', "a"}, {0x05, 'b', 'B', "b"}, {0x06, 'c', 'C', "c"},
    {0x07, 'd', 'D', "d"}, {0x08, 'e', 'E', "e"}, {0x09, 'f', 'F', "f"},
    {0x0A, 'g', 'G', "g"}, {0x0B, 'h', 'H', "h"}, {0x0C, 'i', 'I', "i"},
    {0x0D, 'j', 'J', "j"}, {0x0E, 'k', 'K', "k"}, {0x0F, 'l', 'L', "l"},
    {0x10, 'm', 'M', "m"}, {0x11, 'n', 'N', "n"}, {0x12, 'o', 'O', "o"},
    {0x13, 'p', 'P', "p"}, {0x14, 'q', 'Q', "q"}, {0x15, 'r', 'R', "r"},
    {0x16, 's', 'S', "s"}, {0x17, 't', 'T', "t"}, {0x18, 'u', 'U', "u"},
    {0x19, 'v', 'V', "v"}, {0x1A, 'w', 'W', "w"}, {0x1B, 'x', 'X', "x"},
    {0x1C, 'y', 'Y', "y"}, {0x1D, 'z', 'Z', "z"},

    {0x1E, '1', '!', "1"}, {0x1F, '2', '@', "2"}, {0x20, '3', '#', "3"},
    {0x21, '4', '$', "4"}, {0x22, '5', '%', "5"}, {0x23, '6', '^', "6"},
    {0x24, '7', '&', "7"}, {0x25, '8', '*', "8"}, {0x26, '9', '(', "9"},
    {0x27, '0', ')', "0"},

    {0x28, '\n', '\n', "Enter"},
    {0x29, 0x1B, 0x1B, "Escape"},
    {0x2A, '\b', '\b', "Backspace"},
    {0x2B, '\t', '\t', "Tab"},
    {0x2C, ' ',  ' ',  "Space"},
    {0x2D, '-',  '_',  "-"},
    {0x2E, '=',  '+',  "="},
    {0x2F, '[',  '{',  "["},
    {0x30, ']',  '}',  "]"},
    {0x31, '\\', '|',  "\\"},
    {0x32, '#',  '~',  "#"},
    {0x33, ';',  ':',  ";"},
    {0x34, '\'', '"',  "'"},
    {0x35, '`',  '~',  "`"},
    {0x36, ',',  '<',  ","},
    {0x37, '.',  '>',  "."},
    {0x38, '/',  '?',  "/"},
    {0x39, 0,    0,    "CapsLock"},

    {0x3A, 0, 0, "F1"},  {0x3B, 0, 0, "F2"},  {0x3C, 0, 0, "F3"},  {0x3D, 0, 0, "F4"},
    {0x3E, 0, 0, "F5"},  {0x3F, 0, 0, "F6"},  {0x40, 0, 0, "F7"},  {0x41, 0, 0, "F8"},
    {0x42, 0, 0, "F9"},  {0x43, 0, 0, "F10"}, {0x44, 0, 0, "F11"}, {0x45, 0, 0, "F12"},

    {0x49, 0, 0, "Insert"},
    {0x4A, 0, 0, "Home"},
    {0x4B, 0, 0, "PageUp"},
    {0x4C, 0x7F, 0x7F, "Delete"},
    {0x4D, 0, 0, "End"},
    {0x4E, 0, 0, "PageDown"},
    {0x4F, 0, 0, "Right"},
    {0x50, 0, 0, "Left"},
    {0x51, 0, 0, "Down"},
    {0x52, 0, 0, "Up"},
    {0x58, '\n', '\n', "KP_Enter"},
};

void ble_hid_translate_usage(uint8_t usage, uint8_t modifiers, bool pressed, ble_hid_key_event_t *out)
{
    out->usage = usage;
    out->modifiers = modifiers;
    out->pressed = pressed;
    out->ascii = 0;
    out->name = "Unknown";

    bool shift = (modifiers & (BLE_HID_MOD_LSHIFT | BLE_HID_MOD_RSHIFT)) != 0;
    bool ctrl = (modifiers & (BLE_HID_MOD_LCTRL | BLE_HID_MOD_RCTRL)) != 0;
    bool alt = (modifiers & (BLE_HID_MOD_LALT | BLE_HID_MOD_RALT)) != 0;

    for (size_t i = 0; i < sizeof(s_keymap) / sizeof(s_keymap[0]); i++) {
        if (s_keymap[i].usage == usage) {
            out->name = s_keymap[i].name;
            if (!ctrl && !alt) {
                out->ascii = shift ? s_keymap[i].shifted : s_keymap[i].normal;
            }
            return;
        }
    }
}
