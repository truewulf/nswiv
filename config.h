#include <stddef.h>

#ifndef NSWIV_CONFIG_H
#define NSWIV_CONFIG_H

static const char *BAR_FONT = "JetBrains Mono";
static const int BAR_FONT_SIZE = 16;
static const int BAR_MODE = 1;

static const char *BAR_BG = "#000000";
static const char *BAR_FG = "#ffffff";

static const char *IMG_BG = "#000000";
static const char *CHECKER_BG = "#999999";
static const char *CHECKER_FG = "#666666";

static const int SLIDESHOW_DELAY = 5;
static const double ZOOM_STEP = 1.25;

static const char *BINDS[][2] = {
	{ "quit", "q" },
	{ "next", "n" },
	{ "prev", "p" },
	{ "zoom_in", "+, =" },
	{ "zoom_out", "-" },
	{ "fit", "w" },
	{ "pan_left", "h" },
	{ "pan_down", "j" },
	{ "pan_up", "k" },
	{ "pan_right", "l" },
	{ "fullscreen", "f" },
	{ "rotate_ccw", "<" },
	{ "rotate_cw", ">" },
	{ NULL, NULL }
};

#endif
