#include <tamtypes.h>
#include <ps2lib_err.h>
#include <kernel.h>
#include <sifrpc.h>

#include "cd_igr_rpc.h"

// How long a write of the disc module may still take: a sleeping drive has to start up first. A read that never ends must
// not keep the reset away.
#define SHUTDOWN_TICKS (10 * 294912000u) // 10 s of the EE's count register

static u32 ticks(void)
{
    u32 now;

    asm volatile("mfc0 %0, $9"
                 : "=r"(now));
    return now;
}

// Wait for the I/O processor's answer. Returns 0 when the time is up.
static int answered(SifRpcClientData_t *cd, u32 start)
{
    do {
        if (ticks() - start >= SHUTDOWN_TICKS)
            return 0;
        nopdelay();
    } while (SifCheckStatRpc(cd));
    return 1;
}

int oplIGRShutdown(int poff)
{
    // Not on the stack: an answer may come after the time is up. poffData fills its cache line.
    static SifRpcClientData_t _igr_cd __attribute__((aligned(64)));
    static s32 poffData[16] __attribute__((aligned(64)));
    u32 start = ticks();

    do {
        if (SifBindRpc(&_igr_cd, 0x80000598, SIF_RPC_M_NOWAIT) < 0 || !answered(&_igr_cd, start))
            return -E_SIF_RPC_BIND;
    } while (!_igr_cd.server);

    *(s32 *)UNCACHED_SEG(poffData) = poff;
    if (SifCallRpc(&_igr_cd, 1, SIF_RPC_M_NOWAIT | SIF_RPC_M_NOWBDC, poffData, sizeof(poffData[0]), NULL, 0, NULL, NULL) < 0 || !answered(&_igr_cd, start))
        return -E_SIF_RPC_CALL;

    return 0;
}
