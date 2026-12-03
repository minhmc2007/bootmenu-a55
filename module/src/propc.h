#ifndef PROPC_H
#define PROPC_H

#include <stddef.h>

typedef struct prop_area prop_area;

prop_area *pa_open(const char *path);
prop_area *pa_create(const char *path, size_t size);
const char *pa_get(prop_area *pa, const char *name, char *out, size_t n);
int pa_put(prop_area *pa, const char *name, const char *value);
void pa_sync(prop_area *pa);
void pa_close(prop_area *pa);

#endif
