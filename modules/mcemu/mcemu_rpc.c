/*
  Copyright 2006-2008, Romz
  Copyright 2010, Polo
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.
*/

#include "mcemu.h"

/* PS2 Memory Card cluster size */
/* do NOT change this value unless you are absolutely sure what you are doing */
#define MC2_CLUSTER_SIZE 0x400

/* One allocation, in the same order as the libmc buffers. */
typedef struct
{
    char data[MC2_CLUSTER_SIZE];
    int rpc[LIBMC_RPC_BUFFER_SIZE / sizeof(int)];
    SifRpcClientData_t client;
} FastIO;

static FastIO *fast;

/* Replacement for MCMAN's library function #62 */
int hookMcman62()
{
    FastIO *buf = fast;
    if (!buf) {
        buf = _SysAlloc((sizeof(FastIO) + 0xff) & ~0xff);
        if (!buf)
            return 0;
    }

    if (SifBindRpc(&buf->client, LIBMC_RPCNO, 0) < 0 || !buf->client.server) {
        if (!fast)
            _SysFree(buf);
        return 0;
    }

    fast = buf;
    return 1;
}

/* A failed notification can leave the previous DMA reading the shared buffer. */
static int pendingDma;

static int fastBufferReady(void)
{
    if (pendingDma && sceSifDmaStat(pendingDma) >= 0)
        return 0;
    pendingDma = 0;
    return fast && fast->client.server;
}

/* Reads file to EE memory for sceMcReadFast() support */
int hookMcman63(int fd, u32 eeaddr, int nbyte)
{
    int oldstate, id;
    SifDmaTransfer_t sdd;

    if (!pMcRead || !fastBufferReady())
        return -1;

    while (nbyte > 0) {
        int size = nbyte > MC2_CLUSTER_SIZE ? MC2_CLUSTER_SIZE : nbyte;
        int rval = pMcRead(fd, fast->data, size);
        if (rval != size)
            return rval < 0 ? rval : -1;

        /* libmc consumes each chunk from the same EE buffer. */
        sdd.src = fast->data;
        sdd.dest = (void *)eeaddr;
        sdd.size = size;
        sdd.attr = 0;

        fast->rpc[3] = size; // libmc byte count at offset 0x0c

        /* sending data to EE */
        CpuSuspendIntr(&oldstate);
        id = sceSifSetDma(&sdd, 1);
        CpuResumeIntr(oldstate);
        if (!id)
            return -1;
        if (sceSifCallRpc(&fast->client, 2, 0, fast->rpc, sizeof(fast->rpc), fast->rpc, sizeof(fast->rpc), NULL, NULL) < 0) {
            pendingDma = id;
            return -1;
        }
        nbyte -= size;
    }

    return 0;
}

/* Write file from EE memory for sceMcWriteFast() support */
int hookMcman68(int fd, u32 eeaddr, int nbyte)
{
    SifRpcReceiveData_t od;

    if (!pMcWrite || !fastBufferReady())
        return -1;

    while (nbyte > 0) {
        /* Fetch from a 64-byte boundary. Only the first chunk can have a prefix. */
        int offset = eeaddr & 0x3f;
        int size = MC2_CLUSTER_SIZE - offset;
        int rval;
        if (size > nbyte)
            size = nbyte;
        if (SifRpcGetOtherData(&od, (void *)(eeaddr - offset), fast->data, offset + size, 0) < 0)
            return -1;
        rval = pMcWrite(fd, fast->data + offset, size);
        if (rval != size)
            return rval < 0 ? rval : -1;
        nbyte -= size;
        eeaddr += size;
    }

    return 0;
}
