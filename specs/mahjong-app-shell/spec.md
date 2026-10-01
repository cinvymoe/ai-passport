<p align="right">
  <a href="spec.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# mahjong-app-shell

## Purpose

The mahjong-app-shell capability defines the device shell behavior after the product becomes a dedicated mahjong scorer: direct boot into the scorer, battery visibility, home information hierarchy, and focus feedback.

## Requirements

### Requirement: R1 Direct Boot Into Scorer

The system SHALL, after `app_main` completes BSP/LVGL initialization, enter the mahjong scorer page directly (`demo_mahjong_enter` + `demo_mahjong_start`) without rendering any demo menu or requiring a key press. The demo menu, `DEMOS[]` table entries other than Mahjong, and the OK-long-press exit-to-menu hook SHALL be removed.

#### Scenario: Power on lands on scorer home

- **WHEN** the device powers on and initialization succeeds
- **THEN** the mahjong HOME screen (title, nickname, score, menu entries give-points/adjust/settings) is visible without any key press

#### Scenario: OK long-press does not leave the app

- **WHEN** the user holds OK for longer than the long-press threshold on any scorer page
- **THEN** no demo menu appears and the scorer app remains active

### Requirement: R2 Battery Level Indicator

The HOME page SHALL display the battery state of charge in its top-right corner as a percentage string obtained from `bsp_battery_soc()` (`components/bsp/include/bsp_battery.h:16`). The value SHALL refresh at least every 5 seconds via an `lv_timer`, SHALL render in red when below 20 %, and SHALL render as `--` when `bsp_battery_soc()` returns -1. The timer MUST be deleted before the page is destroyed.

#### Scenario: Normal level

- **WHEN** `bsp_battery_soc()` returns 73 while HOME is visible
- **THEN** the top-right corner shows `73%` in the default text color

#### Scenario: Low level

- **WHEN** `bsp_battery_soc()` returns 15
- **THEN** the indicator shows `15%` in red

#### Scenario: Read failure

- **WHEN** `bsp_battery_soc()` returns -1
- **THEN** the indicator shows `--`

### Requirement: R3 Home Focus Indicator Follows Navigation

On the HOME page the gold focus highlight SHALL be applied to exactly the currently focused menu entry (give-points, adjust, settings). Pressing UP or DOWN SHALL move the highlight to the newly focused entry in the same frame, using the existing `st_card_focus` focused-state style (`main/demo_mahjong.c:273`), and SHALL call `lv_obj_invalidate` on both the previously and newly focused objects.

#### Scenario: Move from give-points to adjust

- **WHEN** the focus is on give-points and the user presses DOWN
- **THEN** the gold highlight appears on adjust and is removed from give-points

### Requirement: R4 Home Information Hierarchy

The HOME page SHALL show, in one glance without scrolling: the device nickname, the current score with the points unit, and the three menu entries. The nickname SHALL be rendered in at least `app_font_20` and SHALL update immediately after a nickname change from the web configuration page.

#### Scenario: Nickname visible

- **WHEN** the stored nickname is `MJ-1A2B` and HOME is rendered
- **THEN** `MJ-1A2B` is visible on screen together with the score

### Requirement: R5 Compute Table Stays In Viewport

The give-points (compute) page SHALL keep every selector row, the pay-amount bar, and the send button fully inside the 240×320 viewport in all selection states, including when the fu row is hidden for han ≥ 5. Row height SHALL be at least 40 px and selector values SHALL use `app_font_20` or larger.

#### Scenario: Five-row layout

- **WHEN** han < 5 so all five selector rows are visible
- **THEN** the send button's bottom edge is ≤ 320 and no row overlaps another

#### Scenario: Four-row layout

- **WHEN** han ≥ 5 hides the fu row
- **THEN** the remaining four rows, pay bar, and send button remain fully visible

### Requirement: R6 Compute Page Text Integrity

The give-points (compute) page SHALL render every row title and value completely — no clipped or truncated glyphs — for all selector states, including the longest titles (opponent/self rows). Row layout SHALL reserve enough width for the rendered text at `app_font_20`, and the page SHALL provide a back button in its top-left corner that returns to HOME.

#### Scenario: Long titles fully visible

- **WHEN** the compute page renders the opponent and self selector rows
- **THEN** every title glyph is fully inside its row card with no clipping

#### Scenario: Back to HOME

- **WHEN** the user activates the top-left back button on the compute page
- **THEN** the HOME page is shown

### Requirement: R7 Sending State Manual Cancel

While the sending page (SENDING) is active, pressing any of UP/DOWN/OK SHALL cancel the in-flight transfer attempt and return to the compute page, using the same teardown path as the existing timeout cancellation. After a manual cancel, no COMMITTED acceptance SHALL be applied for that attempt, and the local score SHALL be unchanged.

#### Scenario: Manual cancel mid-send

- **WHEN** the sending page is waiting for peer confirmation and the user presses OK
- **THEN** the attempt is cancelled, the compute page is shown, and the local score equals the pre-send value

#### Scenario: Timeout path unchanged

- **WHEN** no key is pressed and the confirmation window expires
- **THEN** the existing timeout cancellation runs as before

### Requirement: R8 Consistent Back Navigation

Every sub-page entered from HOME (give-points, adjust, settings) SHALL present a visually consistent back button in its top-left corner labeled "back". The ignore label (MJT_IGNORE) SHALL be removed from all navigation roles.

#### Scenario: Uniform back affordance

- **WHEN** the user opens give-points, adjust, and settings in turn
- **THEN** each page shows the same-styled top-left back button, and activating it returns to HOME

### Requirement: R9 CJK Nickname Rendering

Every surface that displays a nickname — the HOME nickname label, the SETTINGS page nickname, and the peer nickname inside the adjustment-reminder popup — SHALL render GB2312 Chinese nicknames correctly using the full-GB2312 bitmap font `app_font_cjk_20`, and SHALL render mixed ASCII+CJK nicknames in the same label. Nickname byte length is bounded to 15 bytes of UTF-8 (protocol name field is 16 bytes).

#### Scenario: Chinese nickname on HOME

- **WHEN** the stored nickname is a 4-character CJK nickname and HOME is rendered
- **THEN** all four characters are visible, not replaced by `0` or blank glyphs

#### Scenario: Peer Chinese nickname in reminder popup

- **WHEN** an ADJUST frame arrives from a peer with a 4-character CJK nickname
- **THEN** the reminder popup shows the CJK nickname correctly

#### Scenario: Legacy ASCII nickname unaffected

- **WHEN** the stored nickname is `MJ-1A2B` or `Cinvy`
- **THEN** it renders exactly as stored (case and dash preserved)
