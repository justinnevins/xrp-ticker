# Troubleshooting

## The installer shows no port

1. Use Chrome or Edge. Safari and Firefox cannot talk to USB devices.
2. Use a USB cable that carries data. Many cables only charge. If the board's screen lights up but no port appears, swap the cable.
3. Plug the board straight into the computer, not through a hub.
4. In the port list, pick the entry named "CP210x" or "USB to UART". Pick the one that appears when you plug the board in.
5. Close anything else that uses the port: a serial monitor, the Arduino IDE, PlatformIO.

### Windows

Open Device Manager and look under Ports (COM & LPT). If the board shows up under Other devices with a warning icon, install the [Silicon Labs CP210x driver](https://www.silabs.com/developer/usb-to-uart-bridge-vcp-drivers), then unplug and replug the board.

### macOS

No driver is needed on recent versions. The port is named like `cu.usbserial-0001`. If it is missing, try another cable and another USB port.

### Linux

You may see "Permission denied". Add your user to the serial group, then log out and back in:

```bash
sudo usermod -aG dialout $USER
```

If the port appears and then vanishes, a background service grabbed it. On Ubuntu, remove `brltty` (`sudo apt remove brltty`). See [Building from source](DEVELOPING.md) for udev rules.

### The install starts, then fails

- Try a slower, shorter cable and a different USB port.
- Unplug the board, hold PRG, plug it in, then release PRG. The board is now in bootloader mode. Click Install again. After the install, unplug and replug the board without PRG held.

## The ticker will not join Wi-Fi

The ESP32-S3 only works on 2.4 GHz Wi-Fi. It cannot see 5 GHz networks.

- If your router uses one name for both bands, it usually works. If the install cannot join, create a separate 2.4 GHz network name in your router settings.
- Check the password. It must be 8 to 63 characters. Names and passwords are case sensitive.
- Move the ticker closer to the router. In the settings app, the Wi-Fi tab's scan shows signal strength.
- Wi-Fi networks that need a web page login (hotels, some campuses) do not work.

After two failed joins, the ticker starts its setup hotspot. See the next section.

## The setup hotspot and captive portal

When the ticker has no Wi-Fi, or cannot join, its screen shows `SETUP`, a network name like `XRPT-1A2B` and an 8 digit PIN.

1. On your phone, pick `XRPT-...` in your Wi-Fi list and type the PIN as the password.
2. Your phone should open the setup page by itself. If not, open http://192.168.4.1/ in a browser.
3. On the Wi-Fi tab, add your network (Add network if others are saved) and save.

Tips:

- The PIN changes every time setup mode starts. It only appears on the ticker's screen.
- If your phone says "no internet" and offers to disconnect, stay connected.
- Turn off mobile data on the phone if the page does not open.
- Some phones block the setup page when a VPN or private DNS is on. Turn those off for a minute.
- The hotspot is 2.4 GHz and uses channel 1.
- Setup mode started from the button or the settings app does not retry your saved Wi-Fi. It closes by itself after 15 minutes with no activity.
- If setup mode started on its own, the ticker retries your saved Wi-Fi every 5 minutes, but only while no phone is joined to the hotspot.

To start setup mode yourself, hold PRG for 8 seconds. Hold it 8 seconds again to leave.

## http://xrp-ticker-XXXX.local does not open

The Network view on the screen shows this ticker's address. Before 2.6.0 every ticker used http://xrp-ticker.local, so two tickers on one network clashed.

- Make sure your computer is on the same network as the ticker.
- Use the IP address from the ticker's Network view instead, for example http://192.168.1.77.
- Windows 10 and later, macOS and most Linux systems handle `.local` names. On older Windows, install Bonjour or use the IP address.
- If you changed the device name, the address is `http://<name>.local`.
- Some routers block device to device traffic ("client isolation" or "AP isolation"). Turn that off, or use a network without it.
- Guest networks often block `.local` names.

## The screen says "NO WIFI", "Connecting..." or "Waiting for price"

- "NO WIFI": the ticker lost your network. It reconnects with a growing delay. After 5 minutes it starts its setup hotspot.
- "Connecting...": it is looking for a node. Check your internet connection. Use the Test button on the Connection tab.
- "Waiting for price": the node is up and the ticker has no quote yet. This clears in seconds.
- "No offers for pair": the order book and the AMM pool for that pair are empty. Use the Test button on the Prices tab. Check the currency code and issuer address.

## TLS failed on a custom node

`TLS failed` means the ticker could not verify the node's certificate for a `wss://` address. The ticker trusts a fixed set of root certificates: Let's Encrypt (ISRG Root X1, X2, YE and YR), Google Trust Services, and the roots used by xrplcluster.com and the Ripple public nodes. Nodes signed by other authorities fail.

What to try:

1. Test the node from the Connection tab and read the message.
2. If the node is on your own network, use `ws://` with the IP address, for example `ws://192.168.1.10:6006/`. Plain `ws://` is only allowed for local addresses (10.x, 172.16 to 172.31, 192.168.x, `.local` names, or names with no dots).
3. If you want `wss://` to a local node, turn on "Skip certificate check". The connection is encrypted but the ticker does not check who is on the other end. Only use it on a network you trust.
4. For a public node, check that its certificate chain is complete and has not expired.
5. Self signed certificates always fail unless you skip the check.

The Network view and `/api/state` show `tls` as `verified`, `unverified` or `none` so you can see which mode a node uses.

If your own node's certificate was renewed and the ticker stopped connecting, the new certificate may come from a different root. Add a working node (such as `wss://xrplcluster.com:443/`) as a backup. The ticker moves to the next node in the list when one fails.

## A node test says "Timed out after 8 s" or "Not an XRPL node"

- Check the host, port and path. Public nodes use port 443. Your own node may use 6006 or 51233 with `ws://` or `wss://`.
- Check that the node accepts WebSocket connections from your network.
- "Not an XRPL node" means something answered, but it was not a rippled WebSocket.

## The price looks wrong or is missing

- Use Test on the Prices tab. The result shows bid, ask and AMM prices separately.
- Set Price source to `book` or `amm` if one of them is thin.
- Pairs are priced in the quoted currency per 1 XRP. The issuer address must match the issuer of the currency.
- The Chart view needs time. It collects one sample a minute and shows "Collecting data (1/min)" until it has two.
- The Portfolio view shows "Loading..." until the ticker has read your wallets.

## Reinstalling erases your settings

The browser installer writes the whole flash from address 0. That wipes your saved Wi-Fi, nodes, pairs and wallets.

To keep your settings:

- Update from the settings app instead: System > Firmware, and upload `xrp-ticker-app.bin` from the release page. The ticker rejects the factory image there.
- Or download a backup first (System > Download backup). After the install, set up Wi-Fi, then use Restore. The backup holds no passwords, so enter your Wi-Fi password and admin password again.

## Reset the ticker

- Hold PRG for 5 seconds while the splash screen shows (during the first moments after power on). The screen counts down "Reset in 5...". Release early to cancel. This erases all settings.
- Or open System > Factory reset in the settings app. Type the device name to confirm.
- Or send `XRPT RESET` over USB serial.

## I forgot the admin password

Reset the ticker as above, then set it up again. A factory reset is the only way to clear a lost password. You can restore a backup afterward.

## Still stuck

Open the serial monitor (115200 baud, for example `pio device monitor`). The ticker prints `XRPT LOG` lines that say why a join or a node connection failed. Open an issue at https://github.com/justinnevins/xrp-ticker/issues and include those lines. Remove your Wi-Fi name if you do not want to share it.
