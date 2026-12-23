/*
 * Custom OLED status screen for the Corne (SSD1306 128x32).
 *
 * The Corne OLEDs are mounted vertically, so the stock horizontal ZMK screen is
 * drawn sideways. Like the original nice!oled firmware, we draw on a 32x128
 * portrait canvas with crisp 1-bit pixel fonts (Unscii) and rotate it 90
 * degrees onto the physical 128x32 panel.
 *
 * Left (central):  while typing -> battery %, USB/BT profile + connection, active
 *                  layer name, WPM; when idle (5 s without keys) -> FlipKin pet
 *                  (polvo companion, original 1-bit sprite from FlipKin Bit).
 * Right (peripheral): while typing -> split link + battery,
 *                     when idle -> FlipKin logo drawn horizontally (128x32).
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <string.h>
#include <stdio.h>

#include <lvgl.h>

#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#include <zmk/display.h>
#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>

#if !defined(LV_FONT_UNSCII_8) || !LV_FONT_UNSCII_8
#error "Enable CONFIG_LV_FONT_UNSCII_8"
#endif

#define PHYS_W 128
#define PHYS_H 32
#define PORT_W 32  /* portrait width  */
#define PORT_H 128 /* portrait height */

static lv_obj_t *canvas;
static LV_ATTRIBUTE_MEM_ALIGN uint8_t canvas_buf[LV_DRAW_BUF_SIZE(PHYS_W, PHYS_H, LV_COLOR_FORMAT_L8)];

/* ---------------------------------------------------------------- pixels */

static inline void phys_px(int x, int y, bool on) {
    if (x < 0 || x >= PHYS_W || y < 0 || y >= PHYS_H) {
        return;
    }
    lv_canvas_set_px(canvas, x, y, on ? lv_color_white() : lv_color_black(), LV_OPA_COVER);
}

/* Portrait -> physical, 90 degrees clockwise: (px, py) -> (127 - py, px). */
static inline void port_px(int px, int py, bool on) { phys_px(PORT_H - 1 - py, px, on); }

static void port_hline(int px0, int px1, int py, bool on) {
    for (int x = px0; x <= px1; x++) {
        port_px(x, py, on);
    }
}

/* ---------------------------------------------------------------- fonts */

static int text_width(const lv_font_t *font, const char *s) {
    int w = 0;
    for (; *s; s++) {
        lv_font_glyph_dsc_t g;
        if (lv_font_get_glyph_dsc(font, &g, (uint8_t)*s, 0)) {
            w += g.adv_w;
        }
    }
    return w;
}

/* Draw text with its top at portrait y = top. Returns advance width. */
static int port_text(const lv_font_t *font, const char *s, int x, int top) {
    int pen = x;
    int baseline = top + font->line_height - font->base_line;

    for (; *s; s++) {
        lv_font_glyph_dsc_t g;
        memset(&g, 0, sizeof(g));
        if (!lv_font_get_glyph_dsc(font, &g, (uint8_t)*s, 0)) {
            continue;
        }
        g.req_raw_bitmap = 1;
        const uint8_t *bm = lv_font_get_glyph_bitmap(&g, NULL);
        if (bm != NULL && g.box_w > 0 && g.box_h > 0) {
            int gx = pen + g.ofs_x;
            int gy = baseline - g.box_h - g.ofs_y;
            uint32_t bit = 0;
            for (int row = 0; row < g.box_h; row++) {
                for (int col = 0; col < g.box_w; col++, bit++) {
                    if (bm[bit >> 3] & (0x80 >> (bit & 7))) {
                        port_px(gx + col, gy + row, true);
                    }
                }
            }
        }
        lv_font_glyph_release_draw_data(&g);
        pen += g.adv_w;
    }
    return pen - x;
}

static void port_text_centered(const lv_font_t *font, const char *s, int top) {
    int w = text_width(font, s);
    port_text(font, s, (PORT_W - w) / 2, top);
}

