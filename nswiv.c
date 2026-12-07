#define _POSIX_C_SOURCE 200809L

#include "vendor/conf.h"
#include "vendor/image.h"
#include "vendor/text.h"

#include <pixman-1/pixman.h>
#include <wayland-client.h>
#include <wld/pixman.h>
#include <wld/wld.h>
#include <wld/wayland.h>
#include <xkbcommon/xkbcommon.h>

#include "protocol/fractional-scale-v1-client-protocol.h"
#include "protocol/viewporter-client-protocol.h"
#include "protocol/xdg-shell-client-protocol.h"

#include <dirent.h>
#include <errno.h>
#ifdef __linux__
#include <linux/input-event-codes.h>
#else
#define BTN_LEFT 0x110
#define BTN_MIDDLE 0x112
#endif
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TITLE "nswiv"
#define VERSION "0.2"

#define ZOOM_MAX 32.0
#define PAN_STEP 20.0
#define MIN_WIN 64

static struct prefs prefs;

static uint32_t color_bar_bg;
static uint32_t color_bar_fg;
static uint32_t color_img_bg;
static uint32_t color_checker_bg;
static uint32_t color_checker_fg;

static uint32_t parse_color(const char *s, uint32_t fallback)
{
	uint32_t c;

	return wld_lookup_named_color(s, &c) ? c : fallback;
}

static pixman_color_t pixcolor(uint32_t c)
{
	pixman_color_t p;

	p.alpha = (uint16_t)(((c >> 24) & 0xff) * 0x101);
	p.red = (uint16_t)(((c >> 16) & 0xff) * 0x101);
	p.green = (uint16_t)(((c >> 8) & 0xff) * 0x101);
	p.blue = (uint16_t)((c & 0xff) * 0x101);
	return p;
}

struct shm_buf {
	struct wl_buffer *wl;
	void *data;
	size_t size;
	int w, h;
	bool busy;
};

struct app {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_seat *seat;
	struct wl_keyboard *keyboard;
	struct wl_pointer *pointer;
	struct xdg_wm_base *wm_base;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *xdg_toplevel;

	struct wp_viewporter *viewporter;
	struct wp_viewport *viewport;
	struct wp_fractional_scale_manager_v1 *frac_manager;
	struct wp_fractional_scale_v1 *frac_scale;

	struct wl_shm *shm;
	struct shm_buf bufs[2];

	struct image image;
	char **files;
	int nfiles, file_index;
	int nav_dir;

	double scale;
	double zoom;
	double pan_x, pan_y;

	int win_w, win_h;
	int geom_w, geom_h;
	int surf_w, surf_h;
	int out_w, out_h;
	double out_scale;
	int bounds_w, bounds_h;

	bool configured, running, fullscreen, dirty;
	bool bar, pointer_inside, checker, animate, slideshow;
	int slide_interval;
	int64_t slide_deadline;

	int gif_frame;
	int64_t gif_deadline;

	struct xkb_context *xkb_ctx;
	struct xkb_keymap *xkb_keymap;
	struct xkb_state *xkb_state;
	bool ctrl;

	double ptr_x, ptr_y;
	bool dragging;
};


static int64_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static const char *base_name(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash ? slash + 1 : path;
}

