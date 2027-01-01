# Building from source

You only need this to change the firmware. To just use the ticker, use the [installer page](https://justinnevins.github.io/xrp-ticker/install.html).

## What you need

- A Heltec WiFi LoRa 32 V3 and a USB cable that carries data
- Git
- [PlatformIO](https://platformio.org/) (VS Code extension or command line)
- Python 3.10 or newer, for the helper scripts

The project pins its tools in `platformio.ini`: the pioarduino platform 55.03.39 (Arduino-ESP32 3.3.9), and exact versions of ArduinoJson, WebSockets and the SSD1306 driver. The first build downloads large toolchains and takes a few minutes.

## Project layout

| Path | What is in it |
|---|---|
| `src/` | Firmware |
| `web/index.html` | The settings app. One file, no build step. The build gzips it into the firmware |
| `scripts/` | Build helpers: version, embed the web app, merge the factory image |
| `test/test_native/` | Unit tests that run on your computer |
| `tools/proof/` | Picks the checks for a change. See `CLAUDE.md` |
| `docs/` | Documentation |

## Windows

1. Install [Git for Windows](https://git-scm.com/download/win), [Python](https://www.python.org/downloads/windows/) (tick "Add python.exe to PATH"), and [Visual Studio Code](https://code.visualstudio.com/).
2. In VS Code, open Extensions, search for "PlatformIO IDE" and install it. Restart VS Code when it asks.
3. Open PowerShell and get the code:

   ```powershell
   git clone https://github.com/justinnevins/xrp-ticker.git
   cd xrp-ticker
   git checkout v2
   code .
   ```

4. Wait for PlatformIO to finish its setup (the status bar at the bottom shows progress). Then click the check mark (Build) in the bottom bar, or use the PlatformIO sidebar and pick `heltec_v3` then General > Build.

### Find the COM port

Plug in the board, then use either method:

- Device Manager: open Ports (COM & LPT). Look for "Silicon Labs CP210x USB to UART Bridge (COM5)". The number in brackets is your port.
- PowerShell: run `[System.IO.Ports.SerialPort]::GetPortNames()`, or `pio device list` if `pio` is on your PATH.

No port shows up? Install the [CP210x driver](https://www.silabs.com/software-and-tools/usb-to-uart-bridge-vcp-drivers?tab=downloads), and try another cable. See [Troubleshooting](TROUBLESHOOTING.md).

PlatformIO finds the port on its own. To pin it, add `upload_port = COM5` and `monitor_port = COM5` to the `[env:heltec_v3]` section of `platformio.ini`. Do not commit that change.

### Command line on Windows

If you installed the VS Code extension, `pio` lives in `%USERPROFILE%\.platformio\penv\Scripts`. Add that folder to your PATH, or run PlatformIO CLI commands from the "PlatformIO Core CLI" terminal inside VS Code.

## macOS

1. Install the tools. With [Homebrew](https://brew.sh/):

   ```bash
   brew install git python platformio
   ```

   You can use the VS Code extension instead.
2. Get the code:

   ```bash
   git clone https://github.com/justinnevins/xrp-ticker.git
   cd xrp-ticker
   git checkout v2
   ```

3. The board shows up as `/dev/cu.usbserial-XXXX` (list with `ls /dev/cu.*`). Recent macOS versions include the driver, so you do not install anything.

## Linux

1. Install the tools. On Debian or Ubuntu:

   ```bash
   sudo apt install git python3 python3-venv pipx
   pipx install platformio
   ```

2. Get the code:

   ```bash
   git clone https://github.com/justinnevins/xrp-ticker.git
   cd xrp-ticker
   git checkout v2
   ```

3. Give your user access to the serial port. The board shows up as `/dev/ttyUSB0`. Without access you see "Permission denied".

   ```bash
   sudo usermod -aG dialout $USER
   ```

   On Arch and Fedora the group is `uucp` or `dialout`. Check with `ls -l /dev/ttyUSB0`. Log out and log back in for the change to take effect.

4. Optional: install PlatformIO's udev rules so every user can reach the board:

   ```bash
   curl -fsSL https://raw.githubusercontent.com/platformio/platformio-core/develop/platformio/assets/system/99-platformio-udev.rules | sudo tee /etc/udev/rules.d/99-platformio-udev.rules
   sudo udevadm control --reload-rules
   sudo udevadm trigger
   ```

   Unplug the board and plug it in again.

5. If a serial port vanishes right after you plug in, a background service may have claimed it. `sudo apt remove brltty` fixes this on Ubuntu. `sudo systemctl stop ModemManager` is a quick test.

## Build, flash, monitor

Run these from the project folder. They work the same on every system.

```bash
pio run -e heltec_v3                 # build
pio run -e heltec_v3 -t upload       # build and flash over USB
pio device monitor                   # serial monitor, 115200 baud
```

The build environments in `platformio.ini`:

| Environment | Board | Output |
|---|---|---|
| `heltec_v3` | Heltec WiFi LoRa 32 V3, the ticker | `firmware.bin`, merged into the factory image below |
| `heltec_v4` | Heltec WiFi LoRa 32 V4 (not yet tested on hardware) | Same as V3. Releases name the files `xrp-ticker-v4-*.bin` |
| `t114` | Heltec Mesh Node T114 display node (nRF52840) | `firmware.uf2`. See [T114.md](T114.md) for flashing |
| `native` | Your computer | Unit tests only |

Do not hold PRG while you plug in the board. That starts the ROM bootloader. If a flash does not start, hold PRG, tap the reset button, then release PRG and try again.

The firmware version comes from the environment variable `XRPT_FW_VERSION`. If it is not set, the build uses `git describe --tags --always` with a leading `v` removed.

Flashing with `-t upload` writes the app, bootloader and partition table, but it does not erase your saved settings. A factory image (below) does the same as the browser installer.

## Build the factory image

The factory image is the single file the browser installer flashes. It holds the bootloader, partition table, boot_app0 and the app. You need [esptool](https://github.com/espressif/esptool) 5.x:

```bash
pip install "esptool>=5,<6"
pio run -e heltec_v3
python scripts/merge_image.py
```

This writes two files to `dist/`:

- `xrp-ticker-factory.bin`: flash this at offset 0. It erases settings.
- `xrp-ticker-app.bin`: the app only. Upload it in the settings app under System, or with `POST /update`. Settings stay.

To flash the factory image by hand:

```bash
python -m esptool --chip esp32s3 --baud 921600 write-flash 0x0 dist/xrp-ticker-factory.bin
```

Add `--port COM5` (Windows) or `--port /dev/ttyUSB0` (Linux) if esptool picks the wrong port.

## Run the tests

```bash
pio test -e native
```

The tests cover the config rules, currency handling and the price engine. They run on your computer, with no board needed. PlatformIO's `native` platform needs a C++ compiler: install `build-essential` on Linux, Xcode command line tools on macOS (`xcode-select --install`), or MinGW-w64 on Windows. If you do not want a compiler on Windows, push your branch and let CI run the tests.

CI runs the tests and a full firmware build on every push. Pushing a tag that starts with `v` builds a release.

## Device updates

A ticker reads `https://xrpticker.com/firmware/update.json` once a day. When it lists a newer version, the settings page shows an Update button. The ticker installs only images signed with the release key: `scripts/sign_release.py` signs them in `release.yml` with the Actions secret `XRPT_SIGNING_KEY`, and `src/update_key.h` holds the public half. A new version is on trial until it shows a price; if it crashes, restarts or finds nothing for 10 minutes, the bootloader returns to the old one.

To test against your own server, build with `-DXRPT_UPDATE_BASE='"http://192.168.1.10:8000/"'` and your own public key in `XRPT_UPDATE_KEY`.

## Edit the settings app

`web/index.html` is plain HTML, CSS and JavaScript. Edit it, then build. The build gzips it into `include/web_index_gz.h` (a generated file that git ignores). Keep it under 40 KB gzipped. CI fails the build above that.

The app talks to the ticker's API, so test changes on a real board: flash the firmware, then open http://xrp-ticker-XXXX.local (the address is on the Network view).
