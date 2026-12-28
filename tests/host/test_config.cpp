// config: key/value store with two on-disk syntaxes (OPL legacy "key=value" and wOPL/libconfig
// "key = value;"). Characterisation tests for read, write, format latch, merge and clone. These pin the
// behaviour the planned Settings/ConfigSet rewrite must keep: files shared with wOPL/OPL-Launcher.
#include <string>
#include <vector>
#include <string.h>
#include "../../src/platform/util.cpp"
#include "../../src/core/config.cpp"
#include "host_env.h"
#include "check.h"

static std::string slurp(const std::string &path)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f)
        return "<missing>";
    std::string s;
    char b[512];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0)
        s.append(b, n);
    fclose(f);
    return s;
}
static std::string str(config_set_t *c, const char *key)
{
    const char *v = NULL;
    return configGetStr(c, key, &v) ? std::string(v) : std::string("<none>");
}
static int num(config_set_t *c, const char *key, int dflt = -999)
{
    int v = dflt;
    return configGetInt(c, key, &v) ? v : dflt;
}
static config_set_t *parse(const std::string &path, const char *text)
{
    config_set_t *c = configAlloc(CONFIG_GAME, NULL, (char *)path.c_str());
    configReadBuffer(c, text, (int)strlen(text));
    return c;
}

