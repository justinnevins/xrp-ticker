# XRP Ticker

Firmware for the Heltec WiFi LoRa 32 V3 and V4 (the ticker), receive-only display firmware for the
Heltec T114, a browser installer and a website. Build notes: `docs/DEVELOPING.md`.

## Proof for this project

Do not call a change done until its checks have passed. A green build does not prove anything
about a real board.

### What affects what

| Changed | V3 | V4 | T114 | Installer | Site |
|---|---|---|---|---|---|
| `src/*` not listed below | yes | yes | | | |
| `src/mesh_proto.*`, `aes_lite.*`, `ticker_frame.*` | yes | yes | yes | | |
| `#ifdef XRPT_BOARD_V4` blocks (`board.h`, `battery.cpp`, `mesh.cpp`) | | yes | | | |
| `src/t114/`, `variants/t114/`, `boards/`, `scripts/t114.py` | | | yes | | |
| `web/index.html` (settings app, built into the firmware) | yes | yes | | | |
| `scripts/version.py`, `embed_web.py` | yes | yes | | | |
| `scripts/sign_release.py`, `src/update_key.h` (check `proof` / `esp32`) | yes | yes | | | |
| `scripts/merge_image.py`, `make_manifest.py` | yes | yes | | yes | |
| `site/install.html`, `t114.html`, `t114.js` | | | | yes | yes |
| `site/index.html`, `waitlist.js` | | | | | yes |
| `platformio.ini`, `.github/workflows/` | yes | yes | yes | yes | |

The exact map is `tools/proof/proof.py`. A file it does not know runs everything.

### Checks

`python tools/proof/pick.py` reads the changed files and prints the checks. CI runs those.

| Check | Command |
|---|---|
| `native` | `pio test -e native` |
| `esp32` | `pio run -e heltec_v3` and `-e heltec_v4`, plus size limits |
| `t114` | `pio run -e t114` |
| `site` | `python tools/proof/site_check.py` |
| `proof` | `python -m unittest discover -s tools/proof` |

The site and installer go live only when a `v*` tag is released.

### Device step: readings from the real board

CI cannot see a board. The battery meter needed three fixes after CI was green (PRs 20, 21, 22):
it was right at boot and wrong once running, then wrong on V4 only, then wrong on V3 only after
hours on battery. So before a release, `python tools/proof/device.py` lists the readings the
changes since the last release need. `release.yml` refuses to publish while one is missing.

| Reading | Needed when these change | How to take it |
|---|---|---|
| `battery` (V3, V4) | `battery.*`, `board.h` | USB unplugged, running at least 30 minutes. Read `battery_v` and `battery_adc_mv` from `/api/state` at the start and end. It must fall smoothly and match the cell. |
| `battery` (T114) | T114 files | On battery, 30 minutes: the Status screen row is steady and plausible. |
| `boot` | most firmware files | Starts, joins Wi-Fi, shows a live price. 10 minutes with no restart. |
| `screen` | display, currency, price files | Look at every view on the screen itself. |
| `radio` | mesh, frame and protocol files | One board sends, the other receives. |
| `update` | `web.*`, `update_info.*`, `updater.*`, `update_key.h`, `sign_release.py`, `version.py`, `merge_image.py` | Update over the air from the previous release. Settings survive. |

Record each one as a row in `ops/DEVICE.md`: board, reading, the commit that was on the board (one
that is on `main`), `pass`, `fail` or `waived`, and a note. A waiver needs a reason and is the
maintainer's decision. A reading goes stale when a file that needs it changes again. Never record a
reading nobody took.

### Limits on the roadmap loop

A loop change is a branch named `loop/*`, the loop's own branch (`tools/proof/guard.py`), or a
commit with the line `Loop: roadmap`. Put that line on every commit made for the loop.

- At most 400 changed lines (`.md` and `ops/` do not count), no binary files, no deleted tests.
  Under `test/`, no test may stop being run by `RUN_TEST` or be renamed, and no test or helper may
  make fewer checks (`TEST_ASSERT`, `TEST_FAIL` or a helper call), even if the file stays.
- It may not touch: `.github/`, `ops/`, `tools/proof/`, `tools/lab/`, `CLAUDE.md`, `LICENSE`,
  `.gitignore`, `platformio.ini`, `boards/`, `variants/`, `scripts/`, `src/certs.h`,
  `site/waitlist.js`, `docs/v2/`.
- **The loop never merges by hand.** `.github/workflows/loop.yml` merges a loop pull request when
  CI and the guard pass and the switch is on.
- **Off switch:** `ops/AUTONOMY` on `main` reads `on` or `off`. Only the maintainer changes it.
  Anything other than `on` means nothing from the loop merges.
