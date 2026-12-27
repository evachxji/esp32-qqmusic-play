#pragma once
#include <stdint.h>
#include <stdbool.h>

#define LCD_W 240
#define LCD_H 240

#define C_BG	0x10C4
#define C_CARD	0x1947
#define C_TEXT	0xF7BF
#define C_MUTED	0x8D17
#define C_GREEN	0x25AE
#define C_BLUE	0x1BDC
#define C_DARKBLUE	0x12D5
#define C_RED	0xDA89
#define C_BORDER	0x5D5F

typedef struct { int x, y, w, h; const char *title; const char *sub; uint16_t color; } btn_t;

void ui_fill_rect(int x, int y, int w, int h, uint16_t color);
void ui_draw_button(const btn_t *b, bool selected);
void ui_draw_text_center(int y, const char *str, uint16_t color);
void ui_draw_text_fit(int x, int y, const char *str, int max_w, uint16_t color);
void ui_flush(void);
int ui_poll_input(const btn_t *btns, int n_btns, bool msc_mode);
