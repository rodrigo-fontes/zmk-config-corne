/*
 * Custom OLED status screen for the Corne (SSD1306 128x32).
 *
 * The Corne OLEDs are mounted vertically, so the stock horizontal ZMK screen is
 * drawn sideways. Like the original nice!oled firmware, we draw on a 32x128
 * portrait canvas with a crisp built-in 5x7 1-bit pixel font and rotate it 90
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

/* ---------------------------------------------------------------- 5x7 pixel font
 * Self-contained 1-bit glyphs (no LVGL font loader). Each glyph: 7 rows, low 5 bits,
 * bit 4 = leftmost column. Index = ASCII - 0x20.
 */
#define FONT_FIRST 0x20
#define FONT_LAST 0x5A
static const uint8_t font5x7[][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /*   */
    {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, /* ! */
    {0x0A,0x0A,0x00,0x00,0x00,0x00,0x00}, /* " */
    {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, /* # */
    {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, /* $ */
    {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, /* % */
    {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}, /* & */
    {0x04,0x04,0x00,0x00,0x00,0x00,0x00}, /* ' */
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, /* ( */
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, /* ) */
    {0x00,0x04,0x15,0x0E,0x15,0x04,0x00}, /* * */
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, /* + */
    {0x00,0x00,0x00,0x00,0x00,0x04,0x08}, /* , */
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, /* - */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x04}, /* . */
    {0x00,0x01,0x02,0x04,0x08,0x10,0x00}, /* / */
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, /* 2 */
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, /* 3 */
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
    {0x00,0x04,0x00,0x00,0x04,0x00,0x00}, /* : */
    {0x00,0x04,0x00,0x00,0x04,0x08,0x00}, /* ; */
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, /* < */
    {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, /* = */
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, /* > */
    {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, /* ? */
    {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E}, /* @ */
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* A */
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* B */
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* C */
    {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, /* D */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* E */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* F */
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* G */
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* H */
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* I */
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, /* J */
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* K */
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* M */
    {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, /* N */
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* O */
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* P */
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* Q */
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* R */
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* S */
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
    {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, /* W */
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* X */
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* Y */
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
};

static const uint8_t *glyph_rows(char ch) {
    if (ch >= 'a' && ch <= 'z') {
        ch -= 'a' - 'A';
    }
    if (ch < FONT_FIRST || ch > FONT_LAST) {
        ch = '?';
    }
    return font5x7[ch - FONT_FIRST];
}

/* Text width in portrait pixels: 5*scale per glyph + 1*scale spacing. */
static int text_width(const char *s, int scale) {
    int n = (int)strlen(s);
    return n == 0 ? 0 : n * 6 * scale - scale;
}

static void port_text(const char *s, int x, int top, int scale) {
    for (; *s; s++) {
        const uint8_t *rows = glyph_rows(*s);
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 5; c++) {
                if (rows[r] & (0x10 >> c)) {
                    for (int dy = 0; dy < scale; dy++) {
                        for (int dx = 0; dx < scale; dx++) {
                            port_px(x + c * scale + dx, top + r * scale + dy, true);
                        }
                    }
                }
            }
        }
        x += 6 * scale;
    }
}

static void port_text_centered(const char *s, int top, int scale) {
    port_text(s, (PORT_W - text_width(s, scale)) / 2, top, scale);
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
    port_text_centered(buf, 3, 1);
    if (s.usb_powered) {
        port_hline(8, 23, 14, true);
    }
    port_hline(2, 29, 18, true);

    /* Output: USB / BT profile + state */
    if (s.is_usb) {
        port_text_centered("USB", 23, 1);
        port_text_centered(s.connected ? "OK" : "--", 34, 1);
    } else {
        snprintf(buf, sizeof(buf), "BT%d", s.profile + 1);
        port_text_centered(buf, 23, 1);
        port_text_centered(!s.bonded ? "PAR" : (s.connected ? "OK" : "--"), 34, 1);
    }
    port_hline(2, 29, 46, true);

    /* Active layer */
    if (s.layer != NULL && s.layer[0] != '\0') {
        snprintf(buf, sizeof(buf), "%s", s.layer);
    } else {
        snprintf(buf, sizeof(buf), "L%u", s.layer_index);
    }
    buf[4] = '\0';
    if (text_width(buf, 2) <= PORT_W) {
        port_text_centered(buf, 52, 2);
    } else {
        port_text_centered(buf, 56, 1);
    }
    port_hline(2, 29, 76, true);

    /* WPM */
    port_tiny_label((PORT_W - 14) / 2, 82);
    snprintf(buf, sizeof(buf), "%d", s.wpm);
    port_text_centered(buf, 92, 2);
#else
    if (!s.show_status) {
        draw_logo_landscape();
    } else {
        char buf[16];
        port_text_centered("LINK", 8, 1);
        port_text_centered(s.split_connected ? "OK" : "--", 18, 2);
        port_hline(2, 29, 44, true);
        port_text_centered("BAT", 52, 1);
        snprintf(buf, sizeof(buf), "%u%%", s.battery);
        if (text_width(buf, 2) <= PORT_W) {
            port_text_centered(buf, 62, 2);
        } else {
            port_text_centered(buf, 66, 1);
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
        k_work_reschedule_for_queue(zmk_display_work_q(), &idle_work, K_MSEC(500));
    }
}

/* Key presses: on the central (left) this includes both halves; on the peripheral only its own keys. */
static int key_listener_cb(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev != NULL && ev->state) {
        last_key_time = k_uptime_get();
        k_work_reschedule_for_queue(zmk_display_work_q(), &idle_work, K_NO_WAIT);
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
