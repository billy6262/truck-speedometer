/*
 * ui_int.h  —  shared by the UI files. Everything here runs in the LVGL task.
 * Lock order: LVGL first, then app_lock(), held only while copying.
 */
#pragma once
#include "hw.h"
#include "lvgl.h"

#define SCR 800

/* ---------------------------- styles ------------------------------------ */
typedef struct
{
    const char *name;
    uint32_t bg, text, dim, accent, track, caution, critical, beam;
    bool lamp; /* white pill lamp instead of the high-beam symbol */
} ui_palette_t;

#define UI_STYLES 5
const ui_palette_t *ui_palette(uint8_t style, bool night);
const char *ui_style_name(uint8_t style);
extern const ui_palette_t *ui_pal; /* in use */

/* ---------------------------- helpers ----------------------------------- */
lv_obj_t *ui_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color);
lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user);
lv_obj_t *ui_column(lv_obj_t *parent); /* scrolling column inside the round face */
void ui_show(lv_obj_t *o, bool show);
void ui_text(lv_obj_t *label, const char *text); /* only if it changed */

typedef void (*ui_confirm_cb_t)(void *user);
void ui_confirm(const char *text, ui_confirm_cb_t cb, void *user);

/* Big digits, drawn as segments. TODO(font): replace by a large font. */
lv_obj_t *ui_digits_create(lv_obj_t *parent, int32_t w, int32_t h);
void ui_digits_set(lv_obj_t *o, const char *text); /* digits and '-' */

/* ---------------------------- pages ------------------------------------- */
enum
{
    PAGE_DASH = 0,
    PAGE_SENSORS,
    PAGE_NOTES,
    PAGE_SYSTEM,
    PAGE_GPS,
    PAGE_TRIPS,
    PAGE_COUNT
};
void ui_goto(int page);

void dash_build(lv_obj_t *parent);
void dash_refresh(void);
void dash_restyle(void);

void sensors_build(lv_obj_t *parent);
void sensors_refresh(void);
void notes_build(lv_obj_t *parent);
void notes_refresh(void);
void system_build(lv_obj_t *parent);
void system_refresh(void);
void gps_page_build(lv_obj_t *parent);
void gps_page_refresh(void);
void trips_build(lv_obj_t *parent);
void trips_refresh(void);

void menu_open(void);
void menu_close(void);
bool menu_is_open(void);
void menu_refresh(void);
