<p align="right">
  <a href="spec.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# mahjong-score-transfer

## Purpose

The mahjong-score-transfer capability documents the published behavior for users and maintainers.

## Requirements

### Requirement: R1 Score Calculation

The system SHALL compute the sending side's payment from (han, fu, ron/tsumo, whether the opponent is the dealer, whether this side is the dealer) using the standard riichi score table: base points b = fu × 2^(han+2), capped at 2000; for han ≥ 5 fixed tiers apply (child ron totals): han 5 = 8000, han 6-7 = 12000, han 8-9 = 16000, han 10-11 = 18000, han 12 and above (including yakuman) = 32000. Ron total = b×4 (opponent is child) or b×6 (opponent is dealer); for tsumo this side pays ceil100(b×2) (opponent dealer, or this side dealer with opponent child) or ceil100(b) (both children). All amounts SHALL round up to the nearest 100 points. Invalid combinations SHALL return an error instead of a guess.

The score engine SHALL be a pure C11 module (`main/mahjong_score.{c,h}`) with no ESP-IDF or LVGL dependency, covered by host tests in `tests/test_mahjong_score.c`.

Fu selection validity: 20 fu is selectable only for tsumo; 25 fu only for han 2-4; for han ≥ 5 fu is not selectable. The UI SHALL disable invalid entries via `mj_fu_valid()`.

#### Scenario: Child ron, 30 fu 4 han

- **WHEN** the input is han=4, fu=30, ron, opponent=child, sender=child
- **THEN** payment = 7700 (b=1920, ×4=7680, ceil100)

#### Scenario: Dealer ron, 30 fu 4 han

- **WHEN** the input is han=4, fu=30, ron, opponent=dealer, sender=child
- **THEN** payment = 11600 (b=1920, ×6=11520, ceil100)

#### Scenario: Child tsumo, sender pays child share, 30 fu 3 han

- **WHEN** the input is han=3, fu=30, tsumo, opponent=child, sender=child
- **THEN** payment = 1000 (b=960, ceil100)

#### Scenario: Child tsumo, sender pays dealer share, 30 fu 3 han

- **WHEN** the input is han=3, fu=30, tsumo, opponent=child, sender=dealer
- **THEN** payment = 2000 (b=960, ×2=1920, ceil100)

#### Scenario: Dealer tsumo, 30 fu 4 han

- **WHEN** the input is han=4, fu=30, tsumo, opponent=dealer (sender is necessarily child)
- **THEN** payment = 3900 (b=1920, ×2=3840, ceil100)

#### Scenario: Mangan cap, 40 fu 4 han and 70 fu 3 han

- **WHEN** the inputs are (han=4, fu=40, ron, opponent=child) and (han=3, fu=70, ron, opponent=child)
- **THEN** both payments are 8000 (b ≥ 2000 triggers mangan)

#### Scenario: Tier table

- **WHEN** the input is ron, opponent=child, with han 5/6/8/10/13 in turn
- **THEN** payments are 8000/12000/16000/18000/32000; with opponent=dealer 12000/18000/24000/27000/48000; tsumo follows the tier conversion (for example han 5, opponent dealer, sender child → 4000)

#### Scenario: Chiitoitsu 25 fu 2 han

- **WHEN** the input is han=2, fu=25, ron, opponent=child
- **THEN** payment = 1600 (b=400, ×4)

#### Scenario: Invalid combination

- **WHEN** the input has fu=20 with ron
- **THEN** the calculation returns an error (-1) and the UI entry is unselectable

#### Scenario: For han ≥ 5, fu is unselectable but the calculation uses the tier

- **WHEN** the programmatic input is han=5, fu=25 (reachable via chiitoitsu plus dora)
- **THEN** the fu selector is unselectable (`mj_fu_valid` is false) and `mj_payment` returns 8000 by the mangan tier, not an error

### Requirement: R2 ESP-NOW Proximity Transfer

When both devices are on the scorer page, the system SHALL exchange protocol frames over ESP-NOW (default channel 1) with no Wi-Fi association or pairing. While on the sending screen the sender SHALL broadcast OFFER frames (tid, amount, nickname) at about 5 Hz. The receiver SHALL accept only OFFER frames with RSSI ≥ `MJ_RSSI_THRESHOLD_DBM` (default -45 dBm, a compile-time constant); frames below the threshold SHALL be silently ignored while the sender UI shows a move-closer hint.

ESP-NOW/Wi-Fi initialization SHALL reuse `demo_radio_nvs_prepare()` and `demo_radio_network_prepare()` following the start/stop and resource-release pattern of `demo_wifi.c`; page exit SHALL fully deinitialize (esp_now_deinit, wifi_stop/deinit) with no leakage across repeated page entries.

#### Scenario: Give points up close

