(function () {
  "use strict";

  const selector = document.getElementById("lite-selector");
  const channel = document.getElementById("lite-channel");
  const ra = document.getElementById("lite-ra");
  const unpacked = document.getElementById("lite-unpakt");
  const filename = document.getElementById("lite-filename");
  const raNote = document.getElementById("lite-ra-note");
  const elf = document.getElementById("lite-elf");
  const psu = document.getElementById("lite-psu");
  const zip = document.getElementById("lite-zip");
  const stable = document.getElementById("lite-stable-release").href;
  const rolling = document.getElementById("lite-rolling-release").href;
  const api = "https://api.github.com/repos/NathanNeurotic/RiptOPL/releases/";
  const assets = {};
  let selection = 0;

  function releaseAssets(isStable) {
    const key = isStable ? "latest" : "tags/rolling-lite";
    if (!assets[key]) {
      assets[key] = fetch(api + key)
        .then(response => response.ok ? response.json() : {})
        .then(release => Array.isArray(release.assets) ? release.assets : [])
        .catch(() => []);
    }
    return assets[key];
  }

  async function showDownload() {
    const request = ++selection;
    const device = selector.querySelector('input[name="lite-device"]:checked').value;
    const isStable = channel.value === "stable";
    const release = isStable ? stable : rolling;
    const base = isStable ? stable + "/download/" : rolling.replace("/tag/", "/download/") + "/";
    const stem = "RIPTOPLITE-" + (ra.checked ? "RA-" : "") + device + (unpacked.checked ? "-UNPAKT" : "");

    filename.textContent = stem + ".ELF";
    elf.href = base + stem + ".ELF";
    psu.href = base + "APP_" + stem + ".psu";
    zip.href = release;
    zip.textContent = "Find RA ZIP on GitHub";
    zip.hidden = raNote.hidden = !ra.checked;
    elf.classList.toggle("ghost", ra.checked);

    if (!ra.checked) return;
    const names = await releaseAssets(isStable);
    if (request !== selection) return;
    const match = names.find(asset => asset.name.startsWith(stem + "-v") && /^[\w.-]+\.zip$/.test(asset.name));
    if (match) {
      zip.href = base + match.name;
      zip.textContent = "Download RA ZIP";
    }
  }

  selector.addEventListener("change", showDownload);
  window.addEventListener("pageshow", showDownload);
  showDownload();
  selector.hidden = false;
})();
