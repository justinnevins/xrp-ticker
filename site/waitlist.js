// Waitlist form. Emails go to one insert-only table; the key below is a public
// (anon) key that can only insert rows. Leave WAITLIST.url empty to keep the form off.
const WAITLIST = { url: "", key: "" };

(function () {
  const form = document.getElementById("join");
  const email = document.getElementById("email");
  const kit = document.getElementById("kit");
  const out = document.getElementById("ok");
  const btn = form.querySelector("button");
  form.addEventListener("submit", async (e) => {
    e.preventDefault();
    const v = email.value.trim();
    if (!/^[^@\s]+@[^@\s]+\.[^@\s]+$/.test(v)) { out.textContent = "Enter an email address."; return; }
    if (!WAITLIST.url) { out.textContent = "The waitlist opens soon."; return; }
    btn.disabled = true;
    try {
      const r = await fetch(WAITLIST.url + "/rest/v1/xrpt_waitlist", {
        method: "POST",
        headers: { "apikey": WAITLIST.key, "Authorization": "Bearer " + WAITLIST.key,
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
