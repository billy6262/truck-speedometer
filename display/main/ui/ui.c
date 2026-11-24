#include "ui.h"
#include "ui_int.h"

#include "bsp/display.h"
#include "bsp/esp32_p4_wifi6_touch_lcd_xc.h"
#include "esp_log.h"

static const char *TAG = "ui";

static lv_obj_t *s_tiles, *s_tile[PAGE_COUNT], *s_banner;
static bool s_crit;

/* ---------------------------- styles ------------------------------------ */

/* Colors follow docs/mockups/display-styles.html. All five share one layout for
 * now. TODO(styles): the style-specific faces (VFD segments, 60s script, ...). */
static const ui_palette_t DAY[UI_STYLES] = {
    {"OEM Clean", 0x000000, 0xFFFFFF, 0x8A929C, 0x3FA7FF, 0x1C2228, 0xFFB000, 0xFF2D2D, 0x2F7BFF, false},
    {"Motorsport", 0x050505, 0xFFFFFF, 0x9A9A9A, 0x00E05A, 0x202020, 0xFFC400, 0xFF1E1E, 0x2F7BFF, false},
    {"Retro VFD", 0x00080A, 0x4DFFE0, 0x1F7F74, 0x4DFFE0, 0x04201E, 0xFFB347, 0xFF4B3A, 0x2F7BFF, false},
    {"Daylight", 0xF4F4F0, 0x101010, 0x5A5A5A, 0x0050C8, 0xD0D0CC, 0xC87800, 0xC80000, 0x0040FF, false},
    {"Retro 60s", 0x0A1412, 0xF2EAD0, 0x9C9478, 0xC9E8D8, 0x1C2C28, 0xFFB000, 0xFF3B2D, 0xFFFFFF, true},
};
static const ui_palette_t NIGHT[UI_STYLES] = {
    {"OEM Clean", 0x000000, 0xC8CCD0, 0x565C64, 0x2A6EA8, 0x12161A, 0xC88A00, 0xE02020, 0x2458C0, false},
    {"Motorsport", 0x000000, 0xFF5A2A, 0x7A3018, 0xFF5A2A, 0x1A0C08, 0xC88A00, 0xFF1E1E, 0x2458C0, false},
    {"Retro VFD", 0x000000, 0x2FB8A0, 0x145048, 0x2FB8A0, 0x021412, 0xC88A00, 0xE03A2A, 0x2458C0, false},
    {"Daylight", 0x000000, 0xE0E0E0, 0x606060, 0x3C78C8, 0x1A1A1A, 0xC88A00, 0xE02020, 0x2458C0, false},
    {"Retro 60s", 0x030806, 0xA8D8B8, 0x4C6C58, 0x78B890, 0x0C1814, 0xC88A00, 0xE03A2A, 0xD8D8D8, true},
};
const ui_palette_t *ui_pal = &DAY[0];

const ui_palette_t *ui_palette(uint8_t style, bool night) { return &(night ? NIGHT : DAY)[style < UI_STYLES ? style : 0]; }
const char *ui_style_name(uint8_t style) { return DAY[style < UI_STYLES ? style : 0].name; }

/* ---------------------------- helpers ----------------------------------- */

lv_obj_t *ui_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, "");
    return l;
}

lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_t *l = ui_label(b, &lv_font_montserrat_28, 0xFFFFFF);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x24303C), 0);
    lv_obj_set_style_min_height(b, 80, 0);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    if (cb)
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    return b;
}

lv_obj_t *ui_column(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, 560, 600);
    lv_obj_center(c);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 10, 0);
    return c;
}

void ui_show(lv_obj_t *o, bool show)
{
    if (show)
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

void ui_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0)
        lv_label_set_text(label, text);
}

/* ---------------------------- confirm dialog ---------------------------- */

static lv_obj_t *s_dialog;
static ui_confirm_cb_t s_confirm_cb;
static void *s_confirm_user;

static void dialog_cb(lv_event_t *e)
{
    const bool yes = lv_event_get_user_data(e) != NULL;
    ui_confirm_cb_t cb = s_confirm_cb;
    lv_obj_delete_async(s_dialog);
    s_dialog = NULL;
    if (yes && cb)
        cb(s_confirm_user);
}

