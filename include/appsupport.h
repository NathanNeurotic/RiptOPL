#ifndef __APP_SUPPORT_H
#define __APP_SUPPORT_H

#include "include/iosupport.h"

constexpr int APP_MODE_UPDATE_DELAY = 240;

constexpr int APP_TITLE_MAX = 128;
constexpr int APP_PATH_MAX = 128;
constexpr int APP_BOOT_MAX = 64;
constexpr int APP_STARTUP_MAX = 255;
constexpr int APP_ARGV1_MAX = 128;
constexpr int APP_ART_DEVICE_MAX = 32;

#define APP_CONFIG_TITLE "title"
#define APP_CONFIG_BOOT  "boot"
#define APP_CONFIG_ARGV1 "argv1"

#define APP_TITLE_CONFIG_FILE "title.cfg"

typedef struct
{
    char title[APP_TITLE_MAX + 1];
    char path[APP_PATH_MAX + 1];
    char boot[APP_BOOT_MAX + 1];
    char startup[APP_STARTUP_MAX + 1];
    char artDevice[APP_ART_DEVICE_MAX];
    char artLookup[APP_BOOT_MAX + 1];
    int artMode;
    char argv1[APP_ARGV1_MAX + 1];
    u8 legacy;
} app_info_t;

item_list_t *appGetObject(int initOnly);
int appIsReadOnly(item_list_t *itemList, int id); // 1 if the app is on a read-only server (no Rename or Delete)
// *chosen (when given) is set to 1 when Apps Art Source names a device that is not Off, else 0.
int appGetArtMode(const char *startup, int *chosen = NULL);
void appLaunchElfPath(const char *path);        // the File Manager's Run; returns only when nothing started
int appTitleIsSecondaryDisc(const char *title); // 1 if title denotes Disc 2 or higher

#endif