/* 4x7 pixel font for small labels (portrait). */
static const uint8_t tiny_glyphs[][7] = {
    /* W */ {0x9, 0x9, 0x9, 0x9, 0x9, 0xF, 0x9},
    /* P */ {0xE, 0x9, 0x9, 0xE, 0x8, 0x8, 0x8},
    /* M */ {0x9, 0xF, 0xF, 0x9, 0x9, 0x9, 0x9},
};

static void port_tiny_label(int x, int top) {
    for (int i = 0; i < 3; i++) {
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 4; c++) {
                if (tiny_glyphs[i][r] & (0x8 >> c)) {
                    port_px(x + i * 5 + c, top + r, true);
                }
            }
        }
    }
}


/* FlipKin pet (polvo companheiro), 15x14, from flipkin-bit motor frame "parado" t=0. */
#define PET_W 15
#define PET_H 14
static const char *const flipkin_pet[PET_H] = {
    ".....######....",
    "...##......##..",
    "..#..........#.",
    ".#..##....##..#",
    ".#............#",
    ".#............#",
    "..#..........#.",
    "..#.########.#.",
    ".#.#.#....#.#..",
    "#..#..#..#..#..",
    ".#.#.#....#.#..",
    "...#........##.",
    "...............",
    "#.#.#.#.#.#.#.#",
};

static void draw_pet_portrait(void) {
    int x0 = (PORT_W - PET_W * 2) / 2;
    int y0 = (PORT_H - PET_H * 2) / 2;
    for (int y = 0; y < PET_H; y++) {
        for (int x = 0; x < PET_W; x++) {
            if (flipkin_pet[y][x] == '#') {
                for (int dy = 0; dy < 2; dy++) {
                    for (int dx = 0; dx < 2; dx++) {
                        port_px(x0 + x * 2 + dx, y0 + y * 2 + dy, true);
                    }
                }
            }
        }
    }
}

/* ---------------------------------------------------------------- state */

struct screen_state {
    uint8_t battery;
    bool usb_powered;
    bool is_usb;
    bool connected;
    bool bonded;
    int profile;
    const char *layer;
    uint8_t layer_index;
    int wpm;
    bool split_connected;
    bool show_status;
};

static struct screen_state st;
static K_MUTEX_DEFINE(st_mutex);

#if !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
extern const lv_image_dsc_t flipkin_logo;
#endif
#define IDLE_AFTER_MS 5000
static int64_t last_key_time = -1000000;
static struct k_work_delayable idle_work;

static void draw_logo_landscape(void) {
#if !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    const lv_image_dsc_t *img = &flipkin_logo;
    const uint8_t *data = img->data + 8; /* skip 2-entry BGRA palette */
    uint32_t stride = img->header.stride;
    for (int y = 0; y < img->header.h && y < PHYS_H; y++) {
        for (int x = 0; x < img->header.w && x < PHYS_W; x++) {
            bool on = data[y * stride + (x >> 3)] & (0x80 >> (x & 7));
            phys_px(x, y, on);
        }
    }
#endif
}