static double clampf(double v, double lo, double hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static bool has_image_ext(const char *name)
{
	static const char *exts[] = {
		"jpg", "jpeg", "png", "bmp", "tga", "psd", "gif",
		"pic", "pnm", "ppm", "pgm", "svg", NULL
	};
	const char *dot = strrchr(name, '.');

	if (!dot || dot == name)
		return false;
	dot++;
	for (int i = 0; exts[i]; i++)
		if (strcasecmp(dot, exts[i]) == 0)
			return true;
	return false;
}

static void list_add(struct app *app, const char *path)
{
	char **v = realloc(app->files, (size_t)(app->nfiles + 1) * sizeof *v);

	if (!v) {
		fprintf(stderr, TITLE ": out of memory\n");
		exit(1);
	}
	app->files = v;
	app->files[app->nfiles] = strdup(path);
	if (!app->files[app->nfiles]) {
		fprintf(stderr, TITLE ": out of memory\n");
		exit(1);
	}
	app->nfiles++;
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void list_add_dir(struct app *app, const char *path)
{
	DIR *dir = opendir(path);
	struct dirent *ent;
	int start = app->nfiles;

	if (!dir) {
		fprintf(stderr, TITLE ": %s: %s\n", path, strerror(errno));
		return;
	}
	while ((ent = readdir(dir))) {
		char full[4096];
		if (ent->d_name[0] == '.')
			continue;
		if (!has_image_ext(ent->d_name))
			continue;
		if (snprintf(full, sizeof full, "%s/%s", path, ent->d_name) >= (int)sizeof full)
			continue;
		list_add(app, full);
	}
	closedir(dir);
	qsort(app->files + start, (size_t)(app->nfiles - start),
	      sizeof *app->files, cmp_str);
}

static int list_add_neighbors(struct app *app, const char *path)
{
	char dir[4096];
	const char *slash = strrchr(path, '/');
	DIR *d;
	struct dirent *ent;
	int start = app->nfiles, idx;

	if (slash && slash != path) {
		size_t n = (size_t)(slash - path);
		if (n >= sizeof dir)
			n = sizeof dir - 1;
		memcpy(dir, path, n);
		dir[n] = '\0';
	} else {
		snprintf(dir, sizeof dir, ".");
	}
	d = opendir(dir);
	if (!d) {
		list_add(app, path);
		return app->nfiles - 1;
	}
	while ((ent = readdir(d))) {
		char full[4096];
		if (ent->d_name[0] == '.')
			continue;
		if (!has_image_ext(ent->d_name))
			continue;
		if (snprintf(full, sizeof full, "%s/%s", dir, ent->d_name) >=
		    (int)sizeof full)
			continue;
		list_add(app, full);
	}
	closedir(d);
	qsort(app->files + start, (size_t)(app->nfiles - start),
	      sizeof *app->files, cmp_str);
	idx = -1;
	for (int i = start; i < app->nfiles; i++)
		if (strcmp(base_name(app->files[i]), base_name(path)) == 0) {
			idx = i;
			break;
		}
	if (idx < 0) {
		list_add(app, path);
		idx = app->nfiles - 1;
	}
	return idx;
}

static double fit_scale(struct app *app)
{
	double sx, sy;

	if (app->win_w <= 0 || app->win_h <= 0 ||
	    app->image.base_w <= 0 || app->image.base_h <= 0)
		return 1.0;
	sx = (double)app->win_w / (double)app->image.base_w;
	sy = (double)app->win_h / (double)app->image.base_h;
	return sx < sy ? sx : sy;
}

static void view_size(struct app *app, double *dw, double *dh)
{
	double z = fit_scale(app) * app->zoom;

	*dw = app->image.base_w * z;
	*dh = app->image.base_h * z;
}

static void clamp_pan(struct app *app)
{
	double dw, dh, mx, my;

	view_size(app, &dw, &dh);
	mx = (dw - app->geom_w) / 2.0;
	my = (dh - app->geom_h) / 2.0;
	if (mx <= 0)
		app->pan_x = 0;
	else
		app->pan_x = clampf(app->pan_x, -mx, mx);
	if (my <= 0)
		app->pan_y = 0;
	else
		app->pan_y = clampf(app->pan_y, -my, my);
}

static void update_geom(struct app *app)
{
	double k = fit_scale(app);

	if (app->fullscreen) {
		app->geom_w = app->win_w > 0 ? app->win_w : 1;
		app->geom_h = app->win_h > 0 ? app->win_h : 1;
		clamp_pan(app);
		return;
	}
	app->geom_w = (int)(app->image.base_w * k + 0.5);
	app->geom_h = (int)(app->image.base_h * k + 0.5);
	if (app->geom_w < 1)
		app->geom_w = 1;
	if (app->geom_h < 1)
		app->geom_h = 1;
	clamp_pan(app);
}

static void view_reset(struct app *app)
{
	app->zoom = 1.0;
	app->pan_x = 0;
	app->pan_y = 0;
}

static void zoom_at(struct app *app, double factor, double cx, double cy)
{
	double z0 = app->zoom;
	double z1 = clampf(z0 * factor, 1.0, ZOOM_MAX);
	double s0, s1, dw0, dh0, dw1, dh1, ox0, oy0, u, v;

	if (z1 == z0)
		return;
	view_size(app, &dw0, &dh0);
	s0 = dw0 / app->image.base_w;
	ox0 = (app->geom_w - dw0) / 2.0 + app->pan_x;
	oy0 = (app->geom_h - dh0) / 2.0 + app->pan_y;
	u = (cx - ox0) / s0;
	v = (cy - oy0) / s0;

	app->zoom = z1;

	view_size(app, &dw1, &dh1);
	s1 = dw1 / app->image.base_w;
	app->pan_x = (cx - u * s1) - (app->geom_w - dw1) / 2.0;
	app->pan_y = (cy - v * s1) - (app->geom_h - dh1) / 2.0;
	clamp_pan(app);
	app->dirty = true;
}

static void pan_by(struct app *app, double dx, double dy)
{
	app->pan_x += dx;
	app->pan_y += dy;
	clamp_pan(app);
	app->dirty = true;
}

static void update_title(struct app *app)
{
	char title[768];

	if (!app->xdg_toplevel || app->file_index < 0)
		return;
	snprintf(title, sizeof title, "%s — %s (%d/%d)", TITLE,
	         base_name(app->files[app->file_index]),
	         app->file_index + 1, app->nfiles);
	xdg_toplevel_set_title(app->xdg_toplevel, title);
}

static void buf_free(struct shm_buf *b)
{
	if (!b->wl)
		return;
	wl_buffer_destroy(b->wl);
	munmap(b->data, b->size);
	b->wl = NULL;
	b->data = NULL;
	b->busy = false;
}

static void buf_release(void *data, struct wl_buffer *wl)
{
	struct app *app = data;

	for (int i = 0; i < 2; i++) {
		if (app->bufs[i].wl != wl)
			continue;
		app->bufs[i].busy = false;
		if (!app->dirty)
			buf_free(&app->bufs[i]);
		return;
	}
}

static const struct wl_buffer_listener buf_listener = {
	.release = buf_release,
};

static struct shm_buf *buf_get(struct app *app, int w, int h)
{
	char name[] = "/tmp/nswiv-XXXXXX";
	struct wl_shm_pool *pool;
	struct shm_buf *b;
	size_t size = (size_t)w * (size_t)h * 4;
	int fd;

	b = NULL;
	for (int i = 0; i < 2; i++) {
		if (app->bufs[i].busy)
			continue;
		b = &app->bufs[i];
		break;
	}
	if (!b)
		return NULL;
	if (b->wl && b->w == w && b->h == h)
		return b;
	buf_free(b);
	fd = mkstemp(name);
	if (fd < 0)
		return NULL;
	unlink(name);
	if (ftruncate(fd, (off_t)size) != 0) {
		close(fd);
		return NULL;
	}
	b->data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (b->data == MAP_FAILED) {
		close(fd);
		b->data = NULL;
		return NULL;
	}
	pool = wl_shm_create_pool(app->shm, fd, (int32_t)size);
	close(fd);
	if (!pool) {
		buf_free(b);
		return NULL;
	}
	b->wl = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4,
	                                  WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	if (!b->wl) {
		buf_free(b);
		return NULL;
	}
	b->size = size;
	b->w = w;
	b->h = h;
	b->busy = false;
	wl_buffer_add_listener(b->wl, &buf_listener, app);
	return b;
}


static void draw_checkerboard(pixman_image_t *dst, int x0, int y0,
                              int w, int h, int cell)
{
	pixman_color_t a = pixcolor(color_checker_bg);
	pixman_color_t b = pixcolor(color_checker_fg);
	int dw = pixman_image_get_width(dst);
	int dh = pixman_image_get_height(dst);
	int xa = x0 > 0 ? x0 : 0;
	int ya = y0 > 0 ? y0 : 0;
	int xb = x0 + w < dw ? x0 + w : dw;
	int yb = y0 + h < dh ? y0 + h : dh;

	for (int y = ya; y < yb; y += cell) {
		for (int x = xa; x < xb; x += cell) {
			int cw = x + cell < xb ? cell : xb - x;
			int ch = y + cell < yb ? cell : yb - y;
			pixman_rectangle16_t r = {
				(int16_t)x, (int16_t)y, (uint16_t)cw, (uint16_t)ch
			};
			pixman_color_t *c =
				(((x - x0) / cell + (y - y0) / cell) & 1) ? &a : &b;
			pixman_image_fill_rectangles(PIXMAN_OP_SRC, dst, c, 1, &r);
		}
	}
}

static void render(struct app *app)
{
	struct shm_buf *buf;
	pixman_image_t *dst, *src;
	pixman_color_t bg = pixcolor(color_img_bg);
	pixman_rectangle16_t rect;
	double dw, dh, s;
	int pw, ph, ox, oy;

	if (app->win_w <= 0 || app->win_h <= 0 || app->image.width <= 0)
		return;
	if (!app->shm)
		return;

	update_geom(app);
	if (app->image.nsvg) {
		double dw, dh;
		view_size(app, &dw, &dh);
		if (dw > app->image.width * 1.2 || dh > app->image.height * 1.2) {
			int need = (int)(dw > dh ? dw : dh);
			image_rasterize(&app->image, (int)(need * 1.2));
		}
	}
	{
		int bw = (int)(app->geom_w * app->scale + 0.5);
		int bh = (int)(app->geom_h * app->scale + 0.5);

		if (bw < 1)
			bw = 1;
		if (bh < 1)
			bh = 1;
		app->surf_w = bw;
		app->surf_h = bh;
	}
	buf = buf_get(app, app->surf_w, app->surf_h);
	if (!buf) {
		app->dirty = true;
		return;
	}
	dst = pixman_image_create_bits(PIXMAN_a8r8g8b8, app->surf_w,
	                               app->surf_h, buf->data,
	                               app->surf_w * 4);
	if (!dst)
		return;

	s = app->scale;
	view_size(app, &dw, &dh);
	pw = (int)(dw * s + 0.5);
	ph = (int)(dh * s + 0.5);
	if (pw < 1)
		pw = 1;
	if (ph < 1)
		ph = 1;
	ox = (int)(((app->geom_w - dw) / 2.0 + app->pan_x) * s + 0.5);
	oy = (int)(((app->geom_h - dh) / 2.0 + app->pan_y) * s + 0.5);

	rect.x = 0;
	rect.y = 0;
	rect.width = (uint32_t)app->surf_w;
	rect.height = (uint32_t)app->surf_h;
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, dst, &bg, 1, &rect);

	if (app->checker && app->image.has_alpha)
		draw_checkerboard(dst, ox, oy, pw, ph, 16);

	src = pixman_image_create_bits(
		app->image.has_alpha ? PIXMAN_a8r8g8b8 : PIXMAN_x8r8g8b8,
		app->image.width, app->image.height,
		(uint32_t *)image_frame(&app->image, app->gif_frame),
		app->image.width * 4);
	if (src) {
		pixman_transform_t transform;

		pixman_transform_init_scale(&transform,
		                            pixman_double_to_fixed((double)app->image.width / pw),
		                            pixman_double_to_fixed((double)app->image.height / ph));
		pixman_image_set_transform(src, &transform);
		pixman_image_set_filter(src, PIXMAN_FILTER_BILINEAR, NULL, 0);
		pixman_image_composite32(
			app->image.has_alpha ? PIXMAN_OP_OVER : PIXMAN_OP_SRC,
			src, NULL, dst, 0, 0, 0, 0, ox, oy, pw, ph);
		pixman_image_unref(src);
	}

	if ((prefs.bar_mode == 2 || app->bar ||
	     (prefs.bar_mode == 1 && app->pointer_inside)) && text_height() > 0) {
		int bar_h = text_height() + 2;
		int ty, pad = (int)(5 * s);
		char left[256], right[64], shown[256];
		int fw = 1, right_w, avail, len, chars, per;
		pixman_color_t bar_bg = pixcolor(color_bar_bg);
		pixman_rectangle16_t bar;

		for (int i = app->nfiles; i >= 10; i /= 10)
			fw++;
		if (fw > 10)
			fw = 10;
		snprintf(left, sizeof left, "%s",
		         base_name(app->files[app->file_index]));
		snprintf(right, sizeof right, "%3d%%  %0*d/%d",
		         (int)(fit_scale(app) * app->zoom * 100 + 0.5), fw,
		         app->file_index + 1, app->nfiles);

		bar.x = 0;
		bar.y = (int16_t)(app->surf_h - bar_h);
		bar.width = (uint16_t)app->surf_w;
		bar.height = (uint16_t)bar_h;
		pixman_image_fill_rectangles(PIXMAN_OP_SRC, dst, &bar_bg, 1, &bar);
		ty = app->surf_h - bar_h + text_ascent() + 1;

		right_w = text_width(right);
		text_draw(dst, app->surf_w - right_w - pad, ty, right, color_bar_fg);

		avail = app->surf_w - right_w - 3 * pad;
		len = (int)strlen(left);
		per = len > 0 ? text_width(left) / len : 1;
		chars = per > 0 && avail > 0 ? avail / per : 0;
		if (chars < len) {
			if (chars > 3)
				chars -= 3;
			while (chars > 0 && ((unsigned char)left[chars] & 0xC0) == 0x80)
				chars--;
			snprintf(shown, sizeof shown, "%.*s...", chars, left);
		} else {
			snprintf(shown, sizeof shown, "%s", left);
		}
		text_draw(dst, pad, ty, shown, color_bar_fg);
	}

	pixman_image_unref(dst);

	if (app->viewport) {
		wp_viewport_set_source(app->viewport,
		                       wl_fixed_from_double(0), wl_fixed_from_double(0),
		                       wl_fixed_from_double(app->surf_w),
		                       wl_fixed_from_double(app->surf_h));
		wp_viewport_set_destination(app->viewport, app->geom_w, app->geom_h);
	}
	xdg_surface_set_window_geometry(app->xdg_surface, 0, 0,
	                                app->geom_w, app->geom_h);
	wl_surface_attach(app->surface, buf->wl, 0, 0);
	wl_surface_damage(app->surface, 0, 0, app->geom_w, app->geom_h);
	wl_surface_commit(app->surface);
	wl_display_flush(app->display);
	buf->busy = true;
	app->dirty = false;
}

static bool load_index(struct app *app, int index)
{
	char err[256];

	free_image(&app->image);
	if (load_image(app->files[index], &app->image, err, sizeof err) != IMAGE_OK) {
		fprintf(stderr, TITLE ": %s: %s\n", app->files[index], err);
		return false;
	}
	app->file_index = index;
	view_reset(app);
	app->gif_frame = 0;
	app->gif_deadline = 0;
	if (app->image.nframes > 1 && app->animate) {
		int delay = app->image.delays ? app->image.delays[0] : 0;
		app->gif_deadline = now_ms() + (delay > 0 ? delay : 100);
	}
	update_title(app);
	app->dirty = true;
	return true;
}

static void show(struct app *app, int index)
{
	int tries;

	index = (index % app->nfiles + app->nfiles) % app->nfiles;
	for (tries = 0; tries < app->nfiles; tries++) {
		if (load_index(app, index))
			return;
		index = (index + app->nav_dir + app->nfiles) % app->nfiles;
	}
	fprintf(stderr, TITLE ": no loadable images\n");
	app->running = false;
}

static void cmd_move(struct app *app, int delta)
{
	app->nav_dir = delta >= 0 ? 1 : -1;
	show(app, app->file_index + delta);
}

static void toggle_fullscreen(struct app *app)
{
	if (!app->xdg_toplevel)
		return;
	if (app->fullscreen)
		xdg_toplevel_unset_fullscreen(app->xdg_toplevel);
	else
		xdg_toplevel_set_fullscreen(app->xdg_toplevel, NULL);
}

struct keybind {
	xkb_keysym_t sym;
	int action;
};

static struct keybind keybinds[MAX_BINDS];
static int nkeybinds;

static void binds_build(void)
{
	nkeybinds = 0;
	for (int i = 0; i < prefs.nbinds; i++) {
		const char *k = prefs.binds[i].key;
		xkb_keysym_t sym;
		int act = prefs.binds[i].action;
		int j;

		if (act == CONF_ACT_NONE)
			continue;
		if (k[0] && !k[1])
			sym = (unsigned char)k[0];
		else
			sym = xkb_keysym_from_name(k, XKB_KEYSYM_CASE_INSENSITIVE);
		if (sym == XKB_KEY_NoSymbol)
			continue;
		sym = xkb_keysym_to_lower(sym);
		for (j = 0; j < nkeybinds; j++)
			if (keybinds[j].sym == sym)
				break;
		if (j == nkeybinds) {
			if (nkeybinds >= MAX_BINDS)
				continue;
			nkeybinds++;
		}
		keybinds[j].sym = sym;
		keybinds[j].action = act;
	}
}

static void handle_key(struct app *app, uint32_t key, uint32_t state)
{
	xkb_keysym_t sym, low, base = XKB_KEY_NoSymbol;
	const xkb_keysym_t *syms;

	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !app->xkb_state)
		return;
	sym = xkb_state_key_get_one_sym(app->xkb_state, key + 8);
	low = xkb_keysym_to_lower(sym);
	if (app->xkb_keymap &&
	    xkb_keymap_key_get_syms_by_level(app->xkb_keymap, key + 8, 0, 0,
	                                    &syms) > 0)
		base = xkb_keysym_to_lower(syms[0]);

	for (int i = 0; i < nkeybinds; i++) {
		if (keybinds[i].sym != low && keybinds[i].sym != base)
			continue;
		switch (keybinds[i].action) {
		case CONF_ACT_QUIT:
			app->running = false;
			break;
		case CONF_ACT_NEXT:
			cmd_move(app, +1);
			break;
		case CONF_ACT_PREV:
			cmd_move(app, -1);
			break;
		case CONF_ACT_ZOOM_IN:
			zoom_at(app, prefs.zoom_step, app->geom_w / 2.0,
			        app->geom_h / 2.0);
			break;
		case CONF_ACT_ZOOM_OUT:
			zoom_at(app, 1.0 / prefs.zoom_step, app->geom_w / 2.0,
			        app->geom_h / 2.0);
			break;
		case CONF_ACT_FIT:
			view_reset(app);
			app->dirty = true;
			break;
		case CONF_ACT_PAN_LEFT:
			pan_by(app, -PAN_STEP, 0);
			break;
		case CONF_ACT_PAN_DOWN:
			pan_by(app, 0, PAN_STEP);
			break;
		case CONF_ACT_PAN_UP:
			pan_by(app, 0, -PAN_STEP);
			break;
		case CONF_ACT_PAN_RIGHT:
			pan_by(app, PAN_STEP, 0);
			break;
		case CONF_ACT_FULLSCREEN:
			toggle_fullscreen(app);
			break;
		case CONF_ACT_ROT_CCW:
			image_transform(&app->image, IMAGE_ROT_CCW);
			clamp_pan(app);
			app->dirty = true;
			break;
		case CONF_ACT_ROT_CW:
			image_transform(&app->image, IMAGE_ROT_CW);
			clamp_pan(app);
			app->dirty = true;
			break;
		default:
			break;
		}
		return;
	}
}

