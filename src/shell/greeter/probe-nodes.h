/* Run the driver's potentially blocking callback outside of the process that
 * enforces the deadline. Return nonzero once any node actually draws.
 * SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>

int probe_nodes(char *const nodes[], size_t count, int (*check)(const char *),
                unsigned budget_ms, unsigned stagger_ms);
