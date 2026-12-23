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
 *                  (polvo companion, original sprite) animated until the display blanks.
 * Right (peripheral): while typing -> split link + battery,
 *                     when idle -> FlipKin logo drawn horizontally (128x32), animated
 *                     ("reading a page") until the display blanks.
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

#include <zmk/activity.h>
#include <zmk/display.h>
#include <zmk/event_manager.h>
#include <zmk/events/activity_state_changed.h>
#include <zmk/events/position_state_changed.h>

/* The Caps Lock badge lives on the right half; the left one only forwards the state. */
#define SHOW_CAPS                                                                                  \
    (IS_ENABLED(CONFIG_ZMK_SPLIT_PERIPHERAL_HID_INDICATORS) &&                                     \
     !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL))

#if SHOW_CAPS
#include <dt-bindings/zmk/hid_usage.h>
#include <zmk/events/hid_indicators_changed.h>
#endif

#define PHYS_W 128
#define PHYS_H 32
#define PORT_W 32  /* portrait width  */
#define PORT_H 128 /* portrait height */

static lv_obj_t *fb_img;

/* Direct 1-bit framebuffer shown by a plain lv_image (no lv_canvas, no L8 buffer):
 * 8-byte 2-entry BGRA palette + 16 bytes/row * 32 rows = 520 bytes.
 *
 * The Corne panel is declared "inversion-on", so on this display LVGL *white* ends up as
 * dark pixels and LVGL *black* as lit pixels (that is why ZMK's stock screen uses a light
 * theme). Bit 1 in our framebuffer means "lit", hence index 0 = white and index 1 = black. */
#define FB_STRIDE (PHYS_W / 8)
#define FB_PALETTE 8
static LV_ATTRIBUTE_MEM_ALIGN uint8_t fb_buf[FB_PALETTE + FB_STRIDE * PHYS_H] = {
    0xFF, 0xFF, 0xFF, 0xFF, /* index 0: dark pixel */
    0x00, 0x00, 0x00, 0xFF, /* index 1: lit pixel  */
};

static lv_image_dsc_t fb_dsc = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_I1,
        .flags = 0,
        .w = PHYS_W,
        .h = PHYS_H,
        .stride = FB_STRIDE,
    },
    .data_size = sizeof(fb_buf),
    .data = fb_buf,
};

/* ---------------------------------------------------------------- pixels */

static inline void phys_px(int x, int y, bool on) {
    if (x < 0 || x >= PHYS_W || y < 0 || y >= PHYS_H) {
        return;
    }
    uint8_t *b = &fb_buf[FB_PALETTE + y * FB_STRIDE + (x >> 3)];
    uint8_t mask = 0x80 >> (x & 7);
    if (on) {
        *b |= mask;
    } else {
        *b &= (uint8_t)~mask;
    }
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

static void port_text_px(const char *s, int x, int top, int scale, bool on) {
    for (; *s; s++) {
        const uint8_t *rows = glyph_rows(*s);
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 5; c++) {
                if (rows[r] & (0x10 >> c)) {
                    for (int dy = 0; dy < scale; dy++) {
                        for (int dx = 0; dx < scale; dx++) {
                            port_px(x + c * scale + dx, top + r * scale + dy, on);
                        }
                    }
                }
            }
        }
        x += 6 * scale;
    }
}

static void port_text_centered(const char *s, int top, int scale) {
    port_text_px(s, (PORT_W - text_width(s, scale)) / 2, top, scale, true);
}

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)

/* FlipKin pet (polvo companheiro), 16x12, from the FlipKin console sprite (app/pets/polvo.mjs):
 * '#' always lit, 'e' eyelid (lit only when blinking), 'a'/'b' tentacles that alternate. */
#define PET_W 16
#define PET_H 12
#define PET_SCALE 2
#define PET_TOP 52        /* portrait y of the head at rest */
#define PET_GROUND_Y 78   /* portrait y of the dotted ground */
#define PET_FRAMES 12     /* one full loop */
#define PET_FRAME_MS 500  /* same 2 frames/s as the FlipKin console */
static const char *const flipkin_pet[PET_H] = {
    ".....######.....",
    "...##......##...",
    "..#..........#..",
    ".#..##....##..#.",
    ".#..ee....ee..#.",
    ".#............#.",
    "..#..........#..",
    "..#.########.#..",
    ".a.#.#....#.#.b.",
    "a..#..#..#..#..b",
    ".a.#.#....#.#.b.",
    "..b#........#a..",
};

