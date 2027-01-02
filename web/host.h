#pragma once

#include "jz.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What examples/externals.jz needs from its host, and the package raylib */
bool
jazz_register_host(jz_vm* vm);

/* Only the package */
bool
jazz_register_raylib(jz_vm* vm);

#ifdef __cplusplus
}
#endif
