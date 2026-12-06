#ifndef NSWIV_IMAGE_H
#define NSWIV_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum image_error_code {
	IMAGE_OK = 0,
	IMAGE_ERR_OPEN,
	IMAGE_ERR_READ,
	IMAGE_ERR_DECODE,
	IMAGE_ERR_ALLOC
};

enum image_transform {
	IMAGE_ROT_CW,
	IMAGE_ROT_CCW,
	IMAGE_ROT_180,
	IMAGE_FLIP_H,
	IMAGE_FLIP_V
};

struct image {
	int width, height;
	int base_w, base_h;
	int nframes;
	int *delays;
	uint8_t *pixels;
	bool has_alpha;
	void *nsvg;
};

enum image_error_code load_image(const char *path, struct image *out, char *err,
                                 size_t err_len);
void free_image(struct image *image);
void image_transform(struct image *image, enum image_transform t);
bool image_rasterize(struct image *image, int max_dim);

static inline uint8_t *
image_frame(const struct image *image, int frame)
{
	return image->pixels + (size_t)frame * (size_t)image->width *
	       (size_t)image->height * 4;
}

#endif