- **WHEN** two devices are a few centimeters apart, both on the page, and the sender enters the sending screen
- **THEN** the receiver shows the confirmation dialog within 1 second (opponent nickname plus amount), the sender stops broadcasting and shows success, and both score changes agree

#### Scenario: Too far apart

- **WHEN** the two devices are more than about 1 meter apart
- **THEN** the receiver shows no dialog; the sender keeps showing the move-closer hint and neither score changes

#### Scenario: Page-exit cleanup

- **WHEN** the user exits the page mid send/receive and re-enters
- **THEN** the transport stack restarts cleanly with no port or task leakage and the page works

### Requirement: R3 Receive Confirmation

On a valid OFFER (RSSI above threshold, CRC passing, unseen tid) the receiver SHALL show a dialog with the sender's nickname and amount; pressing OK SHALL immediately add the points and send the COMMITTED (tid) frame three times; pressing UP SHALL ignore the offer (no reply, UI returns to home). While the dialog is open the page SHALL suspend accepting new OFFER frames.

#### Scenario: Confirm and book

- **WHEN** the receiver presses OK on an OFFER
- **THEN** the receiver's score increases by the amount, COMMITTED frames are sent, and the sender on receipt deducts the amount and shows success

#### Scenario: Reject

- **WHEN** the receiver presses UP (ignore) on an OFFER
- **THEN** neither score changes and the sender reports unconfirmed after timeout

### Requirement: R4 Transfer Idempotency and Consistency

A given tid SHALL take effect at most once on either side: the receiver records recent tids so a repeated OFFER (same tid) triggers no second dialog and no second credit; the sender deducts only once for repeated COMMITTED (same tid). Frame encoding SHALL include a CRC16-CCITT check; frames failing the check or with a version mismatch SHALL be dropped. Protocol constants, codec, tid de-duplication, and the RSSI decision SHALL live in the pure module `main/mahjong_proto.{c,h}` with host tests in `tests/test_mahjong_proto.c`.

#### Scenario: Repeated COMMITTED

- **WHEN** the sender receives 3 COMMITTED frames for the same tid
- **THEN** points are deducted once

#### Scenario: Repeated OFFER

- **WHEN** the receiver receives the same-tid OFFER again after booking
- **THEN** no dialog and no additional credit

#### Scenario: Corrupt frame

- **WHEN** a frame with a wrong CRC or version arrives
- **THEN** the frame is dropped with no state change

### Requirement: R5 Score Persistence

The current score and device nickname SHALL persist in NVS (namespace `mahjong`, keys `score`/`name`); first boot SHALL initialize 30000 points and `MJ-XXXX` (XXXX being the last two MAC bytes in hex). The nickname is editable (A-Z, 0-9, length 1-8). The settings screen SHALL offer a reset-to-30000 action. Persistence SHALL be implemented in `main/mahjong_store.{c,h}` and covered by `tests/test_mahjong_store.c` (NVS stub).

#### Scenario: Survives reboot

- **WHEN** the score changes, the device reboots, and the page is opened
- **THEN** the changed score and nickname are shown

#### Scenario: Reset

- **WHEN** reset is executed on the settings screen
- **THEN** the score returns to 30000 and persists

### Requirement: R6 Manual Adjustment

The home screen SHALL provide ±100/±1000 manual adjustment; the score MAY go negative (no zero floor) and adjustments persist like transfers.

#### Scenario: Manual deduction

- **WHEN** -1000 then -100 are executed in turn
- **THEN** the score decreases by 1100, may be negative, and survives reboot

### Requirement: R7 Page Lifecycle Contract

The page SHALL implement the `demo_entry_t` contract from `main/demo.h` and register as a `DEMOS[]` entry (name "Mahjong"): enter/exit hold the LVGL lock; start/stop start and stop ESP-NOW and Wi-Fi without holding the lock; the key callback is non-blocking (enqueue only); before deleting the screen every task, timer, and callback that can reach the UI SHALL be stopped. Runtime behavior SHALL be covered by `tests/test_demo_mahjong_runtime.c` (demo_stubs pattern).

#### Scenario: Registration and re-entry

- **WHEN** the firmware is built and Mahjong is selected in the menu
- **THEN** the page works, the menu stays healthy after exit, and re-entry behaves

### Requirement: R8 Chinese UI and Glyph Coverage

The page UI SHALL use Chinese copy, rendered entirely by the purpose-built subset fonts in `assets/fonts/` (`app_font_20`, `app_font_40`); the character inventory `mahjong-font-inventory.txt` and the lv_font_conv command (with version) SHALL be version-controlled; before delivery every used code point SHALL be verified by glyph probing (not a placeholder). The menu entry name SHALL be ASCII ("Mahjong") and the existing menu fonts stay untouched.

#### Scenario: No missing glyphs

- **WHEN** the page renders all copy on home/compute/send/receive/adjust/settings screens
- **THEN** every CJK code point exists in the selected font and renders as a real glyph, not a placeholder
