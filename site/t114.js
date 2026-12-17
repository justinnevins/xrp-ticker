// T114 display node setup over Web Serial. Talks the XRPT line protocol (see docs/T114.md).
(function () {
  var $ = function (id) { return document.getElementById(id); };
  var port = null, writer = null, lines = [], waiters = [], reading = false;
  var btns = ["save", "flip", "dfu", "refresh"];
  var flipOn = false;

  function msg(t, cls) { var m = $("msg"); m.textContent = t; m.className = "msg" + (cls ? " " + cls : ""); }
  function enable(on) { btns.forEach(function (b) { $(b).disabled = !on; }); }

  if (!("serial" in navigator)) { $("unsupported").hidden = false; $("connect").disabled = true; return; }

  function onLine(l) {
    for (var i = 0; i < waiters.length; i++) {
      if (waiters[i].test(l)) { var w = waiters.splice(i, 1)[0]; w.done(l); return; }
    }
  }

  async function readLoop() {
    reading = true;
    var dec = new TextDecoderStream();
    var closed = port.readable.pipeTo(dec.writable).catch(function () {});
    var reader = dec.readable.getReader(), buf = "";
    try {
      for (;;) {
        var r = await reader.read();
        if (r.done) break;
        buf += r.value;
        var i;
        while ((i = buf.indexOf("\n")) >= 0) {
          var l = buf.slice(0, i).replace(/\r$/, "");
          buf = buf.slice(i + 1);
          if (l.indexOf("XRPT ") === 0) onLine(l);
        }
      }
    } catch (e) { /* port lost */ }
    reading = false;
    enable(false);
    $("port").textContent = "Disconnected";
    await closed;
  }

  function send(cmd, test, ms) {
    return new Promise(function (resolve) {
      var w = { test: test, done: function (l) { clearTimeout(t); resolve(l); } };
      var t = setTimeout(function () { var k = waiters.indexOf(w); if (k >= 0) waiters.splice(k, 1); resolve(null); }, ms || 4000);
      waiters.push(w);
      writer.write(new TextEncoder().encode(cmd + "\n")).catch(function () { resolve(null); });
    });
  }
  var isAnswer = function (l) { return /^XRPT (OK|ERR)/.test(l); };

  async function refresh() {
    var l = await send("XRPT INFO", function (x) { return x.indexOf("XRPT INFO ") === 0; });
    if (!l) { msg("No answer. Is this an XRP Ticker T114 with the display firmware?", "err"); return; }
    var d; try { d = JSON.parse(l.slice(10)); } catch (e) { msg("Unexpected answer from the device.", "err"); return; }
    flipOn = !!d.flip;
    var rows = [
      ["Firmware", d.fw], ["Channel link", d.link ? "Set" : "Not set"], ["Radio", d.radio || "-"],
      ["Frames heard", d.ours + " for this channel, " + d.rx + " total"],
      ["Pairs", String(d.pairs)], ["Last price", d.age_s < 0 ? "None yet" : d.age_s + " s ago"],
      ["Signal", d.age_s < 0 ? "-" : d.rssi + " dBm"]
    ];
    var dl = $("info"); dl.textContent = "";
    rows.forEach(function (r) {
      var dt = document.createElement("dt"); dt.textContent = r[0];
      var dd = document.createElement("dd"); dd.textContent = r[1];
      dl.appendChild(dt); dl.appendChild(dd);
    });
    dl.hidden = false;
  }

  $("connect").addEventListener("click", async function () {
    try {
      port = await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x239a }] });
      await port.open({ baudRate: 115200 });
      writer = port.writable.getWriter();
      readLoop();
      $("port").textContent = "Connected";
      enable(true);
      msg("");
      await refresh();
    } catch (e) {
      if (e && e.name === "NotFoundError") return;  // picker closed
      msg("Could not open the port: " + (e && e.message ? e.message : e), "err");
    }
  });

  $("save").addEventListener("click", async function () {
    var u = $("url").value.trim();
    if (u && u.indexOf("#") < 0) { msg("Paste the channel link from the Meshtastic app (it contains a # part).", "err"); return; }
    msg("Saving...");
    var l = await send("XRPT SET url " + u, isAnswer);
    if (l === "XRPT OK") { $("url").value = ""; msg(u ? "Saved. The T114 is listening." : "Link cleared.", "ok"); await refresh(); }
    else msg(l ? l.replace(/^XRPT ERR /, "") : "No answer from the T114.", "err");
  });

  $("flip").addEventListener("click", async function () {
    var l = await send("XRPT SET flip " + (flipOn ? "0" : "1"), isAnswer);
    if (l === "XRPT OK") { flipOn = !flipOn; msg("Screen flipped.", "ok"); } else msg("No answer from the T114.", "err");
  });

  $("dfu").addEventListener("click", async function () {
    await send("XRPT DFU", isAnswer, 1500);
    msg("The T114 is in update mode. Copy the .uf2 file onto the drive that appeared.", "ok");
  });

  $("refresh").addEventListener("click", function () { refresh(); });
})();