void ui_confirm(const char *text, ui_confirm_cb_t cb, void *user)
{
    lv_obj_t *l, *b;
    if (s_dialog)
        return;
    s_confirm_cb = cb;
    s_confirm_user = user;
    s_dialog = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_dialog, 600, 420);
    lv_obj_center(s_dialog);
    lv_obj_set_style_bg_color(s_dialog, lv_color_hex(0x10161C), 0);
    lv_obj_set_style_border_color(s_dialog, lv_color_hex(0x50606E), 0);
    l = ui_label(s_dialog, &lv_font_montserrat_28, 0xFFFFFF);
    lv_obj_set_width(l, 540);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, text);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 10);
    b = ui_button(s_dialog, "Cancel", dialog_cb, NULL);
    lv_obj_set_size(b, 240, 110);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    b = ui_button(s_dialog, "Confirm", dialog_cb, s_dialog);
    lv_obj_set_size(b, 240, 110);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
}

/* ---------------------------- segment digits ---------------------------- */

typedef struct
{
    char text[8];
} digits_t;

/*   a
 *  f b     bit 0 = a ... bit 6 = g
 *   g
 *  e c
 *   d      */
static const uint8_t SEG[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};

static void bar(lv_layer_t *layer, const lv_draw_rect_dsc_t *d, int32_t x, int32_t y, int32_t w, int32_t h)
{
    const lv_area_t a = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(layer, d, &a);
}

static void digits_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    const digits_t *t = (const digits_t *)lv_obj_get_user_data(o);
    lv_draw_rect_dsc_t d;
    lv_area_t box;
    const int n = (int)strlen(t->text);
    int32_t H, W, th, gap, x;
    int i;

    lv_obj_get_coords(o, &box);
    H = lv_area_get_height(&box);
    W = H * 55 / 100;
    th = H / 8;
    gap = H / 8;
    x = box.x1 + (lv_area_get_width(&box) - (n * W + (n - 1) * gap)) / 2;

    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(ui_pal->text);
    d.bg_opa = LV_OPA_COVER;
    d.radius = th / 2;
    for (i = 0; i < n; i++, x += W + gap)
    {
        const uint8_t s = t->text[i] >= '0' && t->text[i] <= '9' ? SEG[t->text[i] - '0'] : t->text[i] == '-' ? 0x40 : 0;
        const int32_t y = box.y1, half = (H - th) / 2;
        if (s & 0x01)
            bar(layer, &d, x, y, W, th);
        if (s & 0x02)
            bar(layer, &d, x + W - th, y, th, half + th);
        if (s & 0x04)
            bar(layer, &d, x + W - th, y + half, th, half + th);
        if (s & 0x08)
            bar(layer, &d, x, y + H - th, W, th);
        if (s & 0x10)
            bar(layer, &d, x, y + half, th, half + th);
        if (s & 0x20)
            bar(layer, &d, x, y, th, half + th);
        if (s & 0x40)
            bar(layer, &d, x, y + half, W, th);
    }
}

static void digits_delete(lv_event_t *e) { lv_free(lv_obj_get_user_data(lv_event_get_target_obj(e))); }

lv_obj_t *ui_digits_create(lv_obj_t *parent, int32_t w, int32_t h)
{
    lv_obj_t *o = lv_obj_create(parent);
    digits_t *t = (digits_t *)lv_malloc(sizeof *t);
    memset(t, 0, sizeof *t);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_user_data(o, t);
    lv_obj_add_event_cb(o, digits_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, digits_delete, LV_EVENT_DELETE, NULL);
    return o;
}

void ui_digits_set(lv_obj_t *o, const char *text)
{
    digits_t *t = (digits_t *)lv_obj_get_user_data(o);
    if (strncmp(t->text, text, sizeof t->text - 1) == 0)
        return;
    snprintf(t->text, sizeof t->text, "%s", text);
    lv_obj_invalidate(o);
}

/* ---------------------------- top level --------------------------------- */

void ui_goto(int page)
{
    menu_close();
    lv_tileview_set_tile(s_tiles, s_tile[page], LV_ANIM_OFF);
}