static uint8_t pet_frame; /* display queue only */

/* Bubble that rises from the head and grows on the way up. age: 0..PET_FRAMES-1 */
static void draw_pet_bubble(int x, int age) {
    int y = PET_TOP - 8 - age * 4;
    int size = age < 3 ? 2 : (age < 8 ? 3 : 4);

    x += (age / 2) % 2; /* slight sway */
    for (int dy = 0; dy < size; dy++) {
        for (int dx = 0; dx < size; dx++) {
            bool edge_x = dx == 0 || dx == size - 1;
            bool edge_y = dy == 0 || dy == size - 1;
            /* size 2: dot; 3 and 4: ring without corners */
            if (size == 2 || edge_x != edge_y) {
                port_px(x + dx, y + dy, true);
            }
        }
    }
}

static void draw_pet_portrait(void) {
    char lit_tentacle = (pet_frame % 2) ? 'b' : 'a';
    bool blink = (pet_frame % 6) == 5;             /* every 3 s */
    int top = PET_TOP - ((pet_frame / 2) % 2) * 2; /* float 2 px up and down */

    for (int y = 0; y < PET_H; y++) {
        for (int x = 0; x < PET_W; x++) {
            char c = flipkin_pet[y][x];
            if (c == '#' || c == lit_tentacle || (c == 'e' && blink)) {
                for (int dy = 0; dy < PET_SCALE; dy++) {
                    for (int dx = 0; dx < PET_SCALE; dx++) {
                        port_px(x * PET_SCALE + dx, top + y * PET_SCALE + dy, true);
                    }
                }
            }
        }
    }

    for (int x = 0; x < PORT_W; x += 4) {
        port_hline(x, x + 1, PET_GROUND_Y, true);
        port_hline(x, x + 1, PET_GROUND_Y + 1, true);
    }

    draw_pet_bubble(21, pet_frame);
    draw_pet_bubble(8, (pet_frame + PET_FRAMES / 2) % PET_FRAMES);
}

#endif /* CONFIG_ZMK_SPLIT_ROLE_CENTRAL */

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
static atomic_t last_key_time; /* k_uptime_get_32() of the last key press */
static void idle_work_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(idle_work, idle_work_cb);

#if !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
/* Idle animation "reading a page": both pages get written line by line, the page flips with a
 * sparkle, and the four slanted bars rise in a wave. Everything else is the plain logo. */
#define LOGO_FRAMES 24    /* one full loop: 4.8 s */
#define LOGO_FRAME_MS 200 /* a full 512-byte update takes ~47 ms on the 100 kHz OLED bus */
#define LOGO_BARS_X 105   /* the bars are the only pixels from here to the right edge */

static uint8_t logo_frame; /* display queue only */

static void phys_fill(int x0, int x1, int y0, int y1, bool on) {
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            phys_px(x, y, on);
        }
    }
}

static const struct {
    uint8_t x, w, y0, y1;
} logo_text_lines[] = {
    {5, 7, 13, 14}, {5, 6, 16, 16}, {5, 7, 18, 18},    /* left page */
    {19, 7, 13, 14}, {19, 7, 16, 16}, {19, 5, 18, 18}, /* right page */
};

static void draw_logo_book(int frame) {
    bool flipping = frame == 18 || frame == 19;

    phys_fill(5, 11, 13, 18, false);
    phys_fill(19, 25, 13, 18, false);
    if (flipping) {
        int x = frame == 18 ? 25 : 19;
        phys_fill(x - 1, x, 11, 22, true);
    } else {
        for (int i = 0; i < ARRAY_SIZE(logo_text_lines); i++) {
            int step = CLAMP(frame - i * 3 + 1, 0, 3); /* 3 frames per line */
            int w = logo_text_lines[i].w * step / 3;
            phys_fill(logo_text_lines[i].x, logo_text_lines[i].x + w - 1, logo_text_lines[i].y0,
                      logo_text_lines[i].y1, true);
        }
    }

    if (frame >= 18 && frame <= 21) { /* big sparkle */
        phys_fill(23, 28, 5, 9, false);
        phys_fill(23, 27, 7, 7, true);
        phys_fill(25, 25, 5, 9, true);
    }
    if (frame >= 18 && frame <= 20) { /* bookmark tab hops 1 px */
        phys_fill(14, 16, 7, 9, false);
        phys_px(15, 7, true);
        phys_fill(14, 16, 8, 8, true);
    }
}