static void kb_keymap(void *data, struct wl_keyboard *kb, uint32_t format,
                      int32_t fd, uint32_t size)
{
	struct app *app = data;
	struct xkb_keymap *keymap;
	struct xkb_state *state;
	char *map;

	(void)kb;
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		close(fd);
		return;
	}
	map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return;
	keymap = xkb_keymap_new_from_buffer(app->xkb_ctx, map, size,
	                                    XKB_KEYMAP_FORMAT_TEXT_V1,
	                                    XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(map, size);
	if (!keymap)
		return;
	state = xkb_state_new(keymap);
	if (!state) {
		xkb_keymap_unref(keymap);
		return;
	}
	xkb_state_unref(app->xkb_state);
	xkb_keymap_unref(app->xkb_keymap);
	app->xkb_keymap = keymap;
	app->xkb_state = state;
}

static void kb_enter(void *data, struct wl_keyboard *kb, uint32_t serial,
                     struct wl_surface *surface, struct wl_array *keys)
{
	(void)data;
	(void)kb;
	(void)serial;
	(void)surface;
	(void)keys;
}

static void kb_leave(void *data, struct wl_keyboard *kb, uint32_t serial,
                     struct wl_surface *surface)
{
	struct app *app = data;

	(void)kb;
	(void)serial;
	(void)surface;
	app->ctrl = false;
}

