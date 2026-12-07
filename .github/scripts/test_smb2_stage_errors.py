"""SMB2/3 browse failures name their stage, as SMBv1's do.

smb2man connects at OPENSHARE (and for the share list), so before this every failure there - no
TCP connection, no dialect in common, a refused logon, a missing share - came back as one logon code
and the menu showed "Cannot open SMB share" (303) or "Cannot list SMB shares" (304) for all of them.
smb2man_connect() now records the stage and both callers return it; ethsupport.cpp maps it to the
menu's own error. tests/smb2-live/stages.c checks the driver's codes against a real Samba server.
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
SMB2MAN = (ROOT / "modules/network/smb2man/smb2man.c").read_text()
ETH = (ROOT / "src/sources/ethsupport.cpp").read_text()
IOS = (ROOT / "include/iosupport.h").read_text()
BASE = (ROOT / "lng/tmpl/_base.yml").read_text()

# The driver: every stage sets connect_error; both callers return it, never a fixed logon code.
for code in ("SMB_DEVCTL_LOGON_ERR_CONN", "SMB_DEVCTL_LOGON_ERR_PROT", "SMB_DEVCTL_LOGON_ERR_LOGON"):
    assert f"connect_error = -{code};" in SMB2MAN, code
assert "connect_error = -ENOENT;" in SMB2MAN
assert SMB2MAN.count("return connect_error;") == 2, "smb2man_open_share and smb2man_share_list"

# The menu: the three stage codes map to their own errors, only for the SMB2 driver.
m = re.search(r"static int smbStageError\(int rv, int fallback\)\n\{(.*?)\n\}", ETH, re.S)
assert m, "smbStageError"
body = m.group(1)
assert "ethGetLoadedSmbDialect() != SMB_DIALECT_V2" in body
for code, err in (("CONN", "ERROR_ETH_SMB_CONN"), ("LOGON", "ERROR_ETH_SMB_LOGON"), ("PROT", "ERROR_ETH_SMB_DIALECT")):
    assert re.search(rf"case -SMB_DEVCTL_LOGON_ERR_{code}:\s*return {err};", body), code
assert "gNetworkStartup = smbStageError(shareResult, ERROR_ETH_SMB_OPENSHARE);" in ETH
# The share list shows the stage, then stays a share-list error so the next refresh lists again.
assert re.search(r"gNetworkStartup = smbStageError\(count, ERROR_ETH_SMB_LISTSHARES\);\s*"
                 r"gEthSupport\.displayErrorStatus\(\);\s*gNetworkStartup = ERROR_ETH_SMB_LISTSHARES;", ETH)
assert re.search(r"case ERROR_ETH_SMB_DIALECT:\s*host::app\(\)\.setError\(_STR_NETWORK_SMB_NO_DIALECT", ETH)

# 306: after LISTGAMES (305), before the hardware codes at 310.
assert re.search(r"ERROR_ETH_SMB_LISTGAMES,\n\s*ERROR_ETH_SMB_DIALECT,", IOS)
# The new label is appended at the end of _base.yml (older .lng files stay in step).
assert BASE.rstrip().splitlines()[-2].strip() == "label: NETWORK_SMB_NO_DIALECT"

print("ok: SMB2/3 browse failures name their stage")