static void redraw(void) {
    k_mutex_lock(&st_mutex, K_FOREVER);
    struct screen_state s = st;
    k_mutex_unlock(&st_mutex);

    lv_canvas_fill_bg(canvas, lv_color_black(), LV_OPA_COVER);

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    char buf[16];

    if (!s.show_status) {
        draw_pet_portrait();
        lv_obj_invalidate(canvas);
        return;
    }
    /* Battery */
    snprintf(buf, sizeof(buf), "%u%%", s.battery);
    port_text_centered(&lv_font_unscii_8, buf, 3);
    if (s.usb_powered) {
        port_hline(8, 23, 14, true);
    }
    port_hline(2, 29, 18, true);

    /* Output: USB / BT profile + state */
    if (s.is_usb) {
        port_text_centered(&lv_font_unscii_8, "USB", 23);
        port_text_centered(&lv_font_unscii_8, s.connected ? "OK" : "--", 34);
    } else {
        snprintf(buf, sizeof(buf), "BT%d", s.profile + 1);
        port_text_centered(&lv_font_unscii_8, buf, 23);
        port_text_centered(&lv_font_unscii_8, !s.bonded ? "PAR" : (s.connected ? "OK" : "--"), 34);
    }
    port_hline(2, 29, 46, true);

    /* Active layer */
    if (s.layer != NULL && s.layer[0] != '\0') {
        snprintf(buf, sizeof(buf), "%s", s.layer);
    } else {
        snprintf(buf, sizeof(buf), "L%u", s.layer_index);
    }
    buf[4] = '\0';
    if (text_width(&lv_font_unscii_16, buf) <= PORT_W) {
        port_text_centered(&lv_font_unscii_16, buf, 54);
    } else {
        port_text_centered(&lv_font_unscii_8, buf, 58);
    }
    port_hline(2, 29, 76, true);

    /* WPM */
    port_tiny_label((PORT_W - 14) / 2, 82);
    snprintf(buf, sizeof(buf), "%d", s.wpm);
    port_text_centered(&lv_font_unscii_16, buf, 92);
#else
    if (!s.show_status) {
        draw_logo_landscape();
    } else {
        char buf[16];
        port_text_centered(&lv_font_unscii_8, "LINK", 8);
        port_text_centered(&lv_font_unscii_16, s.split_connected ? "OK" : "--", 20);
        port_hline(2, 29, 44, true);
        port_text_centered(&lv_font_unscii_8, "BAT", 52);
        snprintf(buf, sizeof(buf), "%u%%", s.battery);
        if (text_width(&lv_font_unscii_16, buf) <= PORT_W) {
            port_text_centered(&lv_font_unscii_16, buf, 64);
        } else {
            port_text_centered(&lv_font_unscii_8, buf, 66);
        }
        if (s.usb_powered) {
            port_hline(8, 23, 84, true);
        }
    }
#endif

    lv_obj_invalidate(canvas);
}

/* ---------------------------------------------------------------- listeners */

#include <zmk/events/battery_state_changed.h>
#include <zmk/battery.h>
#include <zmk/usb.h>
#include <zmk/events/usb_conn_state_changed.h>

struct battery_state {
    uint8_t level;
    bool usb_powered;
};

static void battery_update_cb(struct battery_state s) {
    k_mutex_lock(&st_mutex, K_FOREVER);
    st.battery = s.level;
    st.usb_powered = s.usb_powered;
    k_mutex_unlock(&st_mutex);
    redraw();
}

static struct battery_state battery_get_state(const zmk_event_t *eh) {
    const struct zmk_battery_state_changed *ev = as_zmk_battery_state_changed(eh);
    return (struct battery_state){
        .level = (ev != NULL) ? ev->state_of_charge : zmk_battery_state_of_charge(),
        .usb_powered = zmk_usb_is_powered(),
    };
}

ZMK_DISPLAY_WIDGET_LISTENER(widget_bat, struct battery_state, battery_update_cb, battery_get_state)
ZMK_SUBSCRIPTION(widget_bat, zmk_battery_state_changed);
ZMK_SUBSCRIPTION(widget_bat, zmk_usb_conn_state_changed);

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)

#include <zmk/events/layer_state_changed.h>
#include <zmk/events/endpoint_changed.h>
#include <zmk/events/ble_active_profile_changed.h>
#include <zmk/events/wpm_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/endpoints.h>
#include <zmk/ble.h>
#include <zmk/wpm.h>

struct layer_state {
    uint8_t index;
    const char *label;
};

static void layer_update_cb(struct layer_state s) {
    k_mutex_lock(&st_mutex, K_FOREVER);
    st.layer = s.label;
    st.layer_index = s.index;
    k_mutex_unlock(&st_mutex);
    redraw();
}

static struct layer_state layer_get_state(const zmk_event_t *eh) {
    zmk_keymap_layer_index_t index = zmk_keymap_highest_layer_active();
    return (struct layer_state){.index = index,
                                .label = zmk_keymap_layer_name(zmk_keymap_layer_index_to_id(index))};
}

ZMK_DISPLAY_WIDGET_LISTENER(widget_layer, struct layer_state, layer_update_cb, layer_get_state)
ZMK_SUBSCRIPTION(widget_layer, zmk_layer_state_changed);

struct output_state {
    struct zmk_endpoint_instance selected;
    enum zmk_transport preferred;
    bool connected;
    bool bonded;
};

