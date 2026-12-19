/* SPDX-License-Identifier: Apache-2.0 */
#ifndef LYNXPLOSION_LIBRETRO_IDENTITY_H
#define LYNXPLOSION_LIBRETRO_IDENTITY_H

#include "lynxplosion.h"

/* Default visibility for the one project-owned accessor the adapter exports
   from a translation unit built with C_VISIBILITY_PRESET hidden. */
#if defined(_WIN32)
#define LYNXPLOSION_LIBRETRO_API __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#define LYNXPLOSION_LIBRETRO_API __attribute__((visibility("default")))
#else
#define LYNXPLOSION_LIBRETRO_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Report the loaded-content identity through the libretro adapter. Libretro
   has no content-identity API, so this project-owned accessor is the
   programmatic contract beside the load log line.

   Returns true and fills *out when a machine is loaded and the core accepts
   the inspect call; returns false for a NULL out, before any load, or after
   unload. The fields are exactly lynx_identity from include/lynxplosion.h.
   The content extension is NOT part of lynx_identity: it is reported by the
   load log line and by retro_get_system_info().valid_extensions. */
LYNXPLOSION_LIBRETRO_API bool lynxplosion_libretro_identity(lynx_identity *out);

#ifdef __cplusplus
}
#endif

#endif /* LYNXPLOSION_LIBRETRO_IDENTITY_H */
