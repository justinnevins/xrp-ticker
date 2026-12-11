# Lab kit

Scripts that flash, provision and inspect a Heltec V3 from a Windows PC, so a
firmware change can be tested on real hardware without manual steps.

| File | Purpose |
|---|---|
| `lab.ps1` | All lab commands. Runs in Windows PowerShell 5.1 and PowerShell 7. |
| `labser.py` | Serial helper (pyserial). Opens the port without resetting the board, sends `XRPT` lines, renders the OLED frame as a PNG. |
| `lab.json` | Settings sent to the lab device. `<LAN IP>` is filled in by `findnode`. |

Put these three files and the firmware images (`xrp-ticker-factory.bin`,
`xrp-ticker-app.bin`) in one folder, then run:

```powershell
powershell -ExecutionPolicy Bypass -File .\lab.ps1 all -RunId test1
```

Every command writes `out\<command>.json` with `run_id`, `ts`, `ok` and details,
and exits 0 on success or 1 on failure. Pass a fresh `-RunId` each time and
ignore any result whose `run_id` differs. Add `-Evidence <name>` to copy the
result (and a fresh `frame.png` or `monitor.log`) to `evidence\<name>\`.

## Commands

| Command | Does |
|---|---|
| `setup` | Finds Python 3.10+ (installs 3.12 with winget if missing), installs esptool and pyserial |
| `port` | Finds the CP2102 port (USB VID 10C4, PID EA60) |
| `flash -Image factory\|app` | Factory image at 0x0 (erases settings) or app image at 0x10000 (keeps settings), then waits for `XRPT BOOT` |
| `wifi` | Reads the PC's current Wi-Fi name and saved key. The key is stored only as a DPAPI-encrypted file in `secrets\` and is never printed. If Windows needs admin rights to read it, one UAC prompt appears, once |
| `findnode` | Finds an XRPL node with WebSocket on port 6006 on the LAN |
| `provision [-Seconds n]` | Sends Wi-Fi plus `lab.json` with `XRPT SET`, waits for `XRPT IP`; `-Seconds` keeps logging afterwards |
| `ping`, `get`, `state`, `serial -Text "<line>"` | Serial commands |
| `frame` | Saves the OLED as `out\frame.png` (4x scale) |
| `http -Method GET\|POST -Path <p> [-Body <file or json>] [-Auth <pass>]` | HTTP request to the device |
| `upload -File <bin> [-Auth <pass>]` | Firmware upload to `/update` |
| `job -Path <p> -Body <file or json>` | Starts a job and polls `/api/job` until done (30 s) |
| `aps` | Lists visible Wi-Fi networks |
| `monitor -Seconds n [-Reset]` | Serial capture to `out\monitor.log` |
| `all` | `setup`, `port`, `flash`, `wifi`, `findnode`, `provision`, `state`, `frame`, `http GET /api/state`; writes `out\summary.json` |

The device IP for `http`, `upload` and `job` comes from the last `state` or
`provision` result, or from `-Ip`.
