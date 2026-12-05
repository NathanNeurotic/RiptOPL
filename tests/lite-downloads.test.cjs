// Run with: node --test tests/lite-downloads.test.cjs
const { test } = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const path = require("node:path");

const script = fs.readFileSync(path.join(__dirname, "../assets/lite-downloads.js"), "utf8");

async function setup() {
  const ids = new Map();
  const calls = [];
  const element = id => {
    if (!ids.has(id)) {
      ids.set(id, {
        checked: false, disabled: false, hidden: false, value: "",
        textContent: "", href: "", classList: { toggle() {} },
        removeAttribute(name) { this[name] = ""; },
        addEventListener(name, callback) { this[name] = callback; },
      });
    }
    return ids.get(id);
  };
  element("lite-family").value = "single";
  element("lite-channel").value = "rolling";
  element("lite-rolling-release").href = "https://github.com/NathanNeurotic/RiptOPL/releases/tag/rolling-lite";
  element("lite-stable-release").href = "https://github.com/NathanNeurotic/RiptOPL/releases/latest";
  const device = { value: "N" };
  const network = element("lite-network");
  network.value = "N";
  element("lite-single").querySelector = () => device;
  element("lite-modular").querySelectorAll = () => network.checked ? [network] : [];
  element("lite-ra").checked = true;
  const asset = name => ({ name, state: "uploaded", created_at: "2026-12-04T00:00:00Z" });
  const wanted = ["RIPTOPLITE-RA-N.ELF", "APP_RIPTOPLITE-RA-N.psu", "RIPTOPLITE-RA-N-v1.zip",
    "RIPTOPLITE-RA-N-UNPAKT.ELF", "APP_RIPTOPLITE-RA-N-UNPAKT.psu", "RIPTOPLITE-RA-N-UNPAKT-v1.zip",
    "RIPTOPLITE-RA-USB.ELF", "APP_RIPTOPLITE-RA-USB.psu", "RIPTOPLITE-RA-USB-v1.zip"];
  const fetch = async url => {
    calls.push(url);
    const data = url.endsWith("&page=1") ? Array.from({length: 100}, (_, i) => asset("other-" + i))
      : url.endsWith("&page=2") ? wanted.map(asset)
      : {id: 123, tag_name: "rolling-lite", assets: []};
    return {ok: true, json: async () => data};
  };
  vm.runInNewContext(script, {
    document: { getElementById: element },
    window: { addEventListener() {} }, fetch,
  });
  const refresh = () => element("lite-selector").change();
  await refresh();
  return {element, device, network, calls, refresh};
}

test("single-device networking + RA resolves the second page, including unpacked formats", async () => {
  const {element, calls, refresh} = await setup();
  assert.equal(element("lite-ra").disabled, false);
  assert.equal(element("lite-filename").textContent, "RIPTOPLITE-RA-N.ELF");
  assert.match(element("lite-zip").href, /RIPTOPLITE-RA-N-v1\.zip$/);
  assert.match(element("lite-psu").href, /APP_RIPTOPLITE-RA-N\.psu$/);
  assert.ok(calls.some(url => url.endsWith("page=2")));
  element("lite-unpakt").checked = true;
  await refresh();
  assert.equal(element("lite-filename").textContent, "RIPTOPLITE-RA-N-UNPAKT.ELF");
  assert.match(element("lite-zip").href, /RIPTOPLITE-RA-N-UNPAKT-v1\.zip$/);
});

test("single-device RA keeps its device; modular RA adds and locks N", async () => {
  const {element, device, network, refresh} = await setup();
  device.value = "USB";
  await refresh();
  assert.equal(element("lite-filename").textContent, "RIPTOPLITE-RA-USB.ELF");
  assert.equal(element("lite-single-ra-info").hidden, false);
  assert.equal(network.checked, false);
  element("lite-family").value = "modular";
  await refresh();
  assert.equal(network.checked, true);
  assert.equal(network.disabled, true);
  assert.equal(element("lite-ra").checked, true);
  assert.equal(element("lite-filename").textContent, "RIPTOPLITE-RA-N.ELF");
  element("lite-ra").checked = false;
  await refresh();
  assert.equal(network.disabled, false);
});
