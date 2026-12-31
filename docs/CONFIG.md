# Configuration reference

XRP Ticker keeps one configuration, stored as JSON in flash (NVS namespace `xrpt`, key `cfg`). There are four ways to change it, and all of them follow the same rules:

- The settings app at http://xrp-ticker-XXXX.local (address on the Network view)
- The HTTP API (`POST /api/config`)
- Serial commands (`XRPT SET`)
- Improv Wi-Fi in the browser installer (Wi-Fi name and password only)

Restoring a backup uses the same merge as the API.

## Schema

This is the default config. Defaults apply when flash holds no config (first boot or after a reset). A config saved by older firmware is merged over these defaults when the ticker starts, so new keys get their default values and nothing else changes.

```json
{
  "v": 1,
  "wifi": { "ssid": "", "pass": "" },
  "device": { "name": "xrp-ticker", "admin_pass": "" },
  "nodes": [
    { "url": "wss://xrplcluster.com:443/", "insecure": false },
    { "url": "wss://s2.ripple.com:443/", "insecure": false }
  ],
  "pairs": [
    { "label": "XRP/USD", "currency": "USD",
      "issuer": "rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B", "symbol": "$", "decimals": 4,
      "above": 0, "below": 0 }
  ],
  "price_source": "auto",
  "rotate_s": 0,
  "min_refresh_s": 4,
  "views": ["ticker", "chart", "portfolio", "network"],
  "wallets": [],
  "alerts": { "pct": 2.0, "window_min": 5, "flash_s": 3, "timeout_s": 0, "led": true },
  "payments": { "address": "", "min_xrp": 0.1, "timeout_s": 0, "led": true },
  "mesh": { "url": "", "role": "send", "every_min": 15, "payments": true, "data_min": 0 },
  "display": {
    "brightness": 255, "flip": true, "shift": true, "tz": "UTC0", "sparkline": true,
    "night": { "on": false, "start": "22:00", "end": "07:00", "brightness": 16 }
  }
}
```

### Fields and limits

Each error message below is exactly what the device returns.

