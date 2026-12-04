(function () {
  "use strict";

  const selector = document.getElementById("lite-selector");
  const family = document.getElementById("lite-family");
  const channel = document.getElementById("lite-channel");
  const modular = document.getElementById("lite-modular");
  const single = document.getElementById("lite-single");
  const network = document.getElementById("lite-network");
  const ra = document.getElementById("lite-ra");
  const networkRequired = document.getElementById("lite-network-required");
  const unpacked = document.getElementById("lite-unpakt");
  const filename = document.getElementById("lite-filename");
  const status = document.getElementById("lite-status");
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
        .then(response => response.ok ? response.json() : null)
        .then(release => {
          if (!Array.isArray(release?.assets)) return null;
          if (isStable ? !/^v\d+\.\d+\.\d+$/.test(release.tag_name) : release.tag_name !== "rolling-lite") {
            return { tag: null, names: new Set() };
          }
          const listed = release.assets.filter(asset => asset.state === "uploaded" && typeof asset.name === "string");
          listed.sort((a, b) => (Date.parse(b.created_at) || 0) - (Date.parse(a.created_at) || 0));
          return { tag: release.tag_name, names: new Set(listed.map(asset => asset.name)) };
        })
        .catch(() => null)
        .then(inventory => {
          if (inventory === null) delete assets[key];
          return inventory;
        });
    }
    return assets[key];
  }

  async function showDownload() {
    const request = ++selection;
    const isModular = family.value === "modular";
    modular.hidden = !isModular;
    single.hidden = isModular;
    const requireNetwork = isModular && ra.checked;
    if (requireNetwork) network.checked = true;
    network.disabled = requireNetwork;
    networkRequired.hidden = !requireNetwork;

    const variant = isModular
      ? Array.from(modular.querySelectorAll('input[name="lite-feature"]:checked'), input => input.value).join("") || "CORE"
      : single.querySelector('input[name="lite-device"]:checked').value;
    const stem = "RIPTOPLITE-" + (ra.checked ? "RA-" : "") + variant + (unpacked.checked ? "-UNPAKT" : "");
    const elfName = stem + ".ELF";
    const psuName = "APP_" + stem + ".psu";
    const isStable = channel.value === "stable";
    const release = isStable ? stable : rolling;

    filename.textContent = "";
    status.textContent = "Checking the selected release for this build…";
    raNote.hidden = true;
    for (const link of [elf, psu, zip]) {
      link.hidden = true;
      link.removeAttribute("href");
    }

    const inventory = await releaseAssets(isStable);
    if (request !== selection) return;
    if (isModular && inventory === null) {
      status.textContent = "GitHub’s release assets could not be checked. Try again or open the release below.";
      return;
    }
    const names = inventory?.names;
    const base = isStable
      ? (inventory ? stable.replace(/\/latest$/, "/download/" + inventory.tag) + "/" : stable + "/download/")
      : rolling.replace("/tag/", "/download/") + "/";
    if (names && !names.has(elfName)) {
      status.textContent = isModular
        ? "This configuration is unavailable in the selected channel. Try the other channel or choose Single-device."
        : "This build is unavailable in the selected channel. Choose another build or channel.";
      return;
    }

    filename.textContent = elfName;
    status.textContent = "";
    elf.href = base + elfName;
    elf.hidden = false;
    elf.classList.toggle("ghost", ra.checked);
    if (!names || names.has(psuName)) {
      psu.href = base + psuName;
      psu.hidden = false;
    }
    if (ra.checked) {
      const match = names && Array.from(names).find(name => name.startsWith(stem + "-v") && /^[\w.-]+\.zip$/.test(name));
      zip.href = match ? base + match : release;
      zip.textContent = match ? "Download RA ZIP" : "Find RA ZIP on GitHub";
      zip.hidden = raNote.hidden = false;
    }
  }

  selector.addEventListener("change", showDownload);
  window.addEventListener("pageshow", showDownload);
  showDownload();
  selector.hidden = false;
})();