static void draw_logo_landscape(void) {
    const lv_image_dsc_t *img = &flipkin_logo;
    const uint8_t *data = img->data + 8; /* skip 2-entry BGRA palette */
    uint32_t stride = img->header.stride;
    int wave = (logo_frame / 2) % 6; /* bars up to this one are visible; this one is lifted */

    for (int y = 0; y < img->header.h && y < PHYS_H; y++) {
        int bar = -1; /* every row crosses the four bars left to right, so count the runs */
        bool prev = false;
        for (int x = 0; x < img->header.w && x < PHYS_W; x++) {
            bool on = data[y * stride + (x >> 3)] & (0x80 >> (x & 7));
            if (x < LOGO_BARS_X) {
                phys_px(x, y, on);
                continue;
            }
            if (on && !prev) {
                bar++;
            }
            prev = on;
            phys_px(x, y, on && bar < wave);
            if (on && bar == wave) {
                phys_px(x, y - 1, true);
            }
        }
    }
    draw_logo_book(logo_frame);
}
#endif

#if SHOW_CAPS
/* Caps Lock as last reported by the left half. Written from the system work queue. */
static atomic_t caps_on;

#define CAPS_TOP 98
#define CAPS_BOTTOM 116

/* Lit full-width pill with dark "CAPS"; nothing at all when Caps Lock is off. */
static void draw_caps_badge(void) {
    for (int y = CAPS_TOP; y <= CAPS_BOTTOM; y++) {
        int edge = MIN(y - CAPS_TOP, CAPS_BOTTOM - y);
        int inset = edge == 0 ? 2 : (edge == 1 ? 1 : 0);
        port_hline(1 + inset, PORT_W - 2 - inset, y, true);
    }
    port_text_px("CAPS", (PORT_W - text_width("CAPS", 1)) / 2, CAPS_TOP + 6, 1, false);
}
#endif

static void redraw(void) {
    k_mutex_lock(&st_mutex, K_FOREVER);
    struct screen_state s = st;
    k_mutex_unlock(&st_mutex);

    memset(fb_buf + FB_PALETTE, 0, FB_STRIDE * PHYS_H);

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    char buf[16];

    if (!s.show_status) {
        draw_pet_portrait();
        lv_obj_invalidate(fb_img);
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
    port_text_centered("WPM", 82, 1);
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
#if SHOW_CAPS
        if (atomic_get(&caps_on)) {
            draw_caps_badge();
        }
#endif
    }
#endif

    lv_obj_invalidate(fb_img);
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
#if SHOW_CAPS
    if (!connected) {
        atomic_set(&caps_on, 0); /* unknown without the left half, which resends it on connect */
    }
#endif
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
    uint32_t since_key = k_uptime_get_32() - (uint32_t)atomic_get(&last_key_time);
    bool show_status = since_key < IDLE_AFTER_MS;

    k_mutex_lock(&st_mutex, K_FOREVER);
    bool changed = st.show_status != show_status;
    st.show_status = show_status;
    k_mutex_unlock(&st_mutex);

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    if (!show_status) {
        /* Animate the pet only while the panel is on: ZMK blanks it when activity goes idle. */
        if (changed) {
            pet_frame = 0;
        } else if (zmk_activity_get_state() == ZMK_ACTIVITY_ACTIVE) {
            pet_frame = (pet_frame + 1) % PET_FRAMES;
        } else {
            return;
        }
        redraw();
        k_work_reschedule_for_queue(zmk_display_work_q(), &idle_work, K_MSEC(PET_FRAME_MS));
        return;
    }
#else
    if (!show_status) {
        /* Same rules for the logo on the right half. */
        if (changed) {
            logo_frame = 0;
        } else if (zmk_activity_get_state() == ZMK_ACTIVITY_ACTIVE) {
            logo_frame = (logo_frame + 1) % LOGO_FRAMES;
        } else {
            return;
        }
        redraw();
        k_work_reschedule_for_queue(zmk_display_work_q(), &idle_work, K_MSEC(LOGO_FRAME_MS));
        return;
    }
#endif

    if (changed) {
        redraw();
    }
    if (show_status) {
        k_work_reschedule_for_queue(zmk_display_work_q(), &idle_work,
                                    K_MSEC(IDLE_AFTER_MS - since_key));
    }
}

