<p align="right">
  <a href="spec.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# mahjong-settings-web

## Purpose

The mahjong-settings-web capability replaces on-device nickname editing with a phone-friendly flow: entering SETTINGS starts a SoftAP with a captive-portal web page at 192.168.4.1 for nickname configuration; leaving SETTINGS turns all wireless off.

## Requirements

### Requirement: R1 SoftAP Session On Settings Entry

Entering the SETTINGS page SHALL stop the ESP-NOW transfer layer first, then start a WPA2 SoftAP whose SSID is the current device nickname (default `MJ-XXXX`, ASCII-only by construction) and whose password is a freshly generated random 10-character ASCII alphanumeric string per settings session. The page SHALL render an LVGL QR code (`lv_qrcode`, enabled via `CONFIG_LV_USE_QRCODE=y`) encoding the `WIFI:T:WPA;S:<ssid>;P:<pass>;;` payload so a phone camera joins the AP natively, and SHALL also display the text `192.168.4.1` as a manual fallback.

#### Scenario: Scan to join

- **WHEN** the user opens SETTINGS and a phone camera scans the on-screen QR code
- **THEN** the phone joins the device AP without typing any password

#### Scenario: Fresh password per session

- **WHEN** SETTINGS is entered twice (exit between)
- **THEN** the two sessions use different AP passwords

### Requirement: R2 Captive Portal

While SETTINGS is active, a captive DNS server SHALL answer every A query with the AP interface address (192.168.4.1), DHCP SHALL advertise the captive-portal URI (Option 114), and the HTTP server on port 80 SHALL redirect the platform probe paths (`/generate_204`, `/hotspot-detect.html`, `/connecttest.txt`, `/redirect`) with 302 to `/`. Only plain HTTP on port 80 is served; HTTPS requests MUST NOT be redirected.

#### Scenario: Probe path redirected

- **WHEN** a phone requests `http://captive.apple.com/hotspot-detect.html`
- **THEN** it receives a 302 to `http://192.168.4.1/` and the config page loads

### Requirement: R3 Web Nickname Configuration

`GET /` SHALL return a single HTML page showing the current nickname and one input field. `POST /save` SHALL accept `name` as a UTF-8 string of at most 15 bytes whose every character is either `[A-Za-z0-9-]` or a CJK character that has a glyph in the device font `app_font_cjk_20` (GB2312 coverage, verified via the font cmap — the authoritative charset check lives on the device); on success it SHALL persist the nickname to NVS, refresh the on-screen nickname (HOME and SETTINGS), and return a success page; on invalid input (over 15 bytes, empty, or containing any other character) it SHALL return an error response and leave NVS unchanged. The nickname MUST NOT be editable on-device. The web page SHALL state the limit in user terms (up to 5 Chinese characters or 8 ASCII characters, mixed content counted in UTF-8 bytes).

#### Scenario: Mixed-case nickname saved

- **WHEN** the phone posts `name=Cinvy`
- **THEN** NVS holds `Cinvy`, the device screen shows `Cinvy`, and the response confirms success

#### Scenario: Chinese nickname saved

- **WHEN** the phone posts `name=<4-char CJK nickname>` (12 bytes UTF-8)
- **THEN** NVS holds the CJK nickname, the device screen renders it with the GB2312 font, and the response confirms success

#### Scenario: Over-limit or unsupported characters rejected

- **WHEN** the phone posts `name=<6-char CJK nickname>` (6 chars = 18 bytes, over the 15-byte limit) or `name=Hi<emoji>`
- **THEN** the response indicates invalid input and NVS still holds the previous nickname

### Requirement: R4 Wireless Teardown On Exit

Leaving SETTINGS SHALL stop the HTTP server and DNS task, call `esp_wifi_stop()` + `esp_wifi_deinit()`, release the QR canvas buffer, and restart the ESP-NOW transfer layer, so that score transfer works immediately after returning to HOME. All timers and tasks started for the settings session MUST be stopped before the page is destroyed.

#### Scenario: Transfer works after exit

- **WHEN** the user exits SETTINGS and two devices perform a proximity give-points transfer
- **THEN** the transfer completes as before

### Requirement: R5 Score Reset Retained

The SETTINGS page SHALL retain the existing reset-score action (reset to 30000) with its second-confirmation interaction. The reset button label SHALL be short enough to render fully inside the button (text equivalent to "reset 30000", at most 6 CJK-width glyphs plus digits).

#### Scenario: Reset copy fits

- **WHEN** the SETTINGS page renders the reset button
- **THEN** the full label is visible inside the button bounds without overflow

#### Scenario: Reset still works

- **WHEN** the user confirms the reset action in SETTINGS
- **THEN** the score becomes 30000 and persists
