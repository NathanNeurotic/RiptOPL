#include <stdio.h>

#include "include/dia.h"
#include "include/gui.h"
#include "include/lang.h"
#include "include/ranet.h"
#include "include/rapatch.h"
#include "include/supportbase.h"
#include "modules/network/common/ra_watch.h"

namespace
{
struct
{
    char root[256], startup[16], image[256], hash[RA_HASH_LEN + 1];
    unsigned int sector, current;
    RaPatchRequest request;
    RaPatchKind kinds[RA_PATCH_KINDS];
    int count;
} menu;

static void lookupGamePatches()
{
    menu.current = 0;
    menu.count = -3;
    if (raPatchHash(menu.image, menu.sector, menu.startup, menu.hash, &menu.request.checksum) == 0) {
        menu.current = raPatchSavedKinds(menu.root, menu.startup, menu.hash);
        menu.count = gRanet.patchKinds(menu.startup, menu.request.checksum, &menu.request.host, menu.kinds);
    }
}

static void applyGamePatches()
{
    const bool enable = menu.request.kinds != 0;
    const bool ok = enable ? gRanet.askPc(menu.hash, menu.startup, menu.root, NULL, 0, NULL, 0, &menu.request) == 0 :
                             raPatchRemove(menu.root, menu.startup);
    guiShowRANotice(_l(ok ? (enable ? _STR_RA_PATCH_SAVED : _STR_RA_PATCH_REMOVED) : _STR_RA_PATCH_SAVE_FAILED), NULL);
}

static bool queueGamePatchAction(void (*action)())
{
    if (sbQueueRAAction(action))
        return true;
    guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
    return false;
}

static void appendPatchItem(UIItem *&item, UIItemType type, int id = 0)
{
    *item = {};
    item->type = type;
    item->id = id;
    item->visible = item->enabled = 1;
    item->hintId = -1;
    item++;
}
} // namespace

void raPatchMenu(const char *root, const char *startup, const char *image, unsigned int startSector)
{
    if (sbHashGameBusy()) {
        guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
        return;
    }
    snprintf(menu.root, sizeof(menu.root), "%s", root);
    snprintf(menu.startup, sizeof(menu.startup), "%s", startup);
    snprintf(menu.image, sizeof(menu.image), "%s", image ? image : "");
    menu.sector = startSector;
    if (!queueGamePatchAction(lookupGamePatches))
        return;
    while (sbHashGameBusy()) {
        if (guiRenderProbeFrame())
            return;
    }
    if (menu.count <= 0) {
        if (menu.current && guiMsgBox(_l(_STR_RA_PATCH_REMOVE), 1, NULL)) {
            menu.request.kinds = 0;
            queueGamePatchAction(applyGamePatches);
        } else if (!menu.current)
            guiShowRANotice(_l(menu.count == 0                 ? _STR_RA_PATCH_NONE :
                               menu.count == RA_PATCH_HARDCORE ? _STR_RA_PATCH_HARDCORE :
                                                                 _STR_RA_PATCH_LOOKUP_FAILED),
                            NULL);
        return;
    }

    // Two columns leave room for the protocol's full list even on a 4:3 display.
    UIItem dialog[4 * RA_PATCH_KINDS + 6], *item = dialog;
    appendPatchItem(item, UI_LABEL);
    item[-1].label.stringId = _STR_RA_PATCHES;
    appendPatchItem(item, UI_SPLITTER);
    for (int i = 0; i < menu.count; i++) {
        appendPatchItem(item, UI_LABEL);
        item[-1].fixedWidth = 204;
        item[-1].label = {menu.kinds[i].name, -1};
        appendPatchItem(item, UI_BOOL, 100 + i);
        item[-1].intvalue.current = (menu.current >> menu.kinds[i].bit) & 1;
        if (i % 2 == 1 || i + 1 == menu.count)
            appendPatchItem(item, UI_BREAK);
    }
    appendPatchItem(item, UI_SPLITTER);
    appendPatchItem(item, UI_OK);
    item[-1].label.stringId = _STR_OK;
    appendPatchItem(item, UI_BREAK);
    appendPatchItem(item, UI_TERMINATOR);
    if (diaExecuteDialog(dialog, -1, 1, NULL) != UIID_BTN_OK)
        return;
    menu.request.kinds = 0;
    for (int i = 0; i < menu.count; i++) {
        int enabled = 0;
        diaGetInt(dialog, 100 + i, &enabled);
        if (enabled)
            menu.request.kinds |= 1u << menu.kinds[i].bit;
    }
    if (menu.request.kinds != menu.current)
        queueGamePatchAction(applyGamePatches);
}
