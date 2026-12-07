#include "vendor/text.h"

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include <stdlib.h>
#include <string.h>

#define GLYPHS 256

struct glyph {
	uint32_t cp;
	bool used;
	pixman_image_t *img;
	int left, top, advance;
};

static FT_Library lib;
static FT_Face face;
static struct glyph glyphs[GLYPHS];
static int px_size;
static int f_height;
static int f_ascent;

static void glyph_free(struct glyph *g)
{
	if (g->img)
		pixman_image_unref(g->img);
	memset(g, 0, sizeof *g);
}

static void glyphs_clear(void)
{
	for (int i = 0; i < GLYPHS; i++)
		glyph_free(&glyphs[i]);
}

static pixman_image_t *glyph_image(const FT_Bitmap *bm)
{
	pixman_image_t *img;
	uint8_t *dst;
	int stride;

	if (bm->pixel_mode != FT_PIXEL_MODE_GRAY &&
	    bm->pixel_mode != FT_PIXEL_MODE_MONO)
		return NULL;
	if (bm->width == 0 || bm->rows == 0)
		return NULL;
	img = pixman_image_create_bits(PIXMAN_a8, (int)bm->width, (int)bm->rows,
	                               NULL, 0);
	if (!img)
		return NULL;
	dst = (uint8_t *)pixman_image_get_data(img);
	stride = pixman_image_get_stride(img);
	for (unsigned int y = 0; y < bm->rows; y++) {
		const uint8_t *row = bm->buffer + (size_t)y * bm->pitch;
		uint8_t *out = dst + (size_t)y * stride;

		if (bm->pitch < 0)
			row = bm->buffer + (size_t)(bm->rows - 1 - y) *
			                  (size_t)-bm->pitch;
		if (bm->pixel_mode == FT_PIXEL_MODE_MONO) {
			for (unsigned int x = 0; x < bm->width; x++)
				out[x] = (row[x >> 3] & (0x80 >> (x & 7))) ? 0xff : 0;
		} else {
			memcpy(out, row, bm->width);
		}
	}
	return img;
}

static const char *utf8_next(const char *s, uint32_t *cp)
{
	const unsigned char *p = (const unsigned char *)s;
	uint32_t c = p[0];
	int n;

	if (!*s)
		return NULL;
	if (c < 0x80) {
		n = 1;
	} else if ((c & 0xE0) == 0xC0) {
		c &= 0x1F;
		n = 2;
	} else if ((c & 0xF0) == 0xE0) {
		c &= 0x0F;
		n = 3;
	} else if ((c & 0xF8) == 0xF0) {
		c &= 0x07;
		n = 4;
	} else {
		*cp = 0xFFFD;
		return s + 1;
	}
	for (int i = 1; i < n; i++) {
		if ((p[i] & 0xC0) != 0x80) {
			*cp = 0xFFFD;
			return s + i;
		}
		c = (c << 6) | (p[i] & 0x3F);
	}
	*cp = c;
	return s + n;
}

static struct glyph *glyph_for(uint32_t cp)
{
	struct glyph *g = &glyphs[cp % GLYPHS];
	FT_GlyphSlot slot;

	if (g->used && g->cp == cp)
		return g;
	glyph_free(g);
	g->used = true;
	g->cp = cp;
	if (FT_Load_Char(face, cp, FT_LOAD_RENDER) != 0)
		return g;
	slot = face->glyph;
	g->advance = (int)((slot->advance.x + 32) >> 6);
	g->left = slot->bitmap_left;
	g->top = slot->bitmap_top;
	g->img = glyph_image(&slot->bitmap);
	return g;
}

bool text_init(const char *family, int pixel_size)
{
	FcPattern *pat, *match;
	FcChar8 *file = NULL;
	FcResult result;
	int idx = 0;
	bool ok;

	if (FT_Init_FreeType(&lib) != 0)
		return false;
	if (!FcInit())
		return false;
	pat = FcPatternCreate();
	if (!pat)
		return false;
	FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)family);
	FcPatternAddBool(pat, FC_SCALABLE, FcTrue);
	FcConfigSubstitute(NULL, pat, FcMatchPattern);
	FcDefaultSubstitute(pat);
	match = FcFontMatch(NULL, pat, &result);
	FcPatternDestroy(pat);
	if (!match) {
		FcFini();
		return false;
	}
	FcPatternGetString(match, FC_FILE, 0, &file);
	FcPatternGetInteger(match, FC_INDEX, 0, &idx);
	ok = file && FT_New_Face(lib, (const char *)file, idx, &face) == 0;
	FcPatternDestroy(match);
	FcFini();
	if (!ok)
		return false;
	text_resize(pixel_size);
	return true;
}

void text_resize(int pixel_size)
{
	if (!face || pixel_size == px_size)
		return;
	if (pixel_size < 4)
		pixel_size = 4;
	if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)pixel_size) != 0 &&
	    face->num_fixed_sizes > 0) {
		int best = 0;

		for (int i = 1; i < face->num_fixed_sizes; i++) {
			int d = face->available_sizes[i].height - pixel_size;
			int bd = face->available_sizes[best].height - pixel_size;

			if (d < 0)
				d = -d;
			if (bd < 0)
				bd = -bd;
			if (d < bd)
				best = i;
		}
		FT_Select_Size(face, best);
	}
	px_size = pixel_size;
	glyphs_clear();
	f_height = (int)((face->size->metrics.height + 63) >> 6);
	f_ascent = (int)((face->size->metrics.ascender + 63) >> 6);
	if (f_height < 1) {
		f_height = pixel_size + 2;
		f_ascent = pixel_size - 2;
	}
}

void text_cleanup(void)
{
	glyphs_clear();
	if (face)
		FT_Done_Face(face);
	face = NULL;
	if (lib)
		FT_Done_FreeType(lib);
	lib = NULL;
	px_size = 0;
	f_height = 0;
	f_ascent = 0;
}

int text_height(void)
{
	return f_height;
}

int text_ascent(void)
{
	return f_ascent;
}

int text_width(const char *s)
{
	const char *p = s;
	uint32_t cp;
	int w = 0;

	if (!face)
		return 0;
	while ((p = utf8_next(p, &cp)))
		w += glyph_for(cp)->advance;
	return w;
}

void text_draw(pixman_image_t *dst, int x, int y, const char *s, uint32_t color)
{
	pixman_color_t pc;
	pixman_image_t *fill;
	const char *p = s;
	uint32_t cp;

	if (!face)
		return;
	pc.alpha = (uint16_t)(((color >> 24) & 0xff) * 0x101);
	pc.red = (uint16_t)(((color >> 16) & 0xff) * 0x101);
	pc.green = (uint16_t)(((color >> 8) & 0xff) * 0x101);
	pc.blue = (uint16_t)((color & 0xff) * 0x101);
	fill = pixman_image_create_solid_fill(&pc);
	if (!fill)
		return;
	while ((p = utf8_next(p, &cp))) {
		struct glyph *g = glyph_for(cp);

		if (g->img)
			pixman_image_composite32(PIXMAN_OP_OVER, fill, g->img, dst,
			                         0, 0, 0, 0,
			                         x + g->left, y - g->top,
			                         pixman_image_get_width(g->img),
			                         pixman_image_get_height(g->img));
		x += g->advance;
	}
	pixman_image_unref(fill);
}
