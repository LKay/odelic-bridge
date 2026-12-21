#pragma once

// The board's user LED (CONFIG_ODELIC_LED_GPIO; -1 disables it). It is off in normal operation.

// Configures the pin and leaves the LED off. Call once, before the other functions.
void led_init();

// Starts the slow blink that marks setup mode or Matter pairing. Does nothing when it already runs.
void led_blink_setup();

// Stops the slow blink and turns the LED off.
void led_blink_off();

// Blinks the given number of times (default: quickly, 100 ms on and 100 ms off) and blocks until done. Stops the slow
// blink.
void led_blink_times(unsigned count, unsigned half_period_ms = 100);