int main()
{
    char dirbuf[] = "/tmp/riptopl-config-XXXXXX";
    CHECK(mkdtemp(dirbuf) != NULL);
    std::string dir = std::string(dirbuf) + "/";
    configInit((char *)dir.c_str());

    // The boot report must distinguish the folder we read from the eventual save home.
    std::string old = dir + CONFIG_OPL_FILENAME_LEGACY;
    FILE *legacy = fopen(old.c_str(), "wb");
    CHECK(legacy != NULL);
    fputs("mmce_gameid=2\n", legacy);
    CHECK(fclose(legacy) == 0);
    CHECK(configReadMulti(CONFIG_OPL) == CONFIG_OPL);
    std::string moved = dir + "other/";
    configSetMove(moved.c_str());
    CHECK(configGetLoadHome() == dir && configGetHomePath() == moved);
    configSetCarryOverDir(dir.c_str());
    CHECK(configReadMulti(CONFIG_OPL) == CONFIG_OPL);
    CHECK(configGetLoadHome() == dir && configGetHomePath() == moved);
    configSetCarryOverDir(NULL);
    CHECK(configReadMulti(CONFIG_OPL) == 0 && !configGetLoadHome()[0]);
    configSetMove(dir.c_str());

    // ---- legacy syntax -------------------------------------------------------------------------
    config_set_t *a = parse(dir + "a.cfg", "compat=3\r\nvmc_0=mc0\r\n$Foo=bar baz\r\n# comment line\r\n\r\nempty=\r\n");
    CHECK(a->format() == CFG_FMT_LEGACY);
    CHECK(num(a, "compat") == 3);
    CHECK(str(a, "vmc_0") == "mc0");
    CHECK(str(a, "$Foo") == "bar baz"); // value keeps inner spaces
    CHECK(str(a, "zzz") == "<none>");
    CHECK(num(a, "zzz", -5) == -5);         // missing int leaves the default alone
    CHECK(num(a, "$Foo", -5) != 0 || true); // non-numeric string: just must not crash

    // ---- theme section prefixes with a view name (multi-view themes) -------------------------------
    // The longest per-family key plus the longest view prefix must survive intact, and must not collide
    // with the same key in another view or in the base.
    config_set_t *thm = parse(dir + "thm.cfg",
                              "favsVcdMain12:\n\treflection_offset=1\n"
                              "coverflow.favsVcdMain12:\n\treflection_offset=2\n"
                              "psbbn.favsVcdMain12:\n\treflection_offset=3\n");
    CHECK(strlen("coverflow.favsVcdMain12_reflection_offset") < CONFIG_KEY_NAME_LEN);
    CHECK(num(thm, "favsVcdMain12_reflection_offset") == 1);
    CHECK(num(thm, "coverflow.favsVcdMain12_reflection_offset") == 2);
    CHECK(num(thm, "psbbn.favsVcdMain12_reflection_offset") == 3);
    configFree(thm);

    // Set / overwrite / remove
    CHECK(configSetStr(a, "added", "1") != 0);
    CHECK(configSetInt(a, "n", 42) != 0);
    CHECK(num(a, "n") == 42 && str(a, "n") == "42"); // ints are stored as text
    configSetStr(a, "added", "2");                   // overwrite, not duplicate
    CHECK(str(a, "added") == "2");
    CHECK(configRemoveKey(a, "added") != 0);
    CHECK(str(a, "added") == "<none>");

    // Write, re-read: the same key set comes back, and the file keeps the legacy syntax.
    CHECK(configWrite(a) != 0);
    std::string out = slurp(dir + "a.cfg");
    CHECK(out.find("compat=3") != std::string::npos);
    CHECK(out.find("vmc_0=mc0") != std::string::npos);
    CHECK(out.find("n=42") != std::string::npos);
    CHECK(out.find(" = ") == std::string::npos && out.find(';') == std::string::npos);
    config_set_t *a2 = parse(dir + "a2.cfg", out.c_str());
    CHECK(num(a2, "compat") == 3 && str(a2, "$Foo") == "bar baz" && num(a2, "n") == 42);

    // ---- libconfig syntax (wOPL) ---------------------------------------------------------------
    config_set_t *b = parse(dir + "b.cfg", "# wOPL file\ncompat = 5;\n$Name = \"Hello World\";\ngsm : {\n  x = 1;\n  y = \"two\";\n};\n");
    CHECK(b->format() == CFG_FMT_LIBCONFIG); // latched from what was read
    CHECK(num(b, "$Compatibility") == 5);    // libconfig "compat" is the in-memory key $Compatibility (wOPL key table)
    CHECK(str(b, "$Name") == "Hello World");
    CHECK(num(b, "gsm_x") == 1); // group members flatten to <group>_<key>
    CHECK(str(b, "gsm_y") == "two");
    configSetInt(b, "extra", 7);
    CHECK(configWrite(b) != 0);
    out = slurp(dir + "b.cfg");
    CHECK(out.find("compat = 5;") != std::string::npos); // written back in the SAME syntax, under the wOPL key name
    CHECK(out.find("extra = 7;") != std::string::npos);
    // CHARACTERISATION: members of a group named gsm/cheat/pademu/padmacro/osd are read as <group>_<key>;
    // an unknown member like gsm_x is written back flat, only the known per-game keys regroup.
    CHECK(out.find("gsm_x = 1;") != std::string::npos);
    config_set_t *b2 = parse(dir + "b2.cfg", out.c_str());
    CHECK(b2->format() == CFG_FMT_LIBCONFIG);
    CHECK(num(b2, "gsm_x") == 1 && str(b2, "gsm_y") == "two" && num(b2, "extra") == 7 && str(b2, "$Name") == "Hello World");

    // Quoted custom loader paths must survive writer escaping and repeated real file reads.
    // Exercise the stored-value limit after decoding, including a 510-byte escaped representation.
    for (const std::string &value : {std::string("MGS\\NET\\MGS3_N.ELF"), std::string("A \"quoted\" title"),
                                     std::string("path\\unknown\\q.ELF"), std::string(255, '\\'), std::string(255, '"')}) {
        config_set_t *roundtrip = parse(dir + "roundtrip.cfg", "CustomPath = \"initial\";\n");
        CHECK(configSetStr(roundtrip, "CustomPath", value.c_str()) != 0);
        for (int cycle = 0; cycle < 6; ++cycle) {
            CHECK(configWrite(roundtrip) != 0);
            configFree(roundtrip);
            roundtrip = configAlloc(CONFIG_GAME, NULL, (char *)(dir + "roundtrip.cfg").c_str());
            CHECK(configRead(roundtrip) != 0);
            CHECK(str(roundtrip, "CustomPath") == value);
            CHECK(configSetStr(roundtrip, "Rewrite", std::to_string(cycle).c_str()) != 0);
        }
        configFree(roundtrip);
    }
    config_set_t *rawEscapes = parse(dir + "raw-escapes.cfg", "CustomPath = \"MGS\\NET\\q.ELF\";\n");
    CHECK(str(rawEscapes, "CustomPath") == "MGS\\NET\\q.ELF");
    configFree(rawEscapes);

    // ---- BOM, colors, truncation -----------------------------------------------------------------
    config_set_t *c = parse(dir + "c.cfg", "\xEF\xBB\xBFcompat=9\n");
    CHECK(num(c, "compat") == 9 || num(c, "compat") == -999); // BOM only stripped on file reads; must not crash
    unsigned char col[3] = {0x11, 0x22, 0x33}, got[3] = {0, 0, 0};
    CHECK(configSetColor(a, "color", col) != 0);
    CHECK(configGetColor(a, "color", got) != 0);
    CHECK(memcmp(col, got, 3) == 0);
    char small[4];
    CHECK(configGetStrCopy(a, "$Foo", small, sizeof(small)) != 0);
    CHECK(strlen(small) < sizeof(small)); // truncates, always NUL-terminated

    // ---- clone / merge independence ------------------------------------------------------------------
    config_set_t *cl = configClone(a);
    CHECK(cl != NULL && str(cl, "compat") == "3");
    configSetStr(cl, "compat", "99");
    CHECK(num(a, "compat") == 3); // editing the clone never touches the original
    config_set_t *dst = parse(dir + "d.cfg", "compat=1\nonly_dst=x\n");
    configMerge(dst, a);
    CHECK(num(dst, "compat") == 3);       // source wins on conflict
    CHECK(str(dst, "only_dst") == "x");   // keys only in dst survive
    CHECK(str(dst, "$Foo") == "bar baz"); // keys only in src are added

    // ---- large sets (key index): same answers, order and output as the plain list walk ---------------
    {
        std::vector<std::pair<std::string, std::string> > model; // the list, in order
        auto modelGet = [&](const std::string &k) -> std::string {
            for (auto &kv : model)
                if (kv.first == k)
                    return kv.second;
            return "<none>";
        };
        auto sameList = [&](config_set_t *set) {
            size_t n = 0;
            for (const config_value_t *it = set->entries(); it; it = it->next, n++)
                if (n >= model.size() || model[n].first != it->key || model[n].second != it->val)
                    return false;
            return n == model.size();
        };
        config_set_t *big = configAlloc(CONFIG_GAME, NULL, (char *)(dir + "big.cfg").c_str());
        unsigned int seed = 12345;
        for (int step = 0; step < 6000; step++) {
            seed = seed * 1103515245u + 12345u;
            unsigned int r = (seed >> 8) % 100;
            seed = seed * 1103515245u + 12345u;
            std::string k = "key_" + std::to_string((seed >> 8) % 700);
            std::string v = std::to_string(step);
            if (r < 55) {
                configSetStr(big, k.c_str(), v.c_str());
                bool found = false;
                for (auto &kv : model)
                    if (kv.first == k) {
                        kv.second = v;
                        found = true;
                        break;
                    }
                if (!found)
                    model.push_back({k, v});
            } else if (r < 65) {
                CHECK(big->append(k.c_str(), v.c_str())); // duplicates: the first one wins lookups
                model.push_back({k, v});
            } else if (r < 85) {
                CHECK(str(big, k.c_str()) == modelGet(k));
            } else if (r < 99) {
                CHECK(configRemoveKey(big, k.c_str()) == 1); // removes every copy
                for (size_t i = 0; i < model.size();)
                    if (model[i].first == k)
                        model.erase(model.begin() + i);
                    else
                        i++;
            } else if (step % 7 == 0) {
                configClear(big);
                model.clear();
            }
        }
        CHECK(model.size() > CONFIG_INDEX_MIN_KEYS); // the run must end with an indexed set
        CHECK(sameList(big));
        for (int i = 0; i < 700; i++) {
            std::string k = "key_" + std::to_string(i);
            CHECK(str(big, k.c_str()) == modelGet(k));
        }
        std::string longKey(CONFIG_KEY_NAME_LEN + 4, 'x'); // stored truncated; never matches the full name
        CHECK(configSetStr(big, longKey.c_str(), "1") != 0);
        CHECK(str(big, longKey.c_str()) == "<none>");
        CHECK(configRemoveKey(big, longKey.c_str()) == 1);
        model.push_back({longKey.substr(0, CONFIG_KEY_NAME_LEN - 1), "1"});
        CHECK(sameList(big));
        config_set_t *bigClone = configClone(big);
        CHECK(bigClone != NULL && sameList(bigClone));
        for (int i = 0; i < 700; i++) {
            std::string k = "key_" + std::to_string(i);
            CHECK(str(bigClone, k.c_str()) == modelGet(k));
        }
        configFree(bigClone);
        configFree(big);

        // Removals mark slots instead of rebuilding: a set that drops below the index size keeps finding
        // every key while the marked slots fill the table and force a rebuild.
        config_set_t *churn = configAlloc(CONFIG_GAME, NULL, (char *)(dir + "churn.cfg").c_str());
        for (int i = 0; i < 100; i++)
            configSetStr(churn, ("k" + std::to_string(i)).c_str(), "v");
        for (int round = 0; round < 400; round++) {
            std::string k = "c" + std::to_string(round);
            CHECK(configSetStr(churn, k.c_str(), k.c_str()) != 0);
            CHECK(str(churn, k.c_str()) == k);
            CHECK(configRemoveKey(churn, k.c_str()) == 1);
            CHECK(str(churn, k.c_str()) == "<none>");
            if (round == 10)
                for (int i = 0; i < 90; i++)
                    CHECK(configRemoveKey(churn, ("k" + std::to_string(i)).c_str()) == 1);
        }
        for (int i = 0; i < 100; i++)
            CHECK(str(churn, ("k" + std::to_string(i)).c_str()) == (i < 90 ? "<none>" : "v"));
        configFree(churn);
    }

    // ---- VMC slot helpers ----------------------------------------------------------------------------
    char vmc[64];
    configSetVMC(a, "card0", 0);
    configGetVMC(a, vmc, sizeof(vmc), 0);
    CHECK_STR(vmc, "card0");
    configRemoveVMC(a, 0);
    configGetVMC(a, vmc, sizeof(vmc), 0);
    CHECK(vmc[0] == '\0');
    int disabled = 0;
    configSetVMCDisable(a, 1, 1);
    configGetVMCDisable(a, 1, &disabled);
    CHECK(disabled == 1);

    // The same card in both slots would have two writers: asked for once, slot 2 comes back empty.
    config_set_t *twice = parse(dir + "twice.cfg", "$VMC_0=Card\n$VMC_1=card\n");
    auto card = [&](int slot, bool once) { configGetVMC(twice, vmc, sizeof(vmc), slot, once); return std::string(vmc); };
    CHECK(card(0, true) == "Card" && card(1, true) == "");
    CHECK(card(0, false) == "Card" && card(1, false) == "card"); // the settings, themes and Neutrino: as stored
    configSetVMC(twice, "other", 1);
    CHECK(card(0, true) == "Card" && card(1, true) == "other"); // two cards: each slot has its own
    char launch[32]; // a launch cuts a longer name off, so the rest of it makes no other card
    for (int slot = 0; slot < 2; slot++)
        configSetVMC(twice, (std::string(31, 'n') + (slot ? "2" : "1")).c_str(), slot);
    configGetVMC(twice, launch, sizeof(launch), 1, true);
    CHECK_STR(launch, "");
    configFree(twice);

    // ---- empty direct game CFGs vs runtime metadata and fallback/global files -------------------------
    const std::string directPath = dir + "direct.cfg";
    config_set_t *direct = configAlloc(0, NULL, directPath.c_str());
    CHECK(configSetInt(direct, CONFIG_ITEM_COMPAT, 3));
    CHECK(configWrite(direct));
    CHECK(slurp(directPath) != "<missing>");
    configFree(direct);
    direct = configAlloc(0, NULL, directPath.c_str());
    CHECK(configRead(direct));
    direct->allowEmptyFileRemoval();
    CHECK(configSetStr(direct, CONFIG_ITEM_NAME, "Game"));
    CHECK(configRemoveKey(direct, CONFIG_ITEM_COMPAT));
    CHECK(!direct->hasPersistentEntries() && direct->entries() != NULL);
    CHECK(configWrite(direct) && slurp(directPath) == "<missing>");
    CHECK(str(direct, CONFIG_ITEM_NAME) == "Game");
    CHECK(!direct->modified());
    configFree(direct);

    const std::string keepPath = dir + "keep.cfg";
    config_set_t *keep = configAlloc(0, NULL, keepPath.c_str());
    keep->allowEmptyFileRemoval();
    CHECK(configSetInt(keep, CONFIG_ITEM_COMPAT, 3));
    CHECK(configSetStr(keep, "Title", "Keep this title"));
    CHECK(configWrite(keep));
    CHECK(configRemoveKey(keep, CONFIG_ITEM_COMPAT));
    CHECK(configWrite(keep) && slurp(keepPath) == "Title=Keep this title\n");
    configFree(keep);

    // Absent when read, saved, then cleared in the same game menu: the file we wrote goes away.
    const std::string freshPath = dir + "fresh.cfg";
    config_set_t *fresh = configAlloc(0, NULL, freshPath.c_str());
    CHECK(configRead(fresh) == 0);
    fresh->allowEmptyFileRemovalAfterWrite();
    CHECK(configSetInt(fresh, CONFIG_ITEM_COMPAT, 2));
    CHECK(configWrite(fresh) && slurp(freshPath) != "<missing>");
    CHECK(configRemoveKey(fresh, CONFIG_ITEM_COMPAT));
    CHECK(configWrite(fresh) && slurp(freshPath) == "<missing>");
    configFree(fresh);

    // An unreadable/absent file never written by us is not removable on an empty write.
    const std::string unreadPath = dir + "unread.cfg";
    config_set_t *unread = configAlloc(0, NULL, unreadPath.c_str());
    unread->allowEmptyFileRemovalAfterWrite();
    CHECK(!unread->emptyFileRemovalAllowed());
    configFree(unread);

    // An empty fallback override must remain, as must a global config.
    for (int type : {0, CONFIG_GAME}) {
        const std::string path = dir + (type == 0 ? "override.cfg" : "global.cfg");
        config_set_t *cfg = configAlloc(type, NULL, path.c_str());
        CHECK(configSetInt(cfg, CONFIG_ITEM_COMPAT, 1));
        CHECK(configWrite(cfg));
        CHECK(configRemoveKey(cfg, CONFIG_ITEM_COMPAT));
        CHECK(configWrite(cfg) && slurp(path).empty());
        configFree(cfg);
    }

    // ---- legacy IPCONFIG.DAT: all-or-nothing import ----------------------------------------------------
    {
        const std::string ipPath = dir + "IPCONFIG.DAT";
        snprintf(legacyNetConfigPath, sizeof(legacyNetConfigPath), "%s", ipPath.c_str());
        const unsigned char liveIp[4] = {192, 168, 0, 10};
        memcpy(ps2_ip, liveIp, 4);
        const char *bad[] = {"192.168.1.20 255.255.255.0", "192.168.1.20 255.255.255.0 192.168.1.300", "garbage"};
        for (const char *text : bad) {
            FILE *f = fopen(ipPath.c_str(), "wb");
            fputs(text, f);
            fclose(f);
            CHECK(configReadLegacyIP() == 0);
            CHECK(memcmp(ps2_ip, liveIp, 4) == 0); // live address untouched by a short or out-of-range file
        }
        FILE *f = fopen(ipPath.c_str(), "wb");
        fputs("192.168.1.20 255.255.255.0 192.168.1.1\r\n", f);
        fclose(f);
        CHECK(configReadLegacyIP() == 1);
        CHECK(ps2_ip[3] == 20 && ps2_netmask[0] == 255 && ps2_gateway[3] == 1);
        CHECK(str(&configFiles[CONFIG_INDEX_NETWORK], CONFIG_NET_PS2_DNS) == "192.168.1.1");
        unlink(ipPath.c_str());
    }

    // ---- failure modes ---------------------------------------------------------------------------------
    // Execute the real buffered reader and CFG parser with a read fault after one complete line.
    // A failed refill is not a successful EOF, and the incomplete line must not become a setting.
    {
        const char data[] = "Title=Complete\nDescription=truncated";
        file_buffer_t *buffer = openFileBufferBuffer(0, data, sizeof(data) - 1);
        CHECK(buffer != NULL);
        int fd = open((dir + "partial.cfg").c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
        CHECK(fd >= 0);
        CHECK(close(fd) == 0);
        buffer->fd = fd; // deterministic EBADF when the real reader refills
        config_set_t *partial = configAlloc(0, NULL, (dir + "partial.cfg").c_str());
        CHECK(configReadFileBuffer(buffer, partial) == 0);
        CHECK(buffer->readError && !partial->readMissing());
        CHECK(str(partial, "Title") == "Complete");
        CHECK(str(partial, "Description") == "<none>");
        closeFileBuffer(buffer);
        configFree(partial);

        // A normal final line without a newline still parses successfully.
        config_set_t *complete = configAlloc(0, NULL, (dir + "partial.cfg").c_str());
        CHECK(configReadBuffer(complete, data, sizeof(data) - 1) == 1);
        CHECK(str(complete, "Description") == "truncated");
        configFree(complete);
    }
    config_set_t *e = configAlloc(CONFIG_GAME, NULL, (char *)(dir + "no/such/dir/e.cfg").c_str());
    CHECK(configRead(e) == 0); // unreadable file: reports failure, no crash

    // NULL dereference defense-in-depth (upstream issue #961 / parity audit)
    CHECK(configRead(NULL) == 0);
    CHECK(configReadBuffer(NULL, "compat=1\n", 9) == 0);
    CHECK(configReadBuffer(e, NULL, 9) == 0);
    CHECK(configReadBuffer(e, "compat=1\n", 0) == 0);
    CHECK(configWrite(NULL) == 0);
    CHECK(configSetStr(NULL, "key", "val") == 0);
    const char *strVal = NULL;
    CHECK(configGetStr(NULL, "key", &strVal) == 0);
    char bufVal[16];
    CHECK(configGetStrCopy(NULL, "key", bufVal, sizeof(bufVal)) == 0);
    int intVal = 0;
    CHECK(configSetInt(NULL, "key", 42) == 0);
    CHECK(configGetInt(NULL, "key", &intVal) == 0);
    unsigned char colorVal[3] = {0};
    CHECK(configSetColor(NULL, "key", colorVal) == 0);
    CHECK(configGetColor(NULL, "key", colorVal) == 0);
    CHECK(configRemoveKey(NULL, "key") == 0);
    configMerge(NULL, e);
    configMerge(e, NULL);
    configClear(NULL);
    configFree(NULL);

    for (config_set_t *s : {a, a2, b, b2, c, cl, dst, e})
        configFree(s);
    std::string rm = "rm -rf " + std::string(dirbuf);
    (void)!system(rm.c_str());
    TEST_DONE("config");
}
