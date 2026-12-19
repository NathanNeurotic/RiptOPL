/* Host stub for the block device API udpfs_bd.c registers with (see test_udpfs_bd_server.c). */
#ifndef BDM_H
#define BDM_H

#include <stdint.h>

struct block_device
{
    void *priv;
    char *name;
    unsigned int devNr;
    unsigned int parNr;
    unsigned char parId;
    unsigned int sectorSize;
    uint64_t sectorOffset;
    uint64_t sectorCount;
    int (*read)(struct block_device *bd, uint64_t sector, void *buffer, uint16_t count);
    int (*write)(struct block_device *bd, uint64_t sector, const void *buffer, uint16_t count);
    void (*flush)(struct block_device *bd);
    int (*stop)(struct block_device *bd);
    char *path;
};

void bdm_connect_bd(struct block_device *bd);
void bdm_disconnect_bd(struct block_device *bd);

#endif