static void kb_key(void *data, struct wl_keyboard *kb, uint32_t serial,
                   uint32_t time, uint32_t key, uint32_t state)
{
	(void)kb;
	(void)serial;
	(void)time;
	handle_key(data, key, state);
}

static void kb_modifiers(void *data, struct wl_keyboard *kb, uint32_t serial,
                         uint32_t depressed, uint32_t latched,
                         uint32_t locked, uint32_t group)
{
	struct app *app = data;

	(void)kb;
	(void)serial;
	if (!app->xkb_state)
		return;
	xkb_state_update_mask(app->xkb_state, depressed, latched, locked,
	                      0, 0, group);
	app->ctrl = xkb_state_mod_name_is_active(
		            app->xkb_state, XKB_MOD_NAME_CTRL,
		            XKB_STATE_MODS_EFFECTIVE) > 0;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = kb_keymap,
	.enter = kb_enter,
	.leave = kb_leave,
	.key = kb_key,
	.modifiers = kb_modifiers,
};

static void ptr_enter(void *data, struct wl_pointer *ptr, uint32_t serial,
                      struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy)
{
	struct app *app = data;

	(void)ptr;
	(void)serial;
	(void)surface;
	app->ptr_x = wl_fixed_to_double(sx);
	app->ptr_y = wl_fixed_to_double(sy);
	app->pointer_inside = true;
	app->dirty = true;
}

