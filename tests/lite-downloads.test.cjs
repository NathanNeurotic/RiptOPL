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
  element("lite-channel").value = "rolling";
  element("lite-rolling-release").href = "https://github.com/NathanNeurotic/RiptOPL/releases/tag/rolling-lite";
  element("lite-stable-release").href = "https://github.com/NathanNeurotic/RiptOPL/releases/latest";
  const hdd = {value: "H", checked: false};
  const network = element("lite-network");
  network.value = "N";
  element("lite-modular").querySelectorAll = () => [network, hdd].filter(input => input.checked);
  element("lite-ra").checked = true;
  const asset = name => ({ name, state: "uploaded", created_at: "2026-12-04T00:00:00Z" });
  const wanted = ["RIPTOPLITE-RA-N.ELF", "APP_RIPTOPLITE-RA-N.psu", "RIPTOPLITE-RA-N-v1.zip",
    "RIPTOPLITE-RA-N-UNPAKT.ELF", "APP_RIPTOPLITE-RA-N-UNPAKT.psu", "RIPTOPLITE-RA-N-UNPAKT-v1.zip",
    "RIPTOPLITE-CORE.ELF", "APP_RIPTOPLITE-CORE.psu", "RIPTOPLITE-H.ELF", "RIPTOPLITE-RA-NH.ELF"];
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
  return {element, hdd, network, calls, refresh};
}

test("modular networking + RA resolves the second page, including unpacked formats", async () => {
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

test("modular RA adds and locks N; standard can select CORE or HDD alone", async () => {
  const {element, hdd, network, refresh} = await setup();
  assert.equal(network.checked, true);
  assert.equal(network.disabled, true);
  hdd.checked = true;
  await refresh();
  assert.equal(element("lite-filename").textContent, "RIPTOPLITE-RA-NH.ELF");
  element("lite-ra").checked = false;
  await refresh();
  assert.equal(network.disabled, false);
  network.checked = false;
  await refresh();
  assert.equal(element("lite-filename").textContent, "RIPTOPLITE-H.ELF");
  hdd.checked = false;
  await refresh();
  assert.equal(element("lite-filename").textContent, "RIPTOPLITE-CORE.ELF");
});