| Field | Rule | Error message |
|---|---|---|
| `v` | Must be 1 | Unsupported config version |
| `wifi.ssid` | 0 to 32 bytes. Empty means not set up yet | Wi-Fi name is too long |
| `wifi.pass` | Empty, or 8 to 63 bytes | Wi-Fi password must be 8 to 63 characters |
| `device.name` | 1 to 24 characters from `a-z 0-9 -`, no dash at either end. Also the mDNS name (`<name>.local`). The default `xrp-ticker` becomes `xrp-ticker-XXXX` on the network, with XXXX from the board's MAC, so each ticker gets its own address | Use 1-24 lowercase letters, digits or dashes |
| `device.admin_pass` | 0 to 64 bytes. Empty means no password | Password is too long |
| `nodes` | 1 to 3 objects, tried in order | Node must look like ws://host:port/ or wss://host:port/ |
| `nodes[].url` | `ws://` or `wss://`, then a host name or IPv4 address, an optional port (1 to 65535) and an optional path. Port defaults to 80 for `ws` and 443 for `wss`. Path defaults to `/` | same as above |
| `nodes[].url` (`ws://`) | Host must be a private IPv4 address (10.x, 172.16 to 172.31, 192.168.x), a `.local` name, or a name with no dots | Unencrypted ws:// is only allowed for nodes on your local network |
| `nodes[].insecure` | true or false. Skips the certificate check. Only allowed with `wss://` | same node message |
| `pairs` | 1 to 4 items | Add 1 to 4 pairs |
| `pairs[].label` | 1 to 12 characters | Label must be 1-12 characters |
| `pairs[].currency` | See currency rules below | Currency must be a 3-character code, a 4-20 character name, or 40 hex characters |
| `pairs[].issuer` | Classic XRPL address (starts with `r`), checksum valid | Issuer is not a valid XRPL address |
| `pairs[].symbol` | 0 to 4 characters, shown before prices | Symbol must be 4 characters or fewer |
| `pairs[].decimals` | Whole number, 0 to 8 | Decimals must be 0-8 |
| `pairs[].above`, `.below` | 0 (off) or a positive price in the pair's quote currency. Alerts once when the price crosses the level. When both are set, below must be lower | Level must be 0 (off) or a positive price; Below must be lower than above |
| `price_source` | `auto`, `book` or `amm` | Price source must be auto, book or amm |
| `rotate_s` | 0 (off) or 5 to 3600. Seconds between pairs | Rotation must be off or 5-3600 seconds |
| `min_refresh_s` | 2 to 60 | Refresh must be 2-60 seconds |
| `views` | One or more of `ticker`, `chart`, `portfolio`, `network`, `logo`. No repeats. Order is the tap order. `logo` shows the XRP symbol beside a short price | Pick at least one view |
| `wallets` | 0 to 10 classic addresses | Wallet is not a valid XRPL address |
| `alerts.pct` | 0 (off) or 0.1 to 50 | Alert must be off or 0.1-50% |
| `alerts.window_min` | 1 to 60 | Window must be 1-60 minutes |
| `alerts.flash_s` | 1 to 30 | Flash must be 1-30 seconds |
| `alerts.timeout_s` | 0 to 3600. Closes a price level alert after this many seconds. 0 = stays until PRG | Close after must be 0 (wait for PRG) to 3600 seconds |
| `alerts.led` | true or false. Blinks the LED with a price level alert | Must be on or off |
| `payments.address` | Empty (off) or a classic address. Payments delivered to it show a "PAYMENT RECEIVED" alert | Address is not a valid XRPL address |
| `payments.min_xrp` | 0 or more. XRP payments below this are ignored (spam dust) | Minimum must be 0 or more XRP |
| `payments.timeout_s` | 0 to 3600. 0 = stays until PRG | Close after must be 0 (wait for PRG) to 3600 seconds |
| `payments.led` | true or false | Must be on or off |
| `mesh.url` | Empty (off) or a Meshtastic share link holding exactly one private channel. Secret: masked on read | (reason from the link check) |
| `mesh.role` | `send` or `receive`. `receive` needs a link: the ticker shows what another ticker sends, needs no Wi-Fi and never transmits. Changing it restarts the ticker | Role must be send or receive, or Paste the channel link to receive |
| `mesh.every_min` | 5 to 1440. Minutes between price text lines | Send every 5 to 1440 minutes |
| `mesh.payments` | true or false. Also send payments received | Must be on or off |
| `mesh.data_min` | 0 (off) or 2 to 60. Minutes between data frames for display nodes (see [T114.md](T114.md)) | Display feed must be off (0) or every 2 to 60 minutes |
| `display.brightness` | 1 to 255 | Brightness must be 1-255 |
| `display.flip` | true or false | Must be on or off |
| `display.shift` | true or false. Moves the picture 1 pixel every 5 minutes | Must be on or off |
| `display.tz` | POSIX time zone string, 1 to 48 characters | Time zone is not valid |
| `display.sparkline` | true or false. Small 24 hour chart beside the change on the ticker view | Must be on or off |
| `display.night.on` | true or false | Must be on or off |
| `display.night.start`, `.end` | `HH:MM`, 24 hour clock | Use HH:MM |
| `display.night.brightness` | 1 to 255 | Brightness must be 1-255 |

Price source: `book` uses the order book bid and ask. `amm` uses the AMM pool price. `auto` uses the book and falls back to the AMM pool when the book is empty.

Payment and price level alerts take over the whole screen in bold and flash until PRG closes them, or until their `timeout_s` passes. Up to 4 alerts wait in a queue; PRG shows the next one. Tokens show as payments only when their currency and issuer match one of your pairs, because anyone can send look-alike tokens. The amount is the delivered amount, so partial payments show what actually arrived.

Night mode needs the clock. The ticker sets it from `pool.ntp.org` using `display.tz`, so night mode stays off until the time is known.

### Currency rules

