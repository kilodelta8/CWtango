// CWtango static landing page helper — highlights the visitor's platform download button.
(function () {
  const hint = document.getElementById("platform-hint");
  if (!hint) return;

  const ua = navigator.userAgent || "";
  if (/Mac/i.test(ua)) {
    hint.textContent = "Detected macOS — grab the latest macOS release from GitHub Releases.";
  } else if (/Win/i.test(ua)) {
    hint.textContent = "Detected Windows — grab the latest Windows release from GitHub Releases.";
  } else if (/Linux/i.test(ua)) {
    hint.textContent = "Detected Linux — grab the latest Debian / Raspberry Pi 5 package from GitHub Releases.";
  }
})();
