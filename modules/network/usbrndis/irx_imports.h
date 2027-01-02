#ifndef IOP_USBRNDIS_IRX_IMPORTS_H
#define IOP_USBRNDIS_IRX_IMPORTS_H

#include <irx.h>
#include <intrman.h>
#include <loadcore.h>
#ifdef RNDIS_BACKEND_NETMAN
#include <netman.h>
#endif
#ifdef RNDIS_BACKEND_INGAME
#include "smstcpip.h"
#endif
#ifdef DEBUG
#include <stdio.h>
#endif
#include <sysclib.h>
#include <thbase.h>
#include <thevent.h>
#ifndef RNDIS_USE_TX_THREAD
#include <thsemap.h>
#endif
#include <usbd.h>

#endif