static void ptr_leave(void *data, struct wl_pointer *ptr, uint32_t serial,
                      struct wl_surface *surface)
{
	struct app *app = data;

	(void)ptr;
	(void)serial;
	(void)surface;
	app->pointer_inside = false;
	app->dirty = true;
}

static void ptr_motion(void *data, struct wl_pointer *ptr, uint32_t time,
                       wl_fixed_t sx, wl_fixed_t sy)
{
	struct app *app = data;
	double x = wl_fixed_to_double(sx);
	double y = wl_fixed_to_double(sy);

	(void)ptr;
	(void)time;
	if (app->dragging) {
		double dx = x - app->ptr_x;
		double dy = y - app->ptr_y;

		if (dx != 0 || dy != 0)
			pan_by(app, dx, dy);
	}
	app->ptr_x = x;
	app->ptr_y = y;
}

static void ptr_button(void *data, struct wl_pointer *ptr, uint32_t serial,
                       uint32_t time, uint32_t button, uint32_t state)
{
	struct app *app = data;

	(void)ptr;
	(void)serial;
	(void)time;
	if (button == BTN_LEFT || button == BTN_MIDDLE)
		app->dragging = state == WL_POINTER_BUTTON_STATE_PRESSED;
}

static void ptr_axis(void *data, struct wl_pointer *ptr, uint32_t time,
                     uint32_t axis, wl_fixed_t value)
{
	struct app *app = data;
	double v;

	(void)ptr;
	(void)time;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL || !app->ctrl)
		return;
	v = wl_fixed_to_double(value);
	zoom_at(app, v > 0 ? 1.0 / prefs.zoom_step : prefs.zoom_step,
	        app->ptr_x, app->ptr_y);
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = ptr_enter,
	.leave = ptr_leave,
	.motion = ptr_motion,
	.button = ptr_button,
	.axis = ptr_axis,
};

