#pragma once
#include "bridge_cfg.h"
void bridge_hw_start(const br_cfg_t *cfg);
void bridge_hw_apply(const br_cfg_t *cfg);   /* thread-safe; applied by the bridge task */
