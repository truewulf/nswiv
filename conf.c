#include "vendor/conf.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_str(char *dst, size_t n, const char *val)
{
	snprintf(dst, n, "%s", val);
}

static int action_from_name(const char *name)
{
	static const struct {
		const char *name;
		int action;
	} tab[] = {
		{ "quit", CONF_ACT_QUIT },
		{ "next", CONF_ACT_NEXT },
		{ "prev", CONF_ACT_PREV },
		{ "zoom_in", CONF_ACT_ZOOM_IN },
		{ "zoom_out", CONF_ACT_ZOOM_OUT },
		{ "fit", CONF_ACT_FIT },
		{ "pan_left", CONF_ACT_PAN_LEFT },
		{ "pan_down", CONF_ACT_PAN_DOWN },
		{ "pan_up", CONF_ACT_PAN_UP },
		{ "pan_right", CONF_ACT_PAN_RIGHT },
		{ "fullscreen", CONF_ACT_FULLSCREEN },
		{ "rotate_ccw", CONF_ACT_ROT_CCW },
		{ "rotate_cw", CONF_ACT_ROT_CW }
	};

	for (unsigned int i = 0; i < sizeof tab / sizeof tab[0]; i++)
		if (strcmp(tab[i].name, name) == 0)
			return tab[i].action;
	return CONF_ACT_NONE;
}

static void bind_set(struct prefs *p, const char *key, int action)
{
	int i;

	for (i = 0; i < p->nbinds; i++)
		if (strcmp(p->binds[i].key, key) == 0)
			break;
	if (i == p->nbinds) {
		if (p->nbinds >= MAX_BINDS)
			return;
		p->nbinds++;
	}
	set_str(p->binds[i].key, sizeof p->binds[i].key, key);
	p->binds[i].action = action;
}

static void bind_clear(struct prefs *p, int action)
{
	for (int i = 0; i < p->nbinds; i++) {
		if (p->binds[i].action != action)
			continue;
		memmove(&p->binds[i], &p->binds[i + 1],
		        (size_t)(p->nbinds - i - 1) * sizeof p->binds[0]);
		p->nbinds--;
		i--;
	}
}

static void bind_keys(struct prefs *p, int action, const char *keys)
{
	char tok[32];
	const char *q = keys;

	bind_clear(p, action);
	while (*q) {
		const char *end = strchr(q, ',');
		size_t n;

		if (!end)
			end = q + strlen(q);
		while (*q == ' ' || *q == '\t')
			q++;
		n = (size_t)(end - q);
		while (n > 0 && (q[n - 1] == ' ' || q[n - 1] == '\t'))
			n--;
		if (n > 0 && n < sizeof tok) {
			memcpy(tok, q, n);
			tok[n] = 0;
			if (strcmp(tok, "none") != 0)
				bind_set(p, tok, action);
		}
		q = *end ? end + 1 : end;
	}
}

static void apply(struct prefs *p, const char *key, const char *val)
{
	int act = action_from_name(key);
	int n;
	double d;

	if (act != CONF_ACT_NONE) {
		bind_keys(p, act, val);
		return;
	}
	if (!*val)
		return;
	if (strcmp(key, "bar_font") == 0)
		set_str(p->font, sizeof p->font, val);
	else if (strcmp(key, "bar_font_size") == 0) {
		n = atoi(val);
		if (n >= 4 && n <= 256)
			p->font_size = n;
	} else if (strcmp(key, "bar_mode") == 0) {
		n = atoi(val);
		if (n >= 0 && n <= 2)
			p->bar_mode = n;
	} else if (strcmp(key, "bar_bg") == 0)
		set_str(p->bar_bg, sizeof p->bar_bg, val);
	else if (strcmp(key, "bar_fg") == 0)
		set_str(p->bar_fg, sizeof p->bar_fg, val);
	else if (strcmp(key, "img_bg") == 0)
		set_str(p->img_bg, sizeof p->img_bg, val);
	else if (strcmp(key, "checker_bg") == 0)
		set_str(p->checker_bg, sizeof p->checker_bg, val);
	else if (strcmp(key, "checker_fg") == 0)
		set_str(p->checker_fg, sizeof p->checker_fg, val);
	else if (strcmp(key, "slideshow_delay") == 0) {
		n = atoi(val);
		if (n >= 1 && n <= 86400)
			p->slideshow_delay = n;
	} else if (strcmp(key, "zoom_step") == 0) {
		d = atof(val);
		if (d >= 1.01 && d <= 10.0)
			p->zoom_step = d;
	}
}

static void strip_comment(char *val)
{
	for (char *q = val + 1; *q; q++) {
		if (q[0] != '#' || (q[-1] != ' ' && q[-1] != '\t'))
			continue;
		*q = 0;
		return;
	}
}

void conf_load(struct prefs *p)
{
	char path[4096], line[512];
	const char *home = getenv("HOME");
	const char *xdg = getenv("XDG_CONFIG_HOME");
	FILE *f;

	set_str(p->font, sizeof p->font, BAR_FONT);
	p->font_size = BAR_FONT_SIZE;
	p->bar_mode = BAR_MODE;
	set_str(p->bar_bg, sizeof p->bar_bg, BAR_BG);
	set_str(p->bar_fg, sizeof p->bar_fg, BAR_FG);
	set_str(p->img_bg, sizeof p->img_bg, IMG_BG);
	set_str(p->checker_bg, sizeof p->checker_bg, CHECKER_BG);
	set_str(p->checker_fg, sizeof p->checker_fg, CHECKER_FG);
	p->slideshow_delay = SLIDESHOW_DELAY;
	p->zoom_step = ZOOM_STEP;
	p->nbinds = 0;
	for (int i = 0; BINDS[i][0]; i++)
		apply(p, BINDS[i][0], BINDS[i][1]);

	if (xdg && *xdg)
		snprintf(path, sizeof path, "%s/nswiv/config", xdg);
	else if (home)
		snprintf(path, sizeof path, "%s/.config/nswiv/config", home);
	else
		return;
	f = fopen(path, "r");
	if (!f)
		return;
	while (fgets(line, sizeof line, f)) {
		char *key = line, *val, *end;

		while (*key == ' ' || *key == '\t')
			key++;
		if (*key == 0 || *key == '#' || *key == '\n' || *key == '\r')
			continue;
		val = key;
		while (*val && *val != ' ' && *val != '\t' && *val != '=')
			val++;
		if (*val)
			*val++ = 0;
		while (*val == ' ' || *val == '\t' || *val == '=')
			val++;
		strip_comment(val);
		end = val + strlen(val);
		while (end > val && (end[-1] == '\n' || end[-1] == '\r' ||
		                     end[-1] == ' ' || end[-1] == '\t'))
			*--end = 0;
		apply(p, key, val);
	}
	fclose(f);
}
