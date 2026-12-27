#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool usb_find(int index, char *path, size_t n, int *kind);
int usb_open(const char *path, char *err, size_t err_n);
bool usb_put(int fd, const uint8_t *p, size_t n);
