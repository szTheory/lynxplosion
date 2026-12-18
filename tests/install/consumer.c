/* An independent consumer of the installed package. It includes only the
   public header and standard C headers: everything it uses must come through
   the exported target and the package config file. */
#include "lynxplosion.h"

#include <stdint.h>
#include <stdlib.h>

int main(void)
{
    const size_t size = lynx_machine_size();
    const size_t align = lynx_machine_align();
    unsigned char *raw;
    uintptr_t base;
    unsigned char *aligned;
    lynx_machine *machine = NULL;
    lynx_config config;

    if (size == 0u || align == 0u) {
        return 1;
    }
    raw = malloc(size + align - 1u);
    if (raw == NULL) {
        return 1;
    }
    base = (uintptr_t)raw;
    aligned = (unsigned char *)((base + align - 1u) / align * align);

    lynx_config_default(&config);
    if (lynx_machine_init(aligned, size, &config, &machine) != LYNX_OK) {
        free(raw);
        return 1;
    }
    if (machine == NULL) {
        free(raw);
        return 1;
    }

    lynx_machine_deinit(machine);
    free(raw);
    return 0;
}