- 3 characters from `A-Z a-z 0-9 ? ! @ # $ % ^ & * < > ( ) { } [ ] |`, and not `XRP` in any case: stored as typed. Example: `USD`.
- 4 to 20 printable ASCII characters: stored as 40 uppercase hex characters, padded with `00`. Example: `RLUSD` becomes `524C555344000000000000000000000000000000`.
- 40 hex characters: stored in uppercase. The first byte must not be `00`.
- Anything else is rejected: 1 or 2 characters, more than 20 characters, or hex starting with `00`.

### Presets in the settings app

| Name | label | currency | issuer | symbol | decimals |
|---|---|---|---|---|---|
| USD (Bitstamp) | `XRP/USD` | `USD` | `rvYAfWj5gh67oV6fW32ZzP3Aw4Eubs59B` | `$` | 4 |
| RLUSD (Ripple) | `XRP/RLUSD` | `524C555344000000000000000000000000000000` | `rMxCKbEDwqr76QuheSUMdEGf4B9xJ8m5De` | `$` | 4 |
| SOLO (Sologenic) | `XRP/SOLO` | `534F4C4F00000000000000000000000000000000` | `rsoLo2S1kiGeCcn6hCUXVrCpGMWLrRrLZz` | (empty) | 2 |

Public nodes: `wss://xrplcluster.com:443/`, `wss://s1.ripple.com:443/`, `wss://s2.ripple.com:443/`.

For your own node, use "My own node on this network". Use `ws://` with a LAN address, or `wss://` with "Skip certificate check" if its certificate does not match.

## Merge rules

Every write (API, serial, restore) merges the incoming JSON into the stored config:

1. Objects merge deeply. A key you leave out keeps its stored value.
2. Arrays (`nodes`, `pairs`, `views`, `wallets`) replace the stored array as a whole. Send the full list.
3. A secret (`wifi.pass`, `device.admin_pass`) set to `"********"` keeps the stored value. If nothing is stored, it becomes empty.
4. Unknown keys are dropped.
5. The merged result is validated. If anything fails, nothing is saved.

Secrets are masked as `"********"` everywhere the config is read: HTTP, serial and backup files. Empty secrets show as `""`.

Changes to `wifi`, `device.name` or `nodes` reboot the device about 1.5 seconds after the reply. Other changes apply at once.

A partial update is fine:

```json
{ "display": { "brightness": 80 } }
```

## HTTP API

The device serves HTTP on port 80. Replies are JSON unless noted. Responses are not cached.

### Authentication

If `device.admin_pass` is set, every `/api/*` call and `/update` needs the header `Authorization: Basic <base64 of admin:PASSWORD>`. The user name is always `admin`. A missing or wrong password returns 401 with `{"ok":false,"msg":"Password required"}` and no `WWW-Authenticate` header, so browsers do not show their own dialog.

Auth does not apply while no Wi-Fi is configured (first setup). It does apply in setup mode after that.

### Routes

| Method and path | Body | Success | Errors |
|---|---|---|---|
| `GET /` | none | The settings app (gzip HTML) | none |
| `GET /api/config` | none | The config, secrets masked | 401 |
| `POST /api/config` | JSON, max 8192 bytes | `{"ok":true,"reboot":false}` | 400, 401, 413 |
| `GET /api/state` | none | Live state (see below) | 401 |
| `GET /api/frame` | none | 1024 bytes, `application/octet-stream`. The OLED as 8 pages of 128 columns, least significant bit on top | 401 |
| `POST /api/scan` | none | 202 `{"job":1}` | 401, 429 |
| `POST /api/test-node` | `{"url":"wss://...","insecure":false}` | 202 job | 400, 401, 429 |
| `POST /api/test-pair` | `{"currency":"USD","issuer":"r..."}` | 202 job | 400, 401, 429 |
| `GET /api/job?id=N` | none | `{"done":false}` or `{"done":true,"result":{...}}` | 401, 404 |
| `POST /api/action` | `{"do":"..."}` | `{"ok":true}` | 400, 401 |
| `GET /api/backup` | none | The config as a file named `xrp-ticker-<name>.json` | 401 |
| `POST /update` | multipart form, field `firmware` | `{"ok":true}`, reboot 1.5 s later | 400, 401, 409, 500 |

Errors from `POST /api/config` look like this:

