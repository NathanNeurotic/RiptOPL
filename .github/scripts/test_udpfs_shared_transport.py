"""Guard against accidental divergence of the UDPFS transport builds (filesystem, block device, in-game FHI)."""
from pathlib import Path
import yaml
ROOT = Path(__file__).resolve().parents[2]
root = ROOT / "modules" / "network"
targets = {target["name"]: target for target in yaml.safe_load((ROOT / "ps2.yaml").read_text())["targets"]}

for variant in ("udpfs_ioman", "udpfs_bd", "udpfs_fhi"):
    target = targets[variant]
    assert f"FEATURE_{variant.upper()}" in target["defines"]
    assert "UDPRDMA_MAX_SOCKETS=1" in target["defines"]
    assert f"modules/network/{variant}/src" in target["include_dirs"]
    for name in ("udpfs_core.c", "udprdma.c"):
        local = root / variant / "src" / name
        contents = local.read_text()
        expected = f'#include "../../udpfs_shared/src/{name}"'
        assert expected in contents, (variant, name)
        assert contents.count("#include ") == 1, (variant, name)
        target = (local.parent / "../../udpfs_shared/src" / name).resolve()
        assert target == (root / "udpfs_shared" / "src" / name).resolve()
        assert target.is_file()
        assert f"modules/network/{variant}/src/{name}" in targets[variant]["sources"]

    # Local headers are intentionally retained for variant-specific compilation.
    for header in ("udpfs_core.h", "udprdma.h", "udprdma_seq.h",
                   "udpfs_packet.h", "udprdma_packet.h"):
        this = (root / variant / "src" / header).read_bytes()
        other = (root / ("udpfs_ioman" if variant == "udpfs_bd" else "udpfs_bd")
                 / "src" / header).read_bytes()
        assert this == other, (variant, header)

shared = root / "udpfs_shared" / "src"
core = (shared / "udpfs_core.c").read_text()
transport = (shared / "udprdma.c").read_text()
assert "int udprdma_send(" in transport
assert "int udprdma_send_ll(" in transport
# Both send paths wait through the one ACK helper; it is the only ACK-coverage decision.
assert transport.count("if (udprdma_ack_covers(") == 1
assert transport.count("covered = _wait_ack(socket, sent_seq_nr);") == 2
# A (re)discover restarts the session's sequence state.
assert transport.count("_reset_session(socket);") == 1
assert "udpfs_core_init(" in core
print("PASS: filesystem, block and in-game FHI UDPFS builds use identical canonical transport sources")