static int current_page(void)
{
    const lv_obj_t *t = lv_tileview_get_tile_active(s_tiles);
    int i;
    for (i = 0; i < PAGE_COUNT; i++)
        if (s_tile[i] == t)
            return i;
    return PAGE_DASH;
}

static void banner_cb(lv_event_t *e)
{
    app_lock();
    g_app.notes.banner = false;
    app_unlock();
}

static void refresh(lv_timer_t *timer)
{
    static const ui_palette_t *shown;
    const ui_palette_t *p;
    char note[NOTE_TEXT] = "";
    bool banner, crit = false;
    uint16_t idle_s;
    const note_t *n;
    int i, page;

    app_lock();
    p = ui_palette(g_app.out.night ? g_app.set.style_night : g_app.set.style_day, g_app.out.night);
    banner = g_app.notes.banner;
    n = app_note_at(&g_app, 0);
    if (n)
        snprintf(note, sizeof note, "%s", n->text);
    for (i = W_OILP; i <= W_OILT; i++)
        crit |= g_app.warn.w[i].state == WS_LIT;
    idle_s = g_app.set.idle_s;
    app_unlock();

    if (p != shown)
    {
        shown = ui_pal = p;
        lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(p->bg), 0);
        dash_restyle();
    }
    /* A new critical warning jumps to the dash. */
    if (crit && !s_crit)
        ui_goto(PAGE_DASH);
    s_crit = crit;
    page = current_page();
    if ((page != PAGE_DASH || menu_is_open()) && lv_display_get_inactive_time(NULL) > 1000u * idle_s)
        ui_goto(PAGE_DASH);

    if (menu_is_open())
        menu_refresh();
    else
        switch (page)
        {
        case PAGE_SENSORS:
            sensors_refresh();
            break;
        case PAGE_NOTES:
            notes_refresh();
            break;
        case PAGE_SYSTEM:
            system_refresh();
            break;
        case PAGE_GPS:
            gps_page_refresh();
            break;
        case PAGE_TRIPS:
            trips_refresh();
            break;
        default:
            dash_refresh();
            break;
        }
    ui_text(s_banner, note);
    ui_show(s_banner, banner);
}

static void build(void)
{
    static void (*const BUILD[PAGE_COUNT])(lv_obj_t *) = {dash_build, sensors_build, notes_build, system_build, gps_page_build, trips_build};
    lv_obj_t *scr = lv_screen_active();
    lv_indev_t *touch = bsp_display_get_input_dev();
    int i;

    lv_obj_set_style_bg_color(scr, lv_color_hex(ui_pal->bg), 0);
    s_tiles = lv_tileview_create(scr);
    lv_obj_set_style_bg_opa(s_tiles, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(s_tiles, LV_SCROLLBAR_MODE_OFF);
    for (i = 0; i < PAGE_COUNT; i++)
    {
        const lv_dir_t dir = (lv_dir_t)((i > 0 ? LV_DIR_LEFT : 0) | (i < PAGE_COUNT - 1 ? LV_DIR_RIGHT : 0));
        s_tile[i] = lv_tileview_add_tile(s_tiles, (uint8_t)i, 0, dir);
        BUILD[i](s_tile[i]);
    }
    s_banner = ui_label(lv_layer_top(), &lv_font_montserrat_24, 0x000000);
    lv_obj_set_style_bg_color(s_banner, lv_color_hex(0xFFC848), 0);
    lv_obj_set_style_bg_opa(s_banner, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_banner, 10, 0);
    lv_obj_set_style_radius(s_banner, 12, 0);
    lv_obj_set_style_max_width(s_banner, 520, 0);
    lv_obj_align(s_banner, LV_ALIGN_TOP_MID, 0, 90);
    lv_obj_add_flag(s_banner, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_banner, banner_cb, LV_EVENT_CLICKED, NULL);

    if (touch)
        lv_indev_set_long_press_time(touch, 800);
    lv_timer_create(refresh, 50, NULL);
}

void ui_start(void)
{
    if (!bsp_display_start())
    {
        ESP_LOGE(TAG, "display failed");
        return;
    }
    if (bsp_display_lock(1000) == ESP_OK)
    {
        build();
        bsp_display_unlock();
    }
}

void ui_brightness(uint8_t percent) { bsp_display_brightness_set(percent); }
