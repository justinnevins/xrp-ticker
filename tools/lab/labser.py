#!/usr/bin/env python3
"""Serial helper for the XRP Ticker lab kit.

Opens the port with DTR and RTS deasserted *before* open(), so opening does not
reset the board. Every command prints exactly one JSON object on stdout.

  labser.py PORT reset [--wait 10]           pulse EN, wait for XRPT BOOT
  labser.py PORT cmd "XRPT PING" [--timeout 5]
  labser.py PORT set [--timeout 40]          reads JSON from stdin, sends XRPT SET,
                                             waits for XRPT IP after a reboot
  labser.py PORT waitfor PREFIX [--timeout 300]  waits for a line starting with PREFIX
  labser.py PORT frame OUT.png [--inverted]  XRPT FRAME -> 512x256 PNG
  labser.py PORT monitor SECONDS FILE [--reset]
"""
import argparse
import json
import struct
import sys
import time
import zlib

import serial

BAUD = 115200


def open_port(port):
    s = serial.Serial()
    s.port = port
    s.baudrate = BAUD
    s.timeout = 0.1
    s.dtr = False
    s.rts = False
    s.open()
    return s


def readline(s, deadline):
    buf = bytearray()
    while time.time() < deadline:
        c = s.read(1)
        if not c:
            continue
        if c == b"\n":
            return buf.decode("utf-8", "replace").rstrip("\r")
        buf += c
    return None


def pulse_reset(s):
    s.dtr = False
    s.rts = True
    time.sleep(0.1)
    s.rts = False
    s.reset_input_buffer()


def wait_for(s, prefix, timeout, lines):
    deadline = time.time() + timeout
    while time.time() < deadline:
        ln = readline(s, deadline)
        if ln is None:
            break
        if ln:
            lines.append(ln)
        if ln.startswith(prefix):
            return ln
    return None


def out(obj, code=0):
    print(json.dumps(obj))
    sys.exit(code)


def cmd_reset(a):
    s = open_port(a.port)
    pulse_reset(s)
    lines = []
    boot = wait_for(s, "XRPT BOOT", a.wait, lines)
    s.close()
    out({"ok": boot is not None, "boot": boot, "lines": lines[-60:]}, 0 if boot else 1)


def send_and_reply(s, text, timeout, lines):
    s.reset_input_buffer()
    s.write((text + "\n").encode())
    s.flush()
    deadline = time.time() + timeout
    while time.time() < deadline:
        ln = readline(s, deadline)
        if ln is None:
            break
        if ln.startswith("XRPT OK") or ln.startswith("XRPT ERR"):
            return ln
        if ln:
            lines.append(ln)
    return None


def cmd_cmd(a):
    s = open_port(a.port)
    lines = []
    reply = send_and_reply(s, a.text, a.timeout, lines)
    s.close()
    res = {"ok": bool(reply and reply.startswith("XRPT OK")), "reply": reply, "lines": lines[-30:]}
    if reply and reply.startswith("XRPT OK "):
        body = reply[8:]
        try:
            res["json"] = json.loads(body)
        except ValueError:
            pass
    out(res, 0 if res["ok"] else 1)


def cmd_set(a):
    payload = json.loads(sys.stdin.buffer.read().decode('utf-8-sig'))
    text = "XRPT SET " + json.dumps(payload, separators=(",", ":"))
    s = open_port(a.port)
    lines = []
    reply = send_and_reply(s, text, 10, lines)
    ip = None
    if reply and reply.startswith("XRPT OK SAVED REBOOT"):
        got = wait_for(s, "XRPT IP ", a.timeout, lines)
        ip = got[8:].strip() if got else None
    elif reply and reply.startswith("XRPT OK"):
        ip = "unchanged"
    if a.after > 0:
        end = time.time() + a.after
        while time.time() < end:
            ln = readline(s, end)
            if ln:
                lines.append(ln)
    s.close()
    ok = bool(reply and reply.startswith("XRPT OK") and ip)
    out({"ok": ok, "reply": reply, "ip": ip, "lines": lines[-120:]}, 0 if ok else 1)


def png_write(path, w, h, rows):
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + bytes(r) for r in rows)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    data += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(data)


def render_frame(hexstr, path, inverted, scale=4):
    fb = bytes.fromhex(hexstr)
    if len(fb) != 1024:
        raise ValueError("frame is %d bytes, expected 1024" % len(fb))
    lit, unlit = (0x7F, 0xDC, 0xFF), (0, 0, 0)
    if inverted:
        lit, unlit = unlit, lit
    rows = []
    for y in range(64):
        row = []
        for x in range(128):
            on = (fb[(y // 8) * 128 + x] >> (y % 8)) & 1
            row.extend((lit if on else unlit) * scale)
        for _ in range(scale):
            rows.append(row)
    png_write(path, 128 * scale, 64 * scale, rows)
    return sum(bin(b).count("1") for b in fb)


def cmd_frame(a):
    s = open_port(a.port)
    lines = []
    reply = send_and_reply(s, "XRPT FRAME", 5, lines)
    s.close()
    if not reply or not reply.startswith("XRPT OK "):
        out({"ok": False, "reply": reply, "lines": lines}, 1)
    lit = render_frame(reply[8:].strip(), a.png, a.inverted)
    out({"ok": True, "png": a.png, "lit_pixels": lit, "inverted": a.inverted})


def cmd_waitfor(a):
    s = open_port(a.port)
    lines = []
    got = wait_for(s, a.prefix, a.timeout, lines)
    s.close()
    out({"ok": got is not None, "line": got, "lines": lines[-60:]}, 0 if got else 1)


def cmd_monitor(a):
    s = open_port(a.port)
    if a.reset:
        pulse_reset(s)
    end = time.time() + a.seconds
    n = 0
    with open(a.file, "w", encoding="utf-8") as f:
        while time.time() < end:
            ln = readline(s, end)
            if ln:
                f.write(ln + "\n")
                f.flush()
                n += 1
    s.close()
    out({"ok": True, "file": a.file, "lines": n})


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    sub = ap.add_subparsers(dest="c", required=True)
    p = sub.add_parser("reset")
    p.add_argument("--wait", type=float, default=10)
    p = sub.add_parser("cmd")
    p.add_argument("text")
    p.add_argument("--timeout", type=float, default=5)
    p = sub.add_parser("set")
    p.add_argument("--timeout", type=float, default=40)
    p.add_argument("--after", type=float, default=0)
    p = sub.add_parser("frame")
    p.add_argument("png")
    p.add_argument("--inverted", action="store_true")
    p = sub.add_parser("waitfor")
    p.add_argument("prefix")
    p.add_argument("--timeout", type=float, default=300)
    p = sub.add_parser("monitor")
    p.add_argument("seconds", type=float)
    p.add_argument("file")
    p.add_argument("--reset", action="store_true")
    a = ap.parse_args()
    try:
        {"reset": cmd_reset, "cmd": cmd_cmd, "set": cmd_set, "frame": cmd_frame, "monitor": cmd_monitor, "waitfor": cmd_waitfor}[a.c](a)
    except serial.SerialException as e:
        out({"ok": False, "error": "serial: %s" % e}, 1)


if __name__ == "__main__":
    main()
