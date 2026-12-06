#ifndef NSWIV_TEXT_H
#define NSWIV_TEXT_H

#include <pixman-1/pixman.h>
#include <stdbool.h>
#include <stdint.h>

bool text_init(const char *family, int pixel_size);
void text_resize(int pixel_size);
void text_cleanup(void);
int text_height(void);
int text_ascent(void);
int text_width(const char *s);
void text_draw(pixman_image_t *dst, int x, int y, const char *s, uint32_t color);

#endif