/* Key presses: on the central (left) this includes both halves; on the peripheral only its own keys. */
static int key_listener_cb(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev != NULL && ev->state) {
        atomic_set(&last_key_time, (atomic_val_t)k_uptime_get_32());
        /* The key that wakes the keyboard from deep sleep arrives before the display queue
         * exists; zmk_display_status_screen() starts the timer in that case. */
        if (zmk_display_is_initialized()) {
            k_work_reschedule_for_queue(zmk_display_work_q(), &idle_work, K_NO_WAIT);
        }
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(corne_oled_keys, key_listener_cb);
ZMK_SUBSCRIPTION(corne_oled_keys, zmk_position_state_changed);

/* Stop the pet / logo when the panel blanks (30 s) or sleeps, and resume when it lights up again. */
static int idle_anim_activity_cb(const zmk_event_t *eh) {
    const struct zmk_activity_state_changed *ev = as_zmk_activity_state_changed(eh);
    if (ev == NULL || !zmk_display_is_initialized()) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (ev->state == ZMK_ACTIVITY_ACTIVE) {
        k_work_reschedule_for_queue(zmk_display_work_q(), &idle_work, K_NO_WAIT);
    } else {
        k_work_cancel_delayable(&idle_work);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(corne_oled_idle_anim, idle_anim_activity_cb);
ZMK_SUBSCRIPTION(corne_oled_idle_anim, zmk_activity_state_changed);

#if SHOW_CAPS
/* Show the status for IDLE_AFTER_MS when Caps Lock toggles, also from the idle logo. */
static void caps_work_cb(struct k_work *work) {
    k_mutex_lock(&st_mutex, K_FOREVER);
    st.show_status = true;
    k_mutex_unlock(&st_mutex);
    redraw();
    k_work_reschedule_for_queue(zmk_display_work_q(), &idle_work, K_MSEC(IDLE_AFTER_MS));
}
static K_WORK_DEFINE(caps_work, caps_work_cb);

static int caps_listener_cb(const zmk_event_t *eh) {
    const struct zmk_hid_indicators_changed *ev = as_zmk_hid_indicators_changed(eh);
    if (ev == NULL) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    atomic_val_t on = (ev->indicators & BIT(HID_USAGE_LED_CAPS_LOCK - 1)) ? 1 : 0;
    /* Repeated reports and the other lock keys change nothing. While the panel is blanked only
     * the state is stored: the key that wakes it up draws the status with the current value. */
    if (atomic_set(&caps_on, on) != on && zmk_display_is_initialized() &&
        zmk_activity_get_state() == ZMK_ACTIVITY_ACTIVE) {
        atomic_set(&last_key_time, (atomic_val_t)k_uptime_get_32());
        k_work_submit_to_queue(zmk_display_work_q(), &caps_work);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(corne_oled_caps, caps_listener_cb);
ZMK_SUBSCRIPTION(corne_oled_caps, zmk_hid_indicators_changed);
#endif /* SHOW_CAPS */

/* ---------------------------------------------------------------- screen */

lv_obj_t *zmk_display_status_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);

    fb_img = lv_image_create(screen);
    lv_image_set_src(fb_img, &fb_dsc);
    lv_obj_align(fb_img, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_pad_all(screen, 0, 0);
    lv_obj_set_style_border_width(screen, 0, 0);
    lv_obj_set_style_bg_color(screen, lv_color_white(), 0); /* = dark on this panel */
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    atomic_set(&last_key_time, (atomic_val_t)k_uptime_get_32());
    st.show_status = true; /* show status right after power-on */

    widget_bat_init();

#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    widget_layer_init();
    widget_out_init();
    widget_wpm_init();
#else
    widget_link_init();
#endif

    redraw();
    /* After IDLE_AFTER_MS without keys, switch to the pet (left) / logo (right). */
    k_work_reschedule_for_queue(zmk_display_work_q(), &idle_work, K_MSEC(IDLE_AFTER_MS));
    return screen;
}
