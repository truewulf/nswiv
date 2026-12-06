#include "vendor/image.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wsign-compare"
#define NANOSVG_IMPLEMENTATION
#include "vendor/nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "vendor/nanosvgrast.h"
#pragma GCC diagnostic pop

#define RASTER_MAX 8192

static void set_error(char *err, size_t err_len, const char *msg)
{
	if (!err || err_len == 0)
		return;
	snprintf(err, err_len, "%s", msg);
}

static inline uint16_t read_u16(const uint8_t *p, bool le)
{
	return le ? (uint16_t)(p[0] | (p[1] << 8))
	          : (uint16_t)((p[0] << 8) | p[1]);
}

static inline uint32_t read_u32(const uint8_t *p, bool le)
{
	return le ? (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	            ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24)
	          : ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	            ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int tiff_orientation(const uint8_t *t, size_t n)
{
	bool le;
	uint32_t ifd;
	uint16_t count;

	if (n < 8)
		return 1;
	if (t[0] == 'I' && t[1] == 'I')
		le = true;
	else if (t[0] == 'M' && t[1] == 'M')
		le = false;
	else
		return 1;
	if (read_u16(t + 2, le) != 42)
		return 1;
	ifd = read_u32(t + 4, le);
	if ((size_t)ifd + 2 > n)
		return 1;
	count = read_u16(t + ifd, le);
	for (uint16_t k = 0; k < count; k++) {
		size_t e = (size_t)ifd + 2 + (size_t)k * 12;
		uint16_t val;
		if (e + 12 > n)
			break;
		if (read_u16(t + e, le) != 0x0112)
			continue;
		val = read_u16(t + e + 8, le);
		return (val >= 1 && val <= 8) ? (int)val : 1;
	}
	return 1;
}

static int jpeg_exif_orientation(const uint8_t *d, size_t n)
{
	size_t i;

	if (n < 4 || d[0] != 0xFF || d[1] != 0xD8)
		return 1;
	i = 2;
	while (i + 4 <= n) {
		uint8_t marker;
		uint16_t seglen;

		if (d[i] != 0xFF)
			return 1;
		marker = d[i + 1];
		if (marker == 0xFF) {
			i++;
			continue;
		}
		if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
			i += 2;
			continue;
		}
		if (marker == 0xD9 || marker == 0xDA)
			return 1;
		seglen = read_u16(d + i + 2, false);
		if (seglen < 2 || i + 2 + seglen > n)
			return 1;
		if (marker == 0xE1 && seglen >= 16 &&
		    memcmp(d + i + 4, "Exif\0\0", 6) == 0)
			return tiff_orientation(d + i + 10, (size_t)seglen - 8);
		i += 2 + seglen;
	}
	return 1;
}

static void transform_frame(uint8_t *dst, const uint8_t *src,
                            int w, int h, enum image_transform t)
{
	int dw = w, dh = h;

	if (t == IMAGE_ROT_CW || t == IMAGE_ROT_CCW) {
		dw = h;
		dh = w;
	}
	for (int y = 0; y < dh; y++) {
		for (int x = 0; x < dw; x++) {
			int sx, sy;
			switch (t) {
			case IMAGE_ROT_CW:
				sx = y;
				sy = h - 1 - x;
				break;
			case IMAGE_ROT_CCW:
				sx = w - 1 - y;
				sy = x;
				break;
			case IMAGE_ROT_180:
				sx = w - 1 - x;
				sy = h - 1 - y;
				break;
			case IMAGE_FLIP_H:
				sx = w - 1 - x;
				sy = y;
				break;
			default:
				sx = x;
				sy = h - 1 - y;
				break;
			}
			memcpy(dst + ((size_t)y * dw + x) * 4,
			       src + ((size_t)sy * w + sx) * 4, 4);
		}
	}
}

void image_transform(struct image *image, enum image_transform t)
{
	size_t frame_size;
	uint8_t *out;

	if (!image || !image->pixels)
		return;
	frame_size = (size_t)image->width * (size_t)image->height * 4;
	out = malloc(frame_size * (size_t)image->nframes);
	if (!out)
		return;
	for (int f = 0; f < image->nframes; f++)
		transform_frame(out + frame_size * f, image->pixels + frame_size * f,
		                image->width, image->height, t);
	free(image->pixels);
	image->pixels = out;
	if (t == IMAGE_ROT_CW || t == IMAGE_ROT_CCW) {
		int tmp = image->width;
		image->width = image->height;
		image->height = tmp;
		tmp = image->base_w;
		image->base_w = image->base_h;
		image->base_h = tmp;
	}
}

