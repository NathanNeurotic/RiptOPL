#include <tamtypes.h>
#include <ps2lib_err.h>
#include <kernel.h>
#include <sifrpc.h>

#include "cd_igr_rpc.h"

// How long a write of the disc module may still take: a sleeping drive has to start up first. A read that never ends must
// not keep the reset away.
#define SHUTDOWN_TICKS (10 * 294912000u) // 10 s of the EE's count register

int oplIGRShutdown(int poff)
{
    // Not on the stack: the answer may come after the time is up.
    static SifRpcClientData_t _igr_cd __attribute__((aligned(64)));
    static s32 poffData[16] __attribute__((aligned(64)));
    u32 start, now;
    int r;

    _igr_cd.server = NULL;
    while ((r = SifBindRpc(&_igr_cd, 0x80000598, 0)) >= 0 && (!_igr_cd.server))
        nopdelay();

    if (r < 0)
        return -E_SIF_RPC_BIND;

    *(s32 *)UNCACHED_SEG(poffData) = poff;
    if (SifCallRpc(&_igr_cd, 1, SIF_RPC_M_NOWAIT | SIF_RPC_M_NOWBDC, poffData, sizeof(poffData), NULL, 0, NULL, NULL) < 0)
        return -E_SIF_RPC_CALL;

    asm volatile("mfc0 %0, $9"
                 : "=r"(start));
    while (SifCheckStatRpc(&_igr_cd)) {
        asm volatile("mfc0 %0, $9"
                     : "=r"(now));
        if (now - start >= SHUTDOWN_TICKS)
            return -E_SIF_RPC_CALL;
        nopdelay();
    }

    return 0;
}
