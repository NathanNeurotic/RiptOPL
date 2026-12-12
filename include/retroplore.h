#ifndef RETROPLORE_H
#define RETROPLORE_H

#include "include/config.h"

int retroploreGameCore(config_set_t *config);
bool retroploreGameSource(int mode);
void retroploreLaunch(config_set_t *config, int profile, const char *prefix, int sourceMode,
                      const char *backend, const char *image, bool split, const char *startup,
                      const char *const *deviceArgs = nullptr, bool mini = false);

#endif
