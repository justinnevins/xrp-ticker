# Changelog

## 2.10.3

- Installer page: links to other sites open in a new tab.
- "Update instead" now starts the update over USB.
- No firmware changes apart from the version number.

## 2.10.2

- The installer page is now five steps shown left to right, each with a picture.
- Fixed the broken link to the Heltec V3 USB driver (CP210x).
- No firmware changes apart from the version number.

## 2.10.1

- Fixed: a Heltec V3 could fail to check for or install an update while connected to its price node. The ticker now closes that connection for the few seconds it needs.
- An update that loses the connection, for example on a weak Wi-Fi signal, now carries on where it stopped.

## 2.10.0

- The settings app shows "Update available" with one button. The ticker checks xrpticker.com once a day and installs only images signed by this project.
- A new version is kept only after it shows a price. If it does not, the ticker goes back to the old one.
- The installer page has "Update over USB", which keeps your settings.

## 2.9.0

### Added
- Show a price the other way round, for example RLUSD priced in XRP instead of XRP priced in RLUSD.
- Save up to 5 Wi-Fi networks. The ticker joins whichever it can find.
- Search a built-in list of 7 tokens instead of typing issuer addresses.
- Receive-only mode for the Heltec V3 and V4: a second ticker shows the prices and payment alerts another ticker sends over the mesh. It needs no Wi-Fi and never transmits. Set it on the Meshtastic card. Experimental: not yet tried on hardware.

### Changed
- The settings tabs wrap on a phone, with plainer names: Prices and Connection. Issuer, symbol and decimals are under Advanced.
- Choosing a different token clears that price's alert levels.
- The website's waitlist form turns away the simplest bots.

## 2.8.0

### Added
- A product page with a waitlist is now the site's front page. The browser installer moved to install.html.
- The browser installer has a board choice: Heltec V3 or Heltec V4. The V4 needs no USB driver.
- The installer also lists the Heltec T114. Picking it shows a one-click firmware download and three steps to copy it onto the T114.

