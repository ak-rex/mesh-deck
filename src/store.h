#pragma once

#include <stdbool.h>
#include "mesh.h"

void store_path(const char *path);
bool store_load(mesh_t *m, const char *file);
bool store_save(const mesh_t *m, const char *file);