static void store_pixel(uint8_t *dst, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	dst[0] = a;
	dst[1] = r;
	dst[2] = g;
	dst[3] = b;
#else
	dst[0] = b;
	dst[1] = g;
	dst[2] = r;
	dst[3] = a;
#endif
}

static void convert_pixels(struct image *img, const uint8_t *rgba)
{
	size_t count = (size_t)img->width * (size_t)img->height * (size_t)img->nframes;

	for (size_t i = 0; i < count; i++) {
		const uint8_t *s = rgba + i * 4;
		uint8_t *d = img->pixels + i * 4;

		if (s[3] != 0xFF)
			img->has_alpha = true;
		store_pixel(d, s[0], s[1], s[2], s[3]);
	}
}

static uint8_t *slurp(const char *path, size_t *out_len, char *err, size_t err_len)
{
	FILE *f;
	uint8_t *buf = NULL, *tmp;
	size_t len = 0, cap = 0;

	f = fopen(path, "rb");
	if (!f) {
		set_error(err, err_len, "cannot open file");
		return NULL;
	}
	for (;;) {
		size_t n;
		if (len == cap) {
			cap = cap ? cap * 2 : 65536;
			tmp = realloc(buf, cap);
			if (!tmp) {
				free(buf);
				fclose(f);
				set_error(err, err_len, "out of memory");
				return NULL;
			}
			buf = tmp;
		}
		n = fread(buf + len, 1, cap - len, f);
		len += n;
		if (n == 0)
			break;
	}
	fclose(f);
	if (len == 0) {
		free(buf);
		set_error(err, err_len, "empty file");
		return NULL;
	}
	if (len == cap) {
		tmp = realloc(buf, cap + 1);
		if (!tmp) {
			free(buf);
			set_error(err, err_len, "out of memory");
			return NULL;
		}
		buf = tmp;
	}
	buf[len] = '\0';
	*out_len = len;
	return buf;
}

static bool looks_like_svg(const uint8_t *data, size_t len, const char *path)
{
	const char *ext = strrchr(path, '.');
	size_t i, n;

	if (ext && strcasecmp(ext, ".svg") == 0)
		return true;
	i = 0;
	if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
		i = 3;
	while (i < len && (data[i] == ' ' || data[i] == '\t' ||
	                   data[i] == '\n' || data[i] == '\r'))
		i++;
	if (i >= len || data[i] != '<')
		return false;
	n = len - i < 512 ? len - i : 512;
	for (size_t k = 0; k + 4 <= n; k++)
		if (memcmp(data + i + k, "<svg", 4) == 0)
			return true;
	return false;
}

static enum image_error_code load_svg(const uint8_t *data, size_t len,
                                      struct image *out, char *err,
                                      size_t err_len)
{
	char *copy;
	struct NSVGimage *svg;

	copy = malloc(len + 1);
	if (!copy) {
		set_error(err, err_len, "out of memory");
		return IMAGE_ERR_ALLOC;
	}
	memcpy(copy, data, len);
	copy[len] = '\0';
	svg = nsvgParse(copy, "px", 96.0f);
	free(copy);
	if (!svg || svg->width < 1 || svg->height < 1) {
		nsvgDelete(svg);
		set_error(err, err_len, "failed to parse svg");
		return IMAGE_ERR_DECODE;
	}

	out->nsvg = svg;
	out->base_w = (int)(svg->width + 0.5f);
	out->base_h = (int)(svg->height + 0.5f);
	if (out->base_w < 1)
		out->base_w = 1;
	if (out->base_h < 1)
		out->base_h = 1;
	out->nframes = 1;
	out->has_alpha = true;

	if (!image_rasterize(out, 2048)) {
		nsvgDelete(svg);
		out->nsvg = NULL;
		set_error(err, err_len, "out of memory");
		return IMAGE_ERR_ALLOC;
	}
	return IMAGE_OK;
}