```json
{"ok":false,"errors":[{"path":"pairs[0].issuer","msg":"Issuer is not a valid XRPL address"}]}
```

A body that is not valid JSON returns 400 with one error whose `path` is empty and `msg` is `Invalid JSON`. A body over 8192 bytes returns 413 `Config is too large`. The test routes return the same `errors` list for bad input, plus a top level `msg`.

Other errors use `{"ok":false,"msg":"..."}`.

### Jobs

Scans and tests take seconds, so they run as jobs. The POST returns 202 with a job id at once. Poll `GET /api/job?id=<id>` until `done` is true. At most 2 jobs run at a time. A third returns 429 `Busy, try again`. Results expire 60 seconds after they finish, and then the job id returns 404 `Unknown job`.

Results:

- Scan: `{"networks":[{"ssid":"home","rssi":-58,"secure":true}]}`. Strongest first, one entry per name, at most 20.
- Test node, success: `{"ok":true,"ms":182,"server_state":"full","build":"3.5.0","ledger":108903222}`.
- Test node, failure: `{"ok":false,"msg":"..."}` with `TLS failed`, `Timed out after 8 s` or `Not an XRPL node`.
- Test pair, success: `{"ok":true,"bid":2.4530,"ask":2.4534,"amm":2.4532}`. A missing part is `null`.
- Test pair, failure: `No offers or AMM pool for this pair`, `Node offline` or `Timed out after 8 s`.

### Actions

`POST /api/action` with `{"do":"<name>"}`:

| Name | Effect |
|---|---|
| `next-view` | Same as tapping PRG |
| `next-pair` | Same as a medium PRG hold |
| `reboot` | Restarts in 1.5 seconds |
| `setup-mode` | Starts the setup hotspot |
| `exit-setup` | Leaves setup mode |
| `factory-reset` | Erases the config and restarts in 1.5 seconds |
| `dismiss` | Closes the alert on screen (same as PRG while an alert shows) |
| `test-payment` | Shows a sample payment alert with the saved settings |
| `test-price` | Shows a sample price level alert for the first pair |
| `mesh-test` | Sends a test message to the Meshtastic channel. 400 `Set up a Meshtastic channel first` if no link is saved, or `This ticker only receives` |
| `clear-crash` | Erases the saved crash report (`last_crash`) |
| `check-update` | Asks xrpticker.com for a newer version |
| `install-update` | Installs the version found. 409 `No update to install right now` |

An unknown name returns 400 `Unknown action`.

### State

`GET /api/state` returns:

```json
{
  "fw": "2.0.0", "board": "heltec_v3", "name": "xrp-ticker",
  "mode": "run",
  "wifi": { "ssid": "home", "rssi": -58, "ip": "192.168.1.77" },
  "node": { "url": "wss://xrplcluster.com:443/", "tls": "verified", "connected": true, "ledger": 108903222, "ms": 41 },
  "pair": { "index": 0, "label": "XRP/USD", "bid": 2.4530, "ask": 2.4534, "amm": 2.4531,
            "mid": 2.4532, "source": "book", "pct": 1.25, "updated_s": 2 },
  "portfolio": { "xrp": 1234.5, "value": 3028.6, "loaded": true },
  "display": { "view": "ticker", "inverted": false, "brightness": 255 },
  "alert": false, "overlay": null,
  "mesh": { "on": true, "ok": true, "msg": "", "freq": 906.875, "sent": 12, "ago_s": 340, "last": "XRP/USD 2.4532 +1.3%/24h", "node": "!a1b2c3d4" },
  "uptime_s": 9123, "heap": 182340, "reset_reason": "POWERON",
  "update": { "latest": "2.10.0", "available": true, "step": "idle", "percent": 0, "error": "",
              "trial": false, "went_back_from": "" },
  "last_crash": null
}
```

`mode` is `run`, `connecting` or `setup`. The `setup` object (`ssid` and `pin`) appears only in setup mode. `node.tls` is `none` for `ws://`, `unverified` when the certificate check is off, and `verified` otherwise. Numbers the ticker does not have yet are `null`. While a payment or price level alert is on screen, `overlay` is `{"title":"PAYMENT RECEIVED","big":"25 XRP","sub":"= $61.25","queued":0}`. `board` is `heltec_v3` or `heltec_v4`. `mesh` is the Meshtastic channel status: `sent` counts messages since boot, `ago_s` is seconds since the last one (-1 if none), `last` is the last text sent and `node` is the ticker's Meshtastic node id.

