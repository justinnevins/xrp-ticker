// Waitlist form. Emails go to one insert-only table; the key below is a public
// (publishable) key; the table only allows inserts of email, wants_kit and source.
// Set WAITLIST.url to "" to turn the form off.
const WAITLIST = { url: "https://xmtbwczbholtwfnrltwm.supabase.co", key: "sb_publishable_iP38wu4ZTDg03Etj8mdvVA_5rhZInTV" };

(function () {
  const form = document.getElementById("join");
  const email = document.getElementById("email");
  const kit = document.getElementById("kit");
  const out = document.getElementById("ok");
  const btn = form.querySelector("button");
  const hp = document.getElementById("hp");
  const MIN_MS = 2000; // bot trap: no person fills the form this soon after load
  form.addEventListener("submit", async (e) => {
    e.preventDefault();
    const v = email.value.trim();
    if (!/^[^@\s]+@[^@\s]+\.[^@\s]+$/.test(v)) { out.textContent = "Enter an email address."; return; }
    if (!WAITLIST.url) { out.textContent = "The waitlist opens soon."; return; }
    // Say it failed, not "you're on the list", so a person caught by mistake retries.
    if (hp.value || performance.now() < MIN_MS) {
      hp.value = "";
      out.textContent = "That did not go through. Please try again.";
      return;
    }
    btn.disabled = true;
    try {
      const r = await fetch(WAITLIST.url + "/rest/v1/xrpt_waitlist", {
        method: "POST",
        headers: { "apikey": WAITLIST.key,
                   "Content-Type": "application/json", "Prefer": "return=minimal" },
        body: JSON.stringify({ email: v, wants_kit: kit.checked, source: location.hostname })
      });
      if (r.ok || r.status === 409) {
        out.textContent = "You're on the list. We'll email you when units are ready.";
        form.reset();
      } else {
        out.textContent = "That did not go through. Please try again.";
      }
    } catch (err) {
      out.textContent = "That did not go through. Please try again.";
    }
    btn.disabled = false;
  });
})();