bool image_rasterize(struct image *image, int max_dim)
{
	struct NSVGimage *svg;
	NSVGrasterizer *rast;
	uint8_t *rgba;
	float scale, maxside;
	int w, h;

	if (!image || !image->nsvg)
		return false;
	svg = image->nsvg;

	if (max_dim > RASTER_MAX)
		max_dim = RASTER_MAX;
	maxside = svg->width > svg->height ? svg->width : svg->height;
	scale = (float)max_dim / maxside;
	if (scale < 0.05f)
		scale = 0.05f;
	w = (int)(svg->width * scale + 0.5f);
	h = (int)(svg->height * scale + 0.5f);
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (w > RASTER_MAX)
		w = RASTER_MAX;
	if (h > RASTER_MAX)
		h = RASTER_MAX;
	if (image->pixels && image->width >= w && image->height >= h)
		return true;

	rgba = malloc((size_t)w * (size_t)h * 4);
	rast = nsvgCreateRasterizer();
	if (!rgba || !rast) {
		free(rgba);
		nsvgDeleteRasterizer(rast);
		return false;
	}
	nsvgRasterize(rast, svg, 0, 0, scale, rgba, w, h, w * 4);
	nsvgDeleteRasterizer(rast);

	{
		struct image tmp = { 0 };
		tmp.width = w;
		tmp.height = h;
		tmp.nframes = 1;
		tmp.has_alpha = true;
		tmp.pixels = malloc((size_t)w * (size_t)h * 4);
		if (!tmp.pixels) {
			free(rgba);
			return false;
		}
		convert_pixels(&tmp, rgba);
		free(rgba);
		free(image->pixels);
		image->pixels = tmp.pixels;
		image->width = w;
		image->height = h;
	}
	return true;
}

enum image_error_code load_image(const char *path, struct image *out, char *err,
                                 size_t err_len)
{
	uint8_t *file;
	size_t file_len;
	uint8_t *rgba = NULL;
	int w = 0, h = 0, comp = 0, frames = 1;
	int *delays = NULL;
	bool is_gif;

	memset(out, 0, sizeof *out);

	file = slurp(path, &file_len, err, err_len);
	if (!file)
		return IMAGE_ERR_OPEN;

	if (looks_like_svg(file, file_len, path)) {
		enum image_error_code code = load_svg(file, file_len, out, err, err_len);
		free(file);
		return code;
	}

	is_gif = file_len >= 6 &&
	         (memcmp(file, "GIF87a", 6) == 0 || memcmp(file, "GIF89a", 6) == 0);

	if (is_gif) {
		if (file_len > INT_MAX) {
			free(file);
			set_error(err, err_len, "file too large");
			return IMAGE_ERR_READ;
		}
		rgba = stbi_load_gif_from_memory(file, (int)file_len, &delays,
		                                 &w, &h, &frames, &comp, 4);
	} else {
		if (file_len > INT_MAX) {
			free(file);
			set_error(err, err_len, "file too large");
			return IMAGE_ERR_READ;
		}
		rgba = stbi_load_from_memory(file, (int)file_len, &w, &h, &comp, 4);
	}
	if (!rgba) {
		const char *reason = stbi_failure_reason();
		free(file);
		set_error(err, err_len, reason ? reason : "failed to decode image");
		return IMAGE_ERR_DECODE;
	}

	out->width = w;
	out->height = h;
	out->base_w = w;
	out->base_h = h;
	out->nframes = frames > 0 ? frames : 1;
	out->delays = delays;
	out->has_alpha = (comp == 2 || comp == 4);

	out->pixels = rgba;
	convert_pixels(out, out->pixels);

	if (!is_gif) {
		int orient = 1;
		if (file_len >= 2 && file[0] == 0xFF && file[1] == 0xD8)
			orient = jpeg_exif_orientation(file, file_len);
		switch (orient) {
		case 2:
			image_transform(out, IMAGE_FLIP_H);
			break;
		case 3:
			image_transform(out, IMAGE_ROT_180);
			break;
		case 4:
			image_transform(out, IMAGE_FLIP_V);
			break;
		case 5:
			image_transform(out, IMAGE_FLIP_H);
			image_transform(out, IMAGE_ROT_CCW);
			break;
		case 6:
			image_transform(out, IMAGE_ROT_CW);
			break;
		case 7:
			image_transform(out, IMAGE_FLIP_H);
			image_transform(out, IMAGE_ROT_CW);
			break;
		case 8:
			image_transform(out, IMAGE_ROT_CCW);
			break;
		default:
			break;
		}
	}
	free(file);

	return IMAGE_OK;
}

void free_image(struct image *image)
{
	if (!image)
		return;
	if (image->nsvg)
		nsvgDelete(image->nsvg);
	free(image->pixels);
	stbi_image_free(image->delays);
	memset(image, 0, sizeof *image);
}