`last_crash` is `null`, or `{"task","cause","pc","bt","elf"}` when a crash was saved before the last restart. `elf` names the build that crashed. Decode `bt` with `xtensa-esp32s3-elf-addr2line -e xrp-ticker-firmware.elf` using the `xrp-ticker-firmware.elf.gz` file from the same release. The `clear-crash` action erases it.

### Firmware update

`POST /update` takes the app image (`xrp-ticker-app.bin`), not the factory image. The ticker checks the image before it writes anything. It rejects the file with 400 `Not an XRP Ticker app image` if the header is wrong or the project name is not `xrp-ticker`. It rejects it with 400 `Image too large` if the file does not fit. Factory images start with the bootloader, so this check stops them from being flashed by mistake.

It returns 409 while an update is downloading, and for a new version still on trial (`update.trial`).

```bash
curl -u admin:PASSWORD -F firmware=@xrp-ticker-app.bin http://xrp-ticker-XXXX.local/update
```

### Captive portal routes

In setup mode, any unknown path and the connectivity probes `/generate_204`, `/gen_204`, `/hotspot-detect.html`, `/connecttest.txt`, `/ncsi.txt` and `/fwlink` redirect (302) to `http://192.168.4.1/`. In run mode these return 404.

## Serial protocol

The USB port runs at 115200 baud, 8N1. It carries two protocols: Improv Serial (used by the installer) and a line protocol that starts with `XRPT `. The ticker ignores anything else.

Opening the port from some tools resets the board. Wait for the `XRPT BOOT` line before you send commands.

Each command is one line ending in a newline. Each reply is one line. Lines may be up to 4000 bytes.

| Command | Reply |
|---|---|
| `XRPT PING` | `XRPT OK PONG <version>` |
| `XRPT GET` | `XRPT OK <config JSON, secrets masked>` |
| `XRPT SET <json>` | `XRPT OK SAVED REBOOT`, or `XRPT OK SAVED` when no reboot is needed. On bad input: `XRPT ERR <errors JSON>` |
| `XRPT STATE` | `XRPT OK <state JSON>` |
| `XRPT FRAME` | `XRPT OK <2048 hex characters>`. The same 1024 bytes as `/api/frame` |
| `XRPT RESET` | `XRPT OK FACTORY`, then the config is erased and the board restarts |
| `XRPT TEST PAYMENT`, `XRPT TEST PRICE` | `XRPT OK TEST`, and a sample alert shows |
| `XRPT DISMISS` | `XRPT OK DISMISS`, and the alert on screen closes |

Other replies:

- `XRPT ERR TOO_LONG`: the line passed 4000 bytes.
- `XRPT ERR UNKNOWN`: the command is not known.
- `XRPT ERR [{"path":"","msg":"Invalid JSON"}]`: `SET` got text that is not a JSON object.

`XRPT SET` follows the merge rules above, so you can send only what changes:

```
XRPT SET {"display":{"brightness":80},"alerts":{"pct":1.5}}
```

Serial commands do not need the admin password. Anyone with the USB cable has the board.

Lines the ticker prints on its own:

| Line | When |
|---|---|
| `XRPT BOOT fw=<version> board=<heltec_v3 or heltec_v4> mac=<12 hex>` | First line of every boot |
| `XRPT IP <address>` | Wi-Fi connected |
| `XRPT PRICE <label> <mid>` | A new price arrived |
| `XRPT LOG <text>` | Diagnostics, such as `wifi fail reason=<n>` or `node connected <url>` |

### Improv Wi-Fi

The installer uses Improv Serial v1 to send your Wi-Fi name and password. The ticker supports the current state, error state, and the commands for Wi-Fi settings, current state, device info and network scan. After a successful join, it answers with `http://<ip>/`. Improv works in every mode.