static void seat_capabilities(void *data, struct wl_seat *seat,
                              uint32_t caps)
{
	struct app *app = data;

	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !app->keyboard) {
		app->keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(app->keyboard, &keyboard_listener, app);
	} else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && app->keyboard) {
		wl_keyboard_destroy(app->keyboard);
		app->keyboard = NULL;
	}
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
		app->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(app->pointer, &pointer_listener, app);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && app->pointer) {
		wl_pointer_destroy(app->pointer);
		app->pointer = NULL;
	}
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
	(void)data;
	(void)seat;
	(void)name;
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
	.name = seat_name,
};

static void output_geometry(void *data, struct wl_output *output,
                            int32_t x, int32_t y, int32_t phys_w, int32_t phys_h,
                            int32_t subpixel, const char *make, const char *model,
                            int32_t transform)
{
	(void)data;
	(void)output;
	(void)x;
	(void)y;
	(void)phys_w;
	(void)phys_h;
	(void)subpixel;
	(void)make;
	(void)model;
	(void)transform;
}

static void output_mode(void *data, struct wl_output *output, uint32_t flags,
                        int32_t width, int32_t height, int32_t refresh)
{
	struct app *app = data;

	(void)output;
	(void)refresh;
	if (!(flags & WL_OUTPUT_MODE_CURRENT))
		return;
	app->out_w = width;
	app->out_h = height;
}

static void output_done(void *data, struct wl_output *output)
{
	(void)data;
	(void)output;
}

static void output_scale(void *data, struct wl_output *output, int32_t scale)
{
	struct app *app = data;

	(void)output;
	if (scale > 0 && (double)scale > app->out_scale)
		app->out_scale = scale;
}

static const struct wl_output_listener output_listener = {
	.geometry = output_geometry,
	.mode = output_mode,
	.done = output_done,
	.scale = output_scale,
};

static void frac_preferred_scale(void *data,
                                 struct wp_fractional_scale_v1 *frac,
                                 uint32_t scale)
{
	struct app *app = data;
	double s = scale / 120.0;

	(void)frac;
	if (s < 0.5)
		s = 0.5;
	if (app->scale != s) {
		app->scale = s;
		text_resize((int)(prefs.font_size * s + 0.5));
		app->dirty = true;
	}
}

static const struct wp_fractional_scale_v1_listener frac_listener = {
	.preferred_scale = frac_preferred_scale,
};

static void wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial)
{
	(void)data;
	xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
	.ping = wm_base_ping,
};

static void xdg_surface_configure(void *data, struct xdg_surface *surface,
                                  uint32_t serial)
{
	struct app *app = data;

	xdg_surface_ack_configure(surface, serial);
	app->configured = true;
	app->dirty = true;
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = xdg_surface_configure,
};

static void xdg_toplevel_configure(void *data, struct xdg_toplevel *toplevel,
                                   int32_t width, int32_t height,
                                   struct wl_array *states)
{
	struct app *app = data;
	uint32_t *state;

	(void)toplevel;
	app->fullscreen = false;
	wl_array_for_each(state, states) {
		if (*state == XDG_TOPLEVEL_STATE_FULLSCREEN)
			app->fullscreen = true;
	}
	if (width > 0 && height > 0) {
		app->win_w = width;
		app->win_h = height;
		clamp_pan(app);
		app->dirty = true;
	}
}

static void xdg_toplevel_close(void *data, struct xdg_toplevel *toplevel)
{
	struct app *app = data;

	(void)toplevel;
	app->running = false;
}

static void xdg_toplevel_configure_bounds(void *data,
                                          struct xdg_toplevel *toplevel,
                                          int32_t width, int32_t height)
{
	struct app *app = data;

	(void)toplevel;
	app->bounds_w = width;
	app->bounds_h = height;
}

static void xdg_toplevel_wm_capabilities(void *data,
                                         struct xdg_toplevel *toplevel,
                                         struct wl_array *capabilities)
{
	(void)data;
	(void)toplevel;
	(void)capabilities;
}

static const struct xdg_toplevel_listener xdg_toplevel_listener = {
	.configure = xdg_toplevel_configure,
	.close = xdg_toplevel_close,
	.configure_bounds = xdg_toplevel_configure_bounds,
	.wm_capabilities = xdg_toplevel_wm_capabilities,
};

