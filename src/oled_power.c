/*
 * Keep the OLED powered.
 *
 * On the nice!nano + Corne, EXT_POWER (P0.13) feeds the VCC pin shared by the WS2812 LEDs
 * *and* the OLED. ZMK stores the last EXT_POWER state in flash. Firmware that let the RGB
 * auto-off control EXT_POWER left "off" stored there, so every later boot did:
 *
 *   EXT_POWER on -> SSD1306 init (panel flashes) -> settings_load() -> EXT_POWER off -> dark
 *
 * and the SSD1306 is never re-initialised, so it stays dark until the next reset.
 * Reflashing does not clear that value, so we store "on" before main() loads the settings.
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include <zmk/rgb_underglow.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

BUILD_ASSERT(!IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_EXT_POWER),
             "RGB underglow must not control EXT_POWER: it also powers the OLED");

#define EXT_POWER_SETTING "ext_power/state/" DEVICE_DT_NAME(DT_INST(0, zmk_ext_power_generic))

static int oled_power_keep_on(void) {
    const bool on = true;

    int err = settings_subsys_init();
    if (err == 0) {
        /* No flash write happens when the stored value is already "on". */
        err = settings_save_one(EXT_POWER_SETTING, &on, sizeof(on));
    }
    if (err) {
        LOG_ERR("Failed to store EXT_POWER state: %d", err);
    }
    return 0;
}

/* After every driver, before main() calls settings_load(). */
SYS_INIT(oled_power_keep_on, APPLICATION, 99);

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_AUTO_OFF_IDLE) && IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW_ON_START)

/* Same trap for the LEDs: the idle auto-off is stored as "off", and the keymap has no RGB
 * key to undo it. Start with the LEDs on, as CONFIG_ZMK_RGB_UNDERGLOW_ON_START asks. */
static int rgb_on_after_settings_load(void) {
    bool on = false;

    if (zmk_rgb_underglow_get_state(&on) == 0 && !on) {
        return zmk_rgb_underglow_on();
    }
    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(corne_rgb_start, "corne_rgb_start", NULL, NULL,
                               rgb_on_after_settings_load, NULL);

#endif
