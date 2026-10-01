<p align="right">
  <a href="spec.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# mahjong-auto-sleep

## Purpose

mahjong-auto-sleep capability delta: the mahjong app turns the screen off and enters ESP32-C3 deep sleep after 30 seconds of inactivity to save power; any physical key wakes the device; the web-provisioning flow is exempt; sleep is refused while a key is held.

## Requirements

### Requirement: R1 Idle Auto Deep Sleep

The mahjong app SHALL turn the screen off and enter deep sleep after 30 000 ms (inclusive) of idle time since the last key event: backlight off and panel Sleep In are performed by `bsp_display_prepare_deep_sleep()`, followed by `esp_deep_sleep_start()`. Idle time SHALL be computed from key-event timestamps (every key event reports through `on_key`), and the polling granularity SHALL NOT exceed 1 s.

#### Scenario: Sleeps after 10 s of no input

- **WHEN** the device rests on mahjong HOME with no key event for 30 000 ms
- **THEN** the backlight turns off, the panel enters Sleep In, and the chip enters deep sleep (current drops to deep-sleep level)

#### Scenario: Continuous use never sleeps

- **WHEN** the user keeps pressing keys with gaps below 30 000 ms
- **THEN** the device stays awake with the screen on and never enters sleep

### Requirement: R2 Any-Key Wake-Up Straight To Mahjong HOME

While in deep sleep, any physical key (UP/DOWN/OK, electrically OR-ed onto GPIO0) SHALL wake the device; wake-up SHALL be equivalent to a normal reboot that enters mahjong HOME through the existing boot path, with the wake cause recorded by the existing log. After wake-up the device SHALL be operational without any manual navigation.

#### Scenario: Key wake from deep sleep

- **WHEN** the device is in deep sleep and the user short-presses any key
- **THEN** the device reboots into mahjong HOME and the log prints the GPIO wake cause

#### Scenario: Wake lands in the app

- **WHEN** the wake reboot completes
- **THEN** the current page is mahjong HOME with no menu in between; the previous scoring session is not restored (inherent cost of deep sleep)

### Requirement: R3 Webconf Exemption From Auto Sleep

While the web-provisioning flow is active (`demo_mahjong_busy()` true, i.e. `s_webconf_active`) auto sleep SHALL NOT trigger; the exemption applies only while provisioning is alive, and idle accounting resumes after it ends (timed from the last key event).

#### Scenario: No sleep during phone provisioning

- **WHEN** the user operates the provisioning web page from a phone for over 30 seconds with no key press on the device
- **THEN** the device stays awake with the screen on and the provisioning httpd/DNS services are not interrupted

#### Scenario: Accounting resumes after provisioning ends

- **WHEN** provisioning ends and more than 30 000 ms have passed since the last key event
- **THEN** the device enters deep sleep on the next poll cycle

### Requirement: R4 Refuse Sleep While A Key Is Held

When idle reaches 30 000 ms and a key is held at poll time (ADC divider reading below the released threshold) the device SHALL NOT enter sleep, and SHALL re-evaluate on subsequent polls; sleep happens only after the key is released with the idle condition still satisfied. Releasing the shared ADC unit for the pad handover SHALL happen after the held check completes, and the GPIO0 level after handover SHALL be logged.

#### Scenario: Held key blocks sleep

- **WHEN** idle reaches 30 000 ms while the user holds the OK key
- **THEN** this poll does not sleep; after the user releases, with no further input, the device enters deep sleep

#### Scenario: Pad handover level logged

- **WHEN** the ADC is released and GPIO0 is reconfigured as a digital input with pull-up before deep sleep
- **THEN** the log records the post-handover GPIO0 level (1 with no key pressed)

### Requirement: R5 Shutdown Order Matches The Proven Deep-Sleep Contract

Auto deep sleep SHALL execute in the following order and SHALL NOT start earlier than the page teardown: stop the mahjong page task/timers/radio (`demo_mahjong_stop`) → `bsp_battery_sleep` → `bsp_audio_sleep` → `bsp_audio_prepare_deep_sleep` → `bsp_i2c_prepare_deep_sleep` → `bsp_display_prepare_deep_sleep` under `bsp_lvgl_lock` → `bsp_button_prepare_deep_sleep` (release ADC, hand GPIO0 back as digital input with pull-up) → `esp_deep_sleep_enable_gpio_wakeup(1ULL<<0, ESP_GPIO_WAKEUP_GPIO_LOW)` → `esp_deep_sleep_start`; an unexpected return from deep sleep SHALL call `esp_restart()`. The order SHALL be enforced by the static contract test (tests/test_deep_sleep_contract.py) against app_power.c and bsp_button.c sources.

#### Scenario: Static contract validation passes

- **WHEN** `./tools/validate.sh --static` runs
- **THEN** the deep-sleep shutdown order contract test passes against the new app_power.c and bsp_button.c call order

#### Scenario: Page stops before peripherals

- **WHEN** the auto deep-sleep flow starts
- **THEN** the mahjong page task and the ESP-NOW radio stop before any peripheral deep-sleep preparation, and no task touches the UI outside the LVGL lock

### Requirement: R6 Trigger Ignores Battle-Link State

The auto-sleep decision SHALL consist of exactly idle time, provisioning exemption, and key-held; it SHALL NOT be exempted or delayed by ESP-NOW battle-link, send-wait, or any other radio state. Missed peer frames during deep sleep SHALL be an accepted consequence and impose no implementation constraint.

#### Scenario: Sleeps while linked

- **WHEN** a two-device battle link is up and the device sees no key event for 30 000 ms
- **THEN** the device still turns the screen off and enters deep sleep (subsequent peer frames are lost)
