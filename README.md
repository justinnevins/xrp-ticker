# XRP Ticker

Live XRP prices from the XRPL DEX on a Heltec WiFi LoRa 32 V3 or V4, with an optional second screen on a Heltec T114 over LoRa. Set it up in your browser. No code, no drivers to build, no files to edit.

![XRP Ticker on a Heltec WiFi LoRa 32](docs/ticker-demo.jpg)

## What it is

XRP Ticker is firmware for the [Heltec WiFi LoRa 32 V3](https://heltec.org/project/wifi-lora-32-v3/) and [V4](https://heltec.org/project/wifi-lora-32-v4/) (ESP32-S3 with a built-in OLED). It reads prices straight from the XRP Ledger decentralized exchange and shows them on the screen.

- Track up to 4 pairs, such as XRP/USD, XRP/RLUSD and XRP/SOLO. Add any issued currency.
- Views: price, 24 hour chart, wallet portfolio, network stats and an optional logo view with the XRP symbol.
- The screen inverts when the price moves past your alert threshold.
- Falls back to the AMM pool price when the order book is empty.
- Switches to a backup node if your node goes down.
- Payment received and price level alerts that flash on the whole screen.
- Sends prices and payments to a private Meshtastic channel over the board's LoRa radio.
- Feeds a Heltec T114 color display node anywhere in LoRa range.
- Night dimming and pixel shift to protect the screen.
- Settings app in your browser, with a live copy of the OLED.
- Crash report on the System tab if the ticker ever restarts after a fault.

## Install in 3 steps

You need a Heltec WiFi LoRa 32 V3 or V4, a USB cable that carries data, and Chrome or Edge on Windows, macOS or Linux. Safari and Firefox cannot talk to USB devices.

1. Plug the board into your computer.
2. Open the installer page: https://xrpticker.com/install.html
3. Pick your board (Heltec V3 or V4), click Install, pick the serial port, and enter your Wi-Fi name and password when asked.

The ticker joins your Wi-Fi and shows a price. A fresh install erases any saved settings. To update and keep your settings, see [Updating](#updating).

No port in the list? See [Troubleshooting](docs/TROUBLESHOOTING.md).

## Pick your pair and node

Open http://xrp-ticker-XXXX.local in a browser on the same network. XXXX is the 4 characters after `XRPT-` in the setup hotspot name, which the installer page cannot know in advance. The Network view of the screen shows the ticker's IP address. Each ticker has its own, so two tickers on one network do not clash. If the name does not load, use the IP address shown on the Network view.

The settings app has seven tabs:

| Tab | What you set |
|---|---|
| Prices | Up to 4 prices, price source, rotation, refresh rate |
| Alerts | Payment received address, price levels per pair, big move alerts, how alerts close, Meshtastic channel |
| Connection | Up to 3 XRPL nodes, in failover order. Public or your own |
| Wallets | Up to 10 r-addresses to add up in the portfolio view |
| Display | Brightness, flip, pixel shift, sparkline, views and their order (including the Logo view), night mode, time zone |
| Wi-Fi | Up to 5 saved networks, device name, optional admin password |
| System | Backup, restore, firmware update, crash report, reboot, factory reset |

Use the Test button next to a price or node to check it before you save.

**Show as** turns a price around, for example RLUSD priced in XRP instead of XRP priced in RLUSD. Price levels for that entry are then in XRP.

The ticker joins whichever saved network it can find, so you can move it between places. On the Wi-Fi tab, use **Add network** for each one.

On the Prices tab, type in the Token box to pick a token. The built-in list works offline: RLUSD ([Ripple docs](https://docs.ripple.com/products/stablecoin/developer-resources/rlusd-on-the-xrpl)), USDC ([Circle docs](https://developers.circle.com/stablecoins/usdc-contract-addresses)), USD from Bitstamp, USD and EUR from GateHub ([xrpl.fi](https://xrpl.fi/asset/usd-gh)), SOLO ([Sologenic guide](https://github.com/sologenic/integration-guide)) and CSC ([XRPScan names](https://api.xrpscan.com/api/v1/names/well-known)). For any other token, open Advanced and enter the currency and issuer address.

## Using the ticker

The PRG button is on the board.

| Press | What happens |
|---|---|
| Any press while an alert shows | Closes the alert |
| Tap | Next view |
| Hold 0.6 to 8 seconds | Next pair |
| Hold 8 seconds | Setup mode (hold 8 seconds again to leave) |
| Hold 5 seconds while the splash shows | Factory reset |

Do not hold PRG while you plug the board in. That starts the ROM bootloader instead of the ticker.

On the ticker view, the top line shows the pair and status. The big number is the mid price. Below it is a 24 hour sparkline and the change, such as `^ 1.25%` for up or `v 0.42%` for down. The bottom line shows bid and ask.

When a watched address receives a payment, or a price crosses a level you set, a bold alert flashes on the whole screen until you press PRG (or until the time you chose on the Alerts tab).

## Send prices to a Meshtastic channel

The board's LoRa radio can broadcast to a private Meshtastic channel. Any Meshtastic node or phone app that has the channel then shows the messages, with no Wi-Fi needed at that end. A ticker set to send does not receive or relay.

1. In the Meshtastic app on one of your nodes, create a private channel (for example `XRP`) with its own key.
2. Share only that channel and copy its link (`https://meshtastic.org/e/#...`). The link holds the channel key, the region and the radio preset.
3. On the ticker's Alerts tab, paste the link under **Meshtastic channel**. Pick how often to send the price (15 minutes by default, 5 at least). If you like, also send payments received.
4. Press **Send test message** and check the channel on your node.

A price message looks like `XRP/USD 0.7599 +3.7%/24h H0.7692 L0.7148`. The ticker also announces itself as "XRP Ticker" every 3 hours, so apps show a name instead of a number. Public and default channels are refused. Supported regions are the 863 to 928 MHz ones, such as US, EU_868 and ANZ. To turn it off, clear the link.

Meshtastic is a registered trademark of Meshtastic LLC. This project is not affiliated with it.

## Second ticker: receive only

A second Heltec V3 or V4 can show your ticker's prices and payment alerts over the mesh, with no Wi-Fi. It never transmits.

1. On the sending ticker, turn on **Feed display nodes every (minutes)** on the Meshtastic card.
2. On the second ticker, open its settings (join its setup hotspot if it has no Wi-Fi yet). On the Alerts tab, paste the same channel link, set **This ticker** to **Receives only**, and save.

It restarts and waits for the first prices. Pairs, symbols and decimals come from the sender. The screen says STALE after three missed updates. Price level and big move alerts and the portfolio view are off. To change settings later, hold PRG for 8 seconds.

## Second screen: Heltec T114

A Heltec Mesh Node T114 can show your ticker's prices on its color screen, anywhere within LoRa range, with no Wi-Fi at that end. It listens on the same private channel and never transmits. Turn on **Feed display nodes every (minutes)** on the ticker's Meshtastic card, then follow [docs/T114.md](docs/T114.md). The T114 shows the pairs, currency symbols and decimals you set on the ticker, so there is nothing else to set on it. Setup runs in your browser at [xrpticker.com/t114.html](https://xrpticker.com/t114.html).

## Setup mode

If the ticker has no saved Wi-Fi, or cannot join any saved network after two tries, it starts a hotspot named `XRPT-` plus four characters. The screen shows the network name and an 8 digit PIN. On your phone, join that network with the PIN as its password, then finish setup on the page that opens. The PIN is new each time and only appears on the screen.

## Updating

Your settings stay with any of these.

- **On Wi-Fi:** the ticker checks once a day. When the settings app (http://xrp-ticker-XXXX.local) shows "Update available", click **Update now**. You can also check on the System tab. A new version that does not reach a price within 10 minutes is undone.
- **Over USB:** click **Update over USB** on the [installer page](https://xrpticker.com/install.html).
- **By file:** on the System tab, upload `xrp-ticker-app.bin` from the latest [release](https://github.com/justinnevins/xrp-ticker/releases/latest) (`xrp-ticker-v4-app.bin` on a Heltec V4). Do not upload the factory image there. The ticker rejects it.

## Protect your settings

Use System > Download backup now and then. Restore from the same tab. Backups never contain your Wi-Fi password or admin password. A restore keeps the ones already on the ticker. On a ticker that was reset, enter them again.

Set an admin password on the Wi-Fi tab if others share your network. The web app is for your local network only. Do not forward port 80 to the internet.

## More docs

- [Config reference](docs/CONFIG.md): every setting, the serial commands and the HTTP API
- [T114 display node](docs/T114.md)
- [Troubleshooting](docs/TROUBLESHOOTING.md)
- [Building from source](docs/DEVELOPING.md)
- [Changelog](CHANGELOG.md)

## Hardware

- Ticker: [Heltec WiFi LoRa 32 V3](https://heltec.org/project/wifi-lora-32-v3/) or [V4](https://heltec.org/project/wifi-lora-32-v4/).
- Optional display node: [Heltec Mesh Node T114](https://heltec.org/project/mesh-node-t114/) with its TFT screen.
- Heltec WiFi LoRa 32 V4: tested on hardware (setup, prices, updates and the LoRa radio). Pick "Heltec V4" in the browser installer. Each release has `xrp-ticker-v4-factory.bin` and `xrp-ticker-v4-app.bin`; use the V4 app file for updates.

## License

MIT. See [LICENSE](LICENSE).