static void registry_global(void *data, struct wl_registry *registry,
                            uint32_t name, const char *interface,
                            uint32_t version)
{
	struct app *app = data;

	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		app->compositor = wl_registry_bind(registry, name,
		                                   &wl_compositor_interface,
		                                   version < 4 ? version : 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, wl_seat_interface.name) == 0) {
		if (!app->seat) {
			app->seat = wl_registry_bind(registry, name,
			                             &wl_seat_interface,
			                             version < 3 ? version : 3);
			wl_seat_add_listener(app->seat, &seat_listener, app);
		}
	} else if (strcmp(interface, wl_output_interface.name) == 0) {
		struct wl_output *output =
			wl_registry_bind(registry, name, &wl_output_interface,
			                 version < 2 ? version : 2);
		wl_output_add_listener(output, &output_listener, app);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		app->wm_base = wl_registry_bind(registry, name,
		                               &xdg_wm_base_interface,
		                               version < 5 ? version : 5);
		xdg_wm_base_add_listener(app->wm_base, &wm_base_listener, app);
	} else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
		app->viewporter = wl_registry_bind(registry, name,
		                                    &wp_viewporter_interface,
		                                    version < 1 ? version : 1);
	} else if (strcmp(interface,
	                   wp_fractional_scale_manager_v1_interface.name) == 0) {
		app->frac_manager =
			wl_registry_bind(registry, name,
			                 &wp_fractional_scale_manager_v1_interface,
			                 version < 1 ? version : 1);
	}
}

static void registry_remove(void *data, struct wl_registry *registry,
                            uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_remove,
};

static void initial_size(struct app *app, int *w, int *h)
{
	double iw = app->image.width, ih = app->image.height;
	double lim_w = 0, lim_h = 0, scale = 1.0;

	if (app->bounds_w > 0 && app->bounds_h > 0) {
		lim_w = app->bounds_w;
		lim_h = app->bounds_h;
	} else if (app->out_w > 0 && app->out_h > 0) {
		lim_w = (double)app->out_w / (app->out_scale > 0 ? app->out_scale : 1.0);
		lim_h = (double)app->out_h / (app->out_scale > 0 ? app->out_scale : 1.0);
	}
	if (lim_w > 0 && iw > lim_w)
		scale = lim_w / iw;
	if (lim_h > 0 && ih * scale > lim_h)
		scale = lim_h / ih;
	*w = (int)(iw * scale);
	*h = (int)(ih * scale);
	if (*w < MIN_WIN)
		*w = MIN_WIN;
	if (*h < MIN_WIN)
		*h = MIN_WIN;
}

static void app_cleanup(struct app *app)
{
	buf_free(&app->bufs[0]);
	buf_free(&app->bufs[1]);
	text_cleanup();

	if (app->frac_scale)
		wp_fractional_scale_v1_destroy(app->frac_scale);
	if (app->viewport)
		wp_viewport_destroy(app->viewport);
	if (app->xdg_toplevel)
		xdg_toplevel_destroy(app->xdg_toplevel);
	if (app->xdg_surface)
		xdg_surface_destroy(app->xdg_surface);
	if (app->surface)
		wl_surface_destroy(app->surface);
	if (app->pointer)
		wl_pointer_destroy(app->pointer);
	if (app->keyboard)
		wl_keyboard_destroy(app->keyboard);
	if (app->seat)
		wl_seat_destroy(app->seat);
	if (app->wm_base)
		xdg_wm_base_destroy(app->wm_base);
	if (app->viewporter)
		wp_viewporter_destroy(app->viewporter);
	if (app->frac_manager)
		wp_fractional_scale_manager_v1_destroy(app->frac_manager);
	if (app->compositor)
		wl_compositor_destroy(app->compositor);
	if (app->registry)
		wl_registry_destroy(app->registry);
	if (app->display)
		wl_display_disconnect(app->display);

	xkb_state_unref(app->xkb_state);
	xkb_keymap_unref(app->xkb_keymap);
	xkb_context_unref(app->xkb_ctx);

	free_image(&app->image);
	for (int i = 0; i < app->nfiles; i++)
		free(app->files[i]);
	free(app->files);
}

static void usage(int code)
{
	fprintf(stderr,
	        "usage: " TITLE " [-b] [-f] [-S sec] file...\n"
	        "       " TITLE " -v\n");
	exit(code);
}

