#ifndef CLOCK_BRIGHTNESS_H
#define CLOCK_BRIGHTNESS_H

#include <stdio.h>

#ifndef RUNTIME_DIR
#define RUNTIME_DIR "/run/clock/"
#endif
#ifndef BACKLIGHT_LED
#define BACKLIGHT_LED "/sys/class/leds/lcd-backlight/brightness"
#endif

/* A missing override means Auto. Only autobright writes to the LED. */
#ifndef HARDWARE_DIR
#define HARDWARE_DIR RUNTIME_DIR
#endif
#define BRIGHTNESS_FILE HARDWARE_DIR "brightness"

static inline int brightness_override(void)
{
	FILE *f = fopen(BRIGHTNESS_FILE, "r");
	if (!f)
		return 0;
	int percent;
	char extra;
	int valid = fscanf(f, "%3d %c", &percent, &extra) == 1 && percent >= 1 && percent <= 100;
	fclose(f);
	return valid ? percent : 0;
}

/* Map 1–100% onto the full nonzero backlight range. */
static inline int brightness_level(int percent)
{
	return 1 + ((percent - 1) * 254 + 49) / 99;
}

static inline int brightness_percent(int level)
{
	return 1 + ((level - 1) * 99 + 127) / 254;
}

#endif