static void output_update_cb(struct output_state s) {
    enum zmk_transport t = s.selected.transport;
    bool connected = t != ZMK_TRANSPORT_NONE;
    if (!connected) {
        t = s.preferred;
    }
    k_mutex_lock(&st_mutex, K_FOREVER);
    st.is_usb = (t == ZMK_TRANSPORT_USB);
    st.connected = connected && (t == ZMK_TRANSPORT_USB || s.connected);
    st.bonded = s.bonded;
    st.profile = s.selected.ble.profile_index;
    if (t == ZMK_TRANSPORT_BLE && !connected) {
        st.profile = zmk_ble_active_profile_index();
    }
    k_mutex_unlock(&st_mutex);
    redraw();
}

static struct output_state output_get_state(const zmk_event_t *eh) {
    return (struct output_state){
        .selected = zmk_endpoint_get_selected(),
        .preferred = zmk_endpoint_get_preferred_transport(),
        .connected = zmk_ble_active_profile_is_connected(),
        .bonded = !zmk_ble_active_profile_is_open(),
    };
}

ZMK_DISPLAY_WIDGET_LISTENER(widget_out, struct output_state, output_update_cb, output_get_state)
ZMK_SUBSCRIPTION(widget_out, zmk_endpoint_changed);
ZMK_SUBSCRIPTION(widget_out, zmk_ble_active_profile_changed);

static void wpm_update_cb(int wpm) {
    k_mutex_lock(&st_mutex, K_FOREVER);
    st.wpm = wpm;
    k_mutex_unlock(&st_mutex);
    redraw();
}

static int wpm_get_state(const zmk_event_t *eh) { return zmk_wpm_get_state(); }

ZMK_DISPLAY_WIDGET_LISTENER(widget_wpm, int, wpm_update_cb, wpm_get_state)
ZMK_SUBSCRIPTION(widget_wpm, zmk_wpm_state_changed);

#else /* peripheral */

#include <zmk/split/bluetooth/peripheral.h>
#include <zmk/events/split_peripheral_status_changed.h>

static void link_update_cb(bool connected) {
    k_mutex_lock(&st_mutex, K_FOREVER);
    st.split_connected = connected;
    k_mutex_unlock(&st_mutex);
    redraw();
}

static bool link_get_state(const zmk_event_t *eh) { return zmk_split_bt_peripheral_is_connected(); }

ZMK_DISPLAY_WIDGET_LISTENER(widget_link, bool, link_update_cb, link_get_state)
ZMK_SUBSCRIPTION(widget_link, zmk_split_peripheral_status_changed);


#endif /* CONFIG_ZMK_SPLIT_ROLE_CENTRAL */

static void idle_work_cb(struct k_work *work) {
    bool idle = (k_uptime_get() - last_key_time) >= IDLE_AFTER_MS;
    k_mutex_lock(&st_mutex, K_FOREVER);
    st.show_status = !idle;
    k_mutex_unlock(&st_mutex);
    redraw();
    if (!idle) {
        k_work_reschedule(&idle_work, K_MSEC(500));
    }
}

/* Key presses: on the central (left) this includes both halves; on the peripheral only its own keys. */
static int key_listener_cb(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev != NULL && ev->state) {
        last_key_time = k_uptime_get();
        k_work_reschedule(&idle_work, K_NO_WAIT);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(corne_oled_keys, key_listener_cb);
ZMK_SUBSCRIPTION(corne_oled_keys, zmk_position_state_changed);

/* ---------------------------------------------------------------- screen */

lv_obj_t *zmk_display_status_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);

    canvas = lv_canvas_create(screen);
    lv_canvas_set_buffer(canvas, canvas_buf, PHYS_W, PHYS_H, LV_COLOR_FORMAT_L8);
    lv_obj_align(canvas, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_border_width(canvas, 0, 0);
    lv_obj_set_style_pad_all(canvas, 0, 0);
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    widget_bat_init();

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    widget_layer_init();
    widget_out_init();
    widget_wpm_init();
#else
    widget_link_init();
#endif
    k_work_init_delayable(&idle_work, idle_work_cb);
    st.show_status = false;

    redraw();
    return screen;
}