int main(int argc, char **argv)
{
	struct app app = { 0 };
	bool start_fullscreen = false;
	int argi = 1;
	int start = 0;

	app.out_scale = 1.0;
	app.scale = 1.0;
	app.zoom = 1.0;
	app.bar = false;
	app.checker = true;
	app.animate = true;
	app.running = true;
	app.nav_dir = 1;
	conf_load(&prefs);
	binds_build();
	app.slide_interval = prefs.slideshow_delay;

	color_bar_bg = parse_color(prefs.bar_bg, 0xFF000000);
	color_bar_fg = parse_color(prefs.bar_fg, 0xFFFFFFFF);
	color_img_bg = parse_color(prefs.img_bg, 0xFF000000);
	color_checker_bg = parse_color(prefs.checker_bg, 0xFF999999);
	color_checker_fg = parse_color(prefs.checker_fg, 0xFF666666);
	text_init(prefs.font, (int)(prefs.font_size * app.scale + 0.5));

	while (argi < argc && argv[argi][0] == '-' && argv[argi][1] != '\0') {
		if (strcmp(argv[argi], "--") == 0) {
			argi++;
			break;
		} else if (strcmp(argv[argi], "-f") == 0) {
			start_fullscreen = true;
		} else if (strcmp(argv[argi], "-b") == 0) {
			app.bar = true;
		} else if (strcmp(argv[argi], "-S") == 0) {
			if (++argi >= argc)
				usage(1);
			app.slide_interval = atoi(argv[argi]);
			if (app.slide_interval <= 0)
				usage(1);
			app.slideshow = true;
		} else if (strcmp(argv[argi], "-v") == 0 ||
		           strcmp(argv[argi], "--version") == 0) {
			puts(TITLE " " VERSION);
			return 0;
		} else if (strcmp(argv[argi], "-h") == 0 ||
		           strcmp(argv[argi], "--help") == 0) {
			usage(0);
		} else {
			fprintf(stderr, TITLE ": unknown option %s\n", argv[argi]);
			usage(1);
		}
		argi++;
	}
	if (argi >= argc)
		usage(1);

	if (argc - argi == 1) {
		struct stat st;
		if (stat(argv[argi], &st) == 0 && S_ISDIR(st.st_mode))
			list_add_dir(&app, argv[argi]);
		else
			start = list_add_neighbors(&app, argv[argi]);
	} else {
		for (; argi < argc; argi++) {
			struct stat st;
			if (stat(argv[argi], &st) == 0 && S_ISDIR(st.st_mode))
				list_add_dir(&app, argv[argi]);
			else
				list_add(&app, argv[argi]);
		}
	}
	if (app.nfiles == 0) {
		fprintf(stderr, TITLE ": no images\n");
		return 1;
	}

	app.xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (!app.xkb_ctx) {
		fprintf(stderr, TITLE ": failed to create xkb context\n");
		return 1;
	}

	if (!load_index(&app, start)) {
		app.nav_dir = 1;
		show(&app, start);
		if (!app.running)
			return 1;
	}

	app.display = wl_display_connect(NULL);
	if (!app.display) {
		fprintf(stderr, TITLE ": failed to connect to wl display\n");
		app_cleanup(&app);
		return 1;
	}

	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &registry_listener, &app);
	wl_display_roundtrip(app.display);

	if (!app.compositor || !app.wm_base) {
		fprintf(stderr, TITLE ": compositor or xdg_wm_base not available\n");
		app_cleanup(&app);
		return 1;
	}

	if (app.viewporter && app.frac_manager) {
		app.viewport = NULL;
	} else {
		app.scale = app.out_scale > 0 ? app.out_scale : 1.0;
		text_resize((int)(prefs.font_size * app.scale + 0.5));
	}

	app.surface = wl_compositor_create_surface(app.compositor);
	if (!app.surface) {
		fprintf(stderr, TITLE ": failed to create wl_surface\n");
		app_cleanup(&app);
		return 1;
	}

	if (app.viewporter && app.frac_manager) {
		app.frac_scale =
			wp_fractional_scale_manager_v1_get_fractional_scale(
				app.frac_manager, app.surface);
		wp_fractional_scale_v1_add_listener(app.frac_scale, &frac_listener,
		                                    &app);
		app.viewport = wp_viewporter_get_viewport(app.viewporter,
		                                          app.surface);
	} else if (app.compositor) {
		wl_surface_set_buffer_scale(app.surface, (int32_t)app.scale);
	}

	app.xdg_surface = xdg_wm_base_get_xdg_surface(app.wm_base, app.surface);
	xdg_surface_add_listener(app.xdg_surface, &xdg_surface_listener, &app);

	app.xdg_toplevel = xdg_surface_get_toplevel(app.xdg_surface);
	xdg_toplevel_add_listener(app.xdg_toplevel, &xdg_toplevel_listener, &app);
	xdg_toplevel_set_app_id(app.xdg_toplevel, TITLE);
	xdg_toplevel_set_min_size(app.xdg_toplevel, MIN_WIN, MIN_WIN);
	update_title(&app);

	initial_size(&app, &app.win_w, &app.win_h);
	if (start_fullscreen)
		xdg_toplevel_set_fullscreen(app.xdg_toplevel, NULL);
	if (app.slideshow)
		app.slide_deadline = now_ms() + (int64_t)app.slide_interval * 1000;

	wl_surface_commit(app.surface);
	app.dirty = true;

	while (app.running) {
		struct pollfd pfd;
		int timeout = -1, ret;
		int64_t now, t;

		if (app.dirty && app.configured)
			render(&app);
		if (!app.running)
			break;

		wl_display_flush(app.display);

		now = now_ms();
		if (app.gif_deadline) {
			t = app.gif_deadline - now;
			timeout = t < 0 ? 0 : (t > 100000 ? 100000 : (int)t);
		}
		if (app.slide_deadline) {
			t = app.slide_deadline - now;
			if (t < 0)
				t = 0;
			if (timeout < 0 || t < timeout)
				timeout = t > 100000 ? 100000 : (int)t;
		}

		pfd.fd = wl_display_get_fd(app.display);
		pfd.events = POLLIN;
		pfd.revents = 0;
		ret = poll(&pfd, 1, timeout);
		if (ret < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (ret > 0 && wl_display_dispatch(app.display) == -1)
			break;

		now = now_ms();
		if (app.gif_deadline && now >= app.gif_deadline) {
			app.gif_deadline = 0;
			if (app.animate && app.image.nframes > 1) {
				int delay;
				app.gif_frame = (app.gif_frame + 1) % app.image.nframes;
				delay = app.image.delays ? app.image.delays[app.gif_frame] : 0;
				app.gif_deadline = now + (delay > 0 ? delay : 100);
				app.dirty = true;
			}
		}
		if (app.slide_deadline && now >= app.slide_deadline) {
			app.slide_deadline = now + (int64_t)app.slide_interval * 1000;
			cmd_move(&app, +1);
		}
	}

	app_cleanup(&app);
	return 0;
}