### Changed
- The installer's "After install" step points to the ticker's own address (http://xrp-ticker-XXXX.local) instead of http://xrp-ticker.local.

## 2.7.3

### Fixed
- V3 battery meter on battery power: it could drop to 0% for a few minutes and then jump back. The V3 now reads the battery with the divider switched on.

## 2.7.2

### Fixed
- V4 battery meter jumped between 0% and 100%. The V4 now reads the battery only with the divider switched on.

## 2.7.1

### Added
- Battery meter on the T114: a battery icon in the top line and the voltage and charge on the Status screen. The V4 shows the same meter as the V3.

### Fixed
- Battery reading. In 2.7.0 it was right just after start but then read far too high, so the battery meter showed nothing and the low battery guard could not act once the ticker was running.

## 2.7.0

### Added
- Low battery guard. On a nearly empty battery the ticker used to restart over and over, because starting Wi-Fi pulled the battery under the safe level. Now, after such a power dip, it checks the battery first. If it is low, the screen shows "Battery low" and the ticker sleeps, checking again every 10 minutes, and starts once the battery is charged. Press PRG to start it anyway.
- Battery meter: a small battery icon in the top bar of the ticker, chart and portfolio views, and the charge in percent on the Network view. The charge is a rough estimate from the battery voltage.
- Recent restarts on the System tab: why each of the last 8 starts happened (power on, power dip, crash, watchdog, software) and how long the ticker ran before it. Also in `/api/state` as `boots`, `boot_count`, `battery_v` and `battery_pct`.

### Changed
- The Last crash card says when the saved crash came from older firmware (`this_fw` in `/api/state`).

## 2.6.0

### Changed
- Each ticker now has its own address on the network, so two or more tickers on one network no longer clash. A ticker on the default name answers at `xrp-ticker-XXXX.local`, where XXXX is the 4 characters after `XRPT-` in its setup hotspot name. The Network view on the screen shows the full address. A ticker you renamed keeps its name. After this update, `xrp-ticker.local` no longer reaches a default-named ticker, so update any bookmarks.

## 2.5.1

### Fixed
- The T114 now shows each pair's currency symbol (such as $) before its prices. The ticker sends the symbol from its pair settings. Symbols outside plain ASCII, such as the euro sign, are left out because the T114's fonts cannot draw them. Older T114 firmware ignores the symbol, and a 2.5.1 T114 still works with an older ticker.

## 2.5.0

### Added
- Four more screens on the T114 display node: a full-width 24 hour chart, all pairs at once, a logo view with the XRP symbol, and a status screen (last heard, signal, radio, packets, firmware). Tap the button for the next screen.

### Changed
- T114 button: tap for the next screen, hold 1 second for the next pair, hold 5 seconds to flip the screen (was 2 seconds).

## 2.4.2

### Fixed
- A rare crash while connecting to a node over TLS. The WebSockets library left two client-certificate fields uninitialized, and the TLS code sometimes tried to read them. The "LoadProhibited" crash in the xrpl task traces to this, and the earlier "Cache error" crash fits the same pattern.

### Added
- A build for the Heltec WiFi LoRa 32 V4 (`xrp-ticker-v4-*.bin` in each release). Not yet tested on hardware.

## 2.4.1

### Changed
- The setup screen shows the hotspot name and PIN in large text. The small QR code is gone: on the 0.96 inch screen it was about 10 mm wide and phones could not scan it. To set up, join the `XRPT-...` network shown on the screen, type the PIN as the password, and finish on the page that opens.

## 2.4.0

### Added
- The XRP symbol on the screens. The ticker's startup screen shows the X beside the name, and a new "Logo" view shows the X beside a short price, pair and 24 hour change. Turn the Logo view on under Views in Settings. It is off by default.
- On the T114 display node, the startup screen shows the X and a running timer until the first price arrives, so the wait (up to the ticker's send interval) never looks like a hang. It turns amber after 10 minutes. Payment alerts show the amount next to the X.

The X symbol comes from the XRPL Brand Kit. XRP Ticker is not affiliated with Ripple or the XRPL Foundation.

## 2.3.1

### Added
- T114 setup page on the installer site (`t114.html`). Connect the T114 over USB in Chrome or Edge, paste the channel link, flip the screen, see what it hears, and put it in update mode. No serial terminal needed.
- T114 guide in `docs/T114.md`, and the `mesh` settings in the config reference.

## 2.3.0

### Added
- Display nodes. A Heltec Mesh Node T114 can now be a second, color ticker that gets its prices from your ticker over the LoRa mesh. It only listens and never transmits. Flash `xrp-ticker-t114.uf2` from this release onto it (double-press reset, then copy the file to the drive that appears), then send it your channel link over USB serial with `XRPT SET url <link>`. It shows the first pair's price, 24 hour change, high, low and a sparkline, your other pairs along the bottom, payments as they arrive, and a "no data" warning when the ticker goes quiet. Press the button for the next pair. Hold it 2 seconds to flip the screen.
- "Feed display nodes every (minutes)" on the Meshtastic card. It sends small data frames for display nodes. Meshtastic apps relay these frames but do not show them. Off by default.

## 2.2.1

### Added
- Crash report. If the ticker ever crashes and restarts, the System tab shows what crashed (task, cause and backtrace) after the restart, with a button to clear it. `/api/state` has it as `last_crash`. Each release also carries `xrp-ticker-firmware.elf.gz`, which turns the backtrace into file and line numbers.

## 2.2.0

### Added
- Meshtastic channel broadcast. On the Alerts tab, paste the share link of a private Meshtastic channel. The ticker sends the price line on the LoRa radio every 15 minutes by default (5 at least), and can also send payments received. Any Meshtastic node with the channel shows the messages. Off by default.
- "Send test message" button for the channel, and the channel status on the Alerts tab.

## 2.1.0

### Added
- Payment received alert. Set an address on the new Alerts tab. When it receives XRP, or a token from one of your pairs, the ticker flashes the amount in bold on the whole screen, with its value in your first pair's currency. XRP payments under a minimum you set (0.1 XRP by default) are ignored, which filters spam dust.
- Price level alerts. Set an "above" and a "below" price per pair. The ticker shows a bold flashing alert once when the price crosses a level, and again only after the price has moved back past it.
- Alerts stay on screen until you press PRG, or close by themselves after a time you choose. The LED can blink with them. "Close alert" on the settings page works too.
- Test buttons on the Alerts tab show a sample of each alert.
- 24 hour sparkline beside the change on the ticker view. Turn it off on the Display tab.

### Changed
- Editing a pair label, symbol or alert level no longer clears the 24 hour chart.
- The % move alert settings moved to the Alerts tab as "Big moves".

## 2.0.1

### Changed
- The ticker screen shows bid and ask on the bottom row for every pair. Before, pairs priced from the AMM showed the AMM price there instead. The AMM price now appears only when the order book is empty.

## 2.0.0

A rewrite. You set up the ticker in your browser, and you change every setting at runtime. There is no `config.h` any more.

### Added

- Browser installer on GitHub Pages, at https://justinnevins.github.io/xrp-ticker/. Works in Chrome and Edge on Windows, macOS and Linux. No PlatformIO needed.
- Three ways to set up Wi-Fi: Improv Wi-Fi in the installer, a setup hotspot with a QR code and PIN on the screen, and the settings app.
- Settings app at http://xrp-ticker.local with a live copy of the OLED, Next view and Next pair buttons, node and pair tests, backup and restore, and firmware upload.
- Up to 4 pairs at once, with optional rotation. Presets for USD, RLUSD and SOLO, and support for any issued currency.
- Per pair price source: order book, AMM pool, or automatic with fallback to the AMM pool.
- Up to 3 nodes with failover. Public nodes, your own node over `ws://` on your network, or `wss://` with an optional certificate check skip.
- Refresh when a new ledger closes, with a minimum interval you can set.
- New views: 24 hour chart and network stats, next to the ticker and portfolio views.
- Portfolio tracking for up to 10 wallets.
- Price alerts with a threshold, a time window and a flash length.
- Night dimming on a schedule, time zone setting, and pixel shift against burn-in.
- Optional admin password for the web app and API.
- HTTP API and USB serial commands (`XRPT PING`, `GET`, `SET`, `STATE`, `FRAME`, `RESET`). See [docs/CONFIG.md](docs/CONFIG.md).
- Over the air updates from the settings app. The ticker checks that an image is an XRP Ticker app image before it writes it.
- Wi-Fi recovery: the ticker reconnects with backoff, and opens its setup hotspot after 5 minutes without Wi-Fi.
- PRG button gestures: tap for next view, hold for next pair, hold 8 seconds for setup mode, hold 5 seconds at power on for a factory reset.
- Documentation for users and for developers on Windows, macOS and Linux.
- Automated tests and CI builds. Tagged releases publish the firmware and the installer page.

### Changed

- Settings now live in flash and no longer in `include/config.h`. Delete your old `config.h` after you install v2.
- Secure connections use a bundle of root certificates, not a single pinned root. This covers Let's Encrypt, Google Trust Services and the public XRPL nodes.
- The WebSocket and OLED libraries changed. Libraries are pinned to exact versions.
- The build targets the pioarduino platform 55.03.39 (Arduino-ESP32 3.3.9).

### Removed

- `include/config.h.example` and compile time settings.

### Upgrade notes

- Flashing the factory image erases saved settings. There are none to lose when you come from v1, so install from the installer page and set up again.
- Later 2.x updates can use System > Firmware in the settings app, which keeps your settings.
