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

### Requirement: R3 Direct Booking on Sustained Proximity

When a valid OFFER (CRC passing, unseen tid) passes the sustained-proximity gate (the consecutive-frame streak from R2), the receiver SHALL book it immediately: add the points, persist, and send the COMMITTED (tid) frame three times, with no confirmation dialog. Any page state may receive; booking is idempotent per tid.

#### Scenario: Book on contact

- **WHEN** the devices are held together so the proximity streak completes
- **THEN** the receiver's score increases automatically, COMMITTED frames are sent, and the sender on receipt deducts the amount and shows success

#### Scenario: Never close enough

- **WHEN** the proximity streak never completes during the sending window
- **THEN** no booking happens and neither score changes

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

The page SHALL implement the `demo_entry_t` contract from `main/demo.h` as the single page descriptor (`s_mahjong_page`) in `main/main.c`; `app_main` SHALL enter it directly after BSP/LVGL initialization without a demo menu or `DEMOS[]` table. Enter/exit hold the LVGL lock; start/stop start and stop ESP-NOW and Wi-Fi without holding the lock; the key callback is non-blocking (enqueue only); before deleting the screen every task, timer, and callback that can reach the UI SHALL be stopped. Runtime behavior SHALL be covered by `tests/test_demo_mahjong_runtime.c` (demo_stubs pattern).

#### Scenario: Direct boot and teardown

- **WHEN** the firmware is built and boots, then the page is stopped
- **THEN** the page is entered directly without a menu, works, and stops cleanly without leaving stale tasks, timers, or callbacks

### Requirement: R8 Chinese UI and Glyph Coverage

The page UI SHALL use Chinese copy, rendered entirely by the purpose-built fonts in `assets/fonts/` (`app_font_20`, `app_font_40`, and the full-GB2312 `app_font_cjk_20` for nickname surfaces); the character inventories `mahjong-font-inventory.txt` and `gb2312.txt`, the lv_font_conv command and version (`fonts/gen-fonts.sh`, 1.5.3), and the glyph verification scripts (`tools/check_glyphs.py`, `tests/test_mahjong_fonts.py`) SHALL be version-controlled; before delivery every used code point SHALL be verified by glyph probing (not a placeholder). Browser-only captive-portal HTML SHALL be excluded from the device glyph inventory; no menu entry name or menu font SHALL be required.

#### Scenario: No missing glyphs

- **WHEN** the page renders all copy on home/compute/send/receive/adjust/settings screens
- **THEN** every CJK code point exists in the selected font and renders as a real glyph, not a placeholder

### Requirement: R-ADJ1 Adjust Frame Codec

The protocol module (`main/mahjong_proto.{c,h}`) SHALL define a new frame type `MJ_FRAME_ADJUST = 3` whose payload carries, in addition to the common header (`type`, `tid`): the signed adjustment amount `delta` (may be negative), the sender's resulting score `score` (may be negative), and the sender nickname `name` (≤ 16 bytes, same rule as `mj_frame_t`). Encoding and decoding SHALL round-trip exactly, including negative `delta`/`score`, and SHALL reject malformed payloads the same way existing OFFER/COMMITTED frames are rejected (CRC16 mismatch, bad length, bad type).

#### Scenario: Round-trip with negative delta

- **WHEN** a frame with `type=MJ_FRAME_ADJUST, tid=0xABCD, delta=-1000, score=29000, name="MJ-1A2B"` is encoded then decoded
- **THEN** all fields match the original values

#### Scenario: Corrupted payload rejected

- **WHEN** one payload byte is flipped after encoding
- **THEN** decoding fails with the CRC16 check

### Requirement: R-ADJ2 Broadcast On Adjust

When the user confirms an adjustment on the ADJUST page (OK on a ±100/±1000 step in `adjust_key()`), the device SHALL apply the delta to the local score (existing behavior) and SHALL broadcast a `MJ_FRAME_ADJUST` frame via `mj_transfer_send_adjust()` carrying a fresh random `tid`, the applied `delta`, the resulting local score, and the local nickname. The broadcast MUST NOT block the button callback path; if the transfer layer is not running, the adjustment still applies locally and the broadcast is skipped.

#### Scenario: Adjust +1000 broadcasts

- **WHEN** the local score is 30000 and the user confirms +1000
- **THEN** the local score becomes 31000 and one ADJUST frame with `delta=1000, score=31000` is broadcast

#### Scenario: Transfer layer stopped

- **WHEN** the transfer layer is stopped and the user confirms -100
- **THEN** the local score decreases by 100 and no frame is sent

### Requirement: R-ADJ3 Peer Reminder Popup

On receiving a `MJ_FRAME_ADJUST` frame, the device SHALL apply `tid` de-duplication (same rule as OFFER) and, for a new `tid`, display a modal popup showing the peer nickname, the signed delta with ± sign, and the peer's resulting score (text equivalent to "peer adjusted ±X points, current score Y"). The popup SHALL NOT apply the RSSI distance gate (reminders are informational), SHALL NOT modify the local score, and SHALL be dismissed by any of UP/DOWN/OK. While the popup is visible, incoming OFFER frames SHALL be dropped (the existing `handle_frame()` receive path drops incoming frames while a popup is visible).

#### Scenario: New adjustment reminder

- **WHEN** an ADJUST frame arrives with a previously unseen `tid`, `delta=-1000, score=29000, name="MJ-1A2B"`
- **THEN** a popup shows `MJ-1A2B`, `-1000`, and `29000`, and the local score is unchanged

#### Scenario: Duplicate tid suppressed

- **WHEN** the same ADJUST frame (`tid` already seen) arrives again
- **THEN** no popup is shown
