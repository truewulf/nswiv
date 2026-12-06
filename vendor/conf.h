#ifndef NSWIV_CONF_H
#define NSWIV_CONF_H

#define MAX_BINDS 32

enum conf_action {
	CONF_ACT_NONE,
	CONF_ACT_QUIT,
	CONF_ACT_NEXT,
	CONF_ACT_PREV,
	CONF_ACT_ZOOM_IN,
	CONF_ACT_ZOOM_OUT,
	CONF_ACT_FIT,
	CONF_ACT_PAN_LEFT,
	CONF_ACT_PAN_DOWN,
	CONF_ACT_PAN_UP,
	CONF_ACT_PAN_RIGHT,
	CONF_ACT_FULLSCREEN,
	CONF_ACT_ROT_CCW,
	CONF_ACT_ROT_CW
};

struct binding {
	char key[32];
	int action;
};

struct prefs {
	char font[128];
	int font_size;
	int bar_mode;
	char bar_bg[64], bar_fg[64];
	char img_bg[64];
	char checker_bg[64], checker_fg[64];
	int slideshow_delay;
	double zoom_step;
	struct binding binds[MAX_BINDS];
	int nbinds;
};

void conf_load(struct prefs *p);

#endif
