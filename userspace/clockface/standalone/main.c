/* Standalone clock face. The daemon owns settings, alarms and media. */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "lvgl.h"
#include "src/libs/tjpgd/tjpgd.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SCREEN_W 800
#define SCREEN_H 480
#define DRAW_LINES 60

#ifndef RUNTIME_DIR
#define RUNTIME_DIR "/run/clock/app/"
#define HARDWARE_DIR "/run/clock/"
#else
#define HARDWARE_DIR RUNTIME_DIR
#endif
#define WEATHER_FILE RUNTIME_DIR "weather"
#define WEATHER_MAX_AGE (25 * 60)
#define FORECAST_FILE RUNTIME_DIR "forecast"
#define FORECAST_DAYS 5
#define FORECAST_MS 15000
#define TOUCH_DEV "/dev/input/event1"
#define MEDIA_FILE RUNTIME_DIR "media"
#define MEDIA_LINGER_S 25
#define ALARM_FILE RUNTIME_DIR "alarm"
#define ALARM_NEXT_FILE RUNTIME_DIR "alarm-next"
#define VOLUME_FILE HARDWARE_DIR "volume"
#define UI_SETTINGS_FILE RUNTIME_DIR "ui_settings.txt"
#define UI_ALARMS_FILE RUNTIME_DIR "ui_alarms.txt"
#define UI_SOUNDS_FILE RUNTIME_DIR "ui_sounds.txt"
#define VOLUME_MAX 100
#define VOLUME_SHOW_MS 2000
#define PANEL_IDLE_MS 60000

#define MAX_ALARMS 6
#define MAX_SOUNDS 64
#define MAX_SP_ITEMS 60

/* ---- Faces & Colors ------------------------------------------------------------------ */

enum face_id {
	FACE_STANDBY_BOLD = 0,
	FACE_STANDBY_NIGHT,
	FACE_WATCH_MODULAR,
	FACE_NUMERALS_DUO,
	FACE_WATCH_ANALOG,
	FACE_CLASSIC,
	FACE_FLOAT,
	FACE_FLIP,
	FACE_HORIZON,
	FACE_ORBIT,
	FACE_WORDS,
	FACE_NIXIE,
	N_FACES
};
static const struct {
	const char *id;
	const char *name;
} face_defs[N_FACES] = {
    {"standby_bold", "StandBy Bold"},
    {"standby_night", "StandBy Night"},
    {"watch_modular", "Watch Modular"},
    {"numerals_duo", "Numerals Duo"},
    {"watch_analog", "Watch Analog"},
    {"classic", "Classic Clean"},
    {"float", "Float"},
    {"flip", "Flip"},
    {"horizon", "Horizon"},
    {"orbit", "Orbit"},
    {"words", "Words"},
    {"nixie", "Nixie"},
};

static const struct {
	const char *hex_str;
	uint32_t hex;
} accent_defs[] = {
    {"#ff453a", 0xff453a}, {"#ff9f0a", 0xff9f0a}, {"#ffd60a", 0xffd60a}, {"#30d158", 0x30d158},
    {"#0a84ff", 0x0a84ff}, {"#bf5af2", 0xbf5af2}, {"#1db954", 0x1db954}, {"#ffffff", 0xffffff},
};
#define N_ACCENTS ((int)(sizeof(accent_defs) / sizeof(accent_defs[0])))

static enum face_id cur_face = FACE_STANDBY_BOLD;
static uint32_t cur_accent = 0xff453a;

static bool time_12h = true;
static char temp_unit[4] = "F";
static enum { STYLE_HA, STYLE_METEOCONS } icon_style = STYLE_HA;
static char cur_city[64] = "";
static char cur_ip[48] = "";
static bool sp_connected = false;
static char pair_code[12];

/* ---- Framebuffer & Touch ------------------------------------------------------------- */

static int fb_fd;
static struct fb_var_screeninfo var;
static struct fb_fix_screeninfo fix;
static unsigned char *fb;

static int touch_fd = -1;
static int touch_x, touch_y, touch_down, touch_tapped;

/* Fonts */
static lv_font_t *f_med, *f_small, *f_tiny;

/* Weather icons (embedded) */
#define METEOCON(sym, file)                                                                                  \
	extern const char sym[], sym##_end[];                                                                \
	__asm__(".section .rodata\n.global " #sym "\n.global " #sym "_end\n" #sym                            \
		":\n.incbin \"meteocons/" file ".json\"\n" #sym "_end:\n.byte 0\n.previous\n");
METEOCON(mc_clear_day, "clear-day")
METEOCON(mc_clear_night, "clear-night")
METEOCON(mc_partly_cloudy_day, "partly-cloudy-day")
METEOCON(mc_partly_cloudy_night, "partly-cloudy-night")
METEOCON(mc_cloudy, "cloudy")
METEOCON(mc_fog, "fog")
METEOCON(mc_hail, "hail")
METEOCON(mc_thunderstorms, "thunderstorms")
METEOCON(mc_thunderstorms_rain, "thunderstorms-rain")
METEOCON(mc_extreme_rain, "extreme-rain")
METEOCON(mc_rain, "rain")
METEOCON(mc_snow, "snow")
METEOCON(mc_sleet, "sleet")
METEOCON(mc_wind, "wind")
METEOCON(mc_code_orange, "code-orange")
METEOCON(mc_not_available, "not-available")

#define HA_ICON(sym, file)                                                                                   \
	extern const unsigned char ha_##sym##_s[], ha_##sym##_s_end[], ha_##sym##_l[], ha_##sym##_l_end[];   \
	__asm__(".section .rodata\n"                                                                         \
		".global ha_" #sym "_s\n.global ha_" #sym "_s_end\n"                                         \
		".global ha_" #sym "_l\n.global ha_" #sym "_l_end\n"                                         \
		"ha_" #sym "_s:\n.incbin \"ha-icons/" file "-56.png\"\n"                                     \
		"ha_" #sym "_s_end:\n"                                                                       \
		"ha_" #sym "_l:\n.incbin \"ha-icons/" file "-96.png\"\n"                                     \
		"ha_" #sym "_l_end:\n.previous\n");
HA_ICON(sunny, "sunny")
HA_ICON(clear_night, "clear-night")
HA_ICON(partlycloudy, "partlycloudy")
HA_ICON(partlycloudy_night, "partlycloudy-night")
HA_ICON(cloudy, "cloudy")
HA_ICON(fog, "fog")
HA_ICON(hail, "hail")
HA_ICON(lightning, "lightning")
HA_ICON(lightning_rainy, "lightning-rainy")
HA_ICON(pouring, "pouring")
HA_ICON(rainy, "rainy")
HA_ICON(snowy, "snowy")
HA_ICON(snowy_rainy, "snowy-rainy")
HA_ICON(windy, "windy")
HA_ICON(windy_variant, "windy-variant")
HA_ICON(exceptional, "exceptional")
#define HA_SMALL 56
#define HA_LARGE 96

#define ICON(cond, mc, ha)                                                                                   \
	{                                                                                                    \
		cond, mc, mc##_end, {ha_##ha##_s, ha_##ha##_l},                                              \
		{                                                                                            \
			ha_##ha##_s_end, ha_##ha##_l_end                                                     \
		}                                                                                            \
	}
static const struct {
	const char *condition, *lottie, *lottie_end;
	const unsigned char *png[2], *png_end[2];
} weather_icons[] = {
    ICON("sunny", mc_clear_day, sunny),
    ICON("clear-night", mc_clear_night, clear_night),
    ICON("partlycloudy", mc_partly_cloudy_day, partlycloudy),
    ICON("partlycloudy-night", mc_partly_cloudy_night, partlycloudy_night),
    ICON("cloudy", mc_cloudy, cloudy),
    ICON("fog", mc_fog, fog),
    ICON("hail", mc_hail, hail),
    ICON("lightning", mc_thunderstorms, lightning),
    ICON("lightning-rainy", mc_thunderstorms_rain, lightning_rainy),
    ICON("pouring", mc_extreme_rain, pouring),
    ICON("rainy", mc_rain, rainy),
    ICON("snowy", mc_snow, snowy),
    ICON("snowy-rainy", mc_sleet, snowy_rainy),
    ICON("windy", mc_wind, windy),
    ICON("windy-variant", mc_wind, windy_variant),
    ICON("exceptional", mc_code_orange, exceptional),
};
#define N_ICONS (sizeof(weather_icons) / sizeof(weather_icons[0]))
#define ICON_UNKNOWN N_ICONS
static lv_image_dsc_t ha_dsc[N_ICONS][2];

/* Cached weather text for all faces */
static char w_cond[32] = "";
static char w_text[96] = "";
static char next_alarm_disp[64] = "";
static char occurrence[24];
static char alarm_state[32] = "idle";
static char alarm_ring_label[64] = "";

#include "wx_engine.h"
#include "wx_scenes.h"
#include "faces_wild.h"
#ifndef ART_DIR
#define ART_DIR "/usr/local/share/clock/"
#endif
#define W_ 0xf5f5f7
#define G_ 0xaaaab3
#define AMB 0xff9f0a
#define GRN 0x30d158
#define CARD 0x1c1c1e
#define CARD2 0x2c2c2e
#define RED 0xff453a
static bool night_auto = true, night_manual, night, dark, california, motion = true, weather_bg = true;
static bool home_visible(void);
static void home(void), render_face(void), open_spotify(int picker), open_alarm_list(void);
static lv_obj_t *face, *page, *ring_panel, *mod_sp_lbl, *foot;
static char walltime[32], today[64], temperature[24], hi_lo[48];

static struct tm tm_now;
static char *http_job_body;
static int http_job_kind;
static unsigned http_epoch;
static pthread_mutex_t http_mu = PTHREAD_MUTEX_INITIALIZER;
static void url_encode(const char *src, char *dst, size_t dst_len)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;

	for (; *src && o + 4 < dst_len; src++) {
		unsigned char c = (unsigned char)*src;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			dst[o++] = (char)c;
		} else {
			dst[o++] = '%';
			dst[o++] = hex[c >> 4];
			dst[o++] = hex[c & 0xf];
		}
	}
	dst[o] = 0;
}

static void json_escape(const char *src, char *dst, size_t dst_len)
{
	size_t o = 0;
	for (; *src && o + 3 < dst_len; src++) {
		if (*src == '"' || *src == '\\') {
			dst[o++] = '\\';
			dst[o++] = *src;
		} else if ((unsigned char)*src >= 0x20) {
			dst[o++] = *src;
		}
	}
	dst[o] = 0;
}

#ifndef HEADLESS_TEST
static char *http_sync_req(const char *method, const char *path, const char *body)
{
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un sa;
	struct timeval tv = {.tv_sec = !strcmp(path, "/api/ui/wifi") ? 50 : 18};
	char req[4096];
	int req_len;
	size_t cap = 4096, len = 0;
	char *buf;
	ssize_t n;

	if (fd < 0)
		return NULL;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	strcpy(sa.sun_path, !strcmp(path, "/api/ui/wifi") ? HARDWARE_DIR "wifi.sock" : RUNTIME_DIR "api.sock");
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return NULL;
	}
	if (body) {
		req_len = snprintf(req, sizeof(req),
				   "%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n"
				   "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
				   method, path, strlen(body), body);
	} else {
		req_len =
		    snprintf(req, sizeof(req),
			     "%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n", method, path);
	}
	if (req_len < 0 || (size_t)req_len >= sizeof(req) || send(fd, req, req_len, 0) != req_len) {
		close(fd);
		return NULL;
	}
	buf = malloc(cap);
	if (!buf) {
		close(fd);
		return NULL;
	}
	while ((n = recv(fd, buf + len, cap - len - 1, 0)) > 0) {
		len += (size_t)n;
		if (cap - len < 1024) {
			char *nb;
			cap *= 2;
			if (cap > 256 * 1024)
				break;
			nb = realloc(buf, cap);
			if (!nb)
				break;
			buf = nb;
		}
	}
	close(fd);
	buf[len] = 0;
	{
		char *hdr_end = strstr(buf, "\r\n\r\n");
		if (hdr_end) {
			char *res = strdup(hdr_end + 4);
			free(buf);
			return res;
		}
	}
	free(buf);
	return NULL;
}

#endif

/* Serialize mutations in tap order. Only the LVGL thread may touch widgets. */
enum ack { SILENT, SAVE_ALARM, UPDATE_LIST, ANSWER, LIKE, ADD_TRACK, START_PLAY, REMOVE_ALARM };
struct mutation {
	char path[80], body[2048];
	enum ack what;
	bool ok, incorrect;
	struct mutation *next;
};
static struct mutation *outgoing[2], *finished;
static pthread_cond_t ready[2] = {PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER};
static void enqueue(struct mutation **head, struct mutation *m)
{
	while (*head)
		head = &(*head)->next;
	*head = m;
}
static void *post_thread(void *arg)
{
	int lane = (intptr_t)arg;
	for (;;) {
		pthread_mutex_lock(&http_mu);
		while (!outgoing[lane])
			pthread_cond_wait(&ready[lane], &http_mu);
		struct mutation *m = outgoing[lane];
		outgoing[lane] = m->next;
		m->next = NULL;
		pthread_mutex_unlock(&http_mu);
		char *res = http_sync_req("POST", m->path, m->body);
		m->incorrect = res && strstr(res, "\"correct\": false");
		m->ok = res && strstr(res, "\"ok\": true") && !m->incorrect;
		free(res);
		pthread_mutex_lock(&http_mu);
		enqueue(&finished, m);
		pthread_mutex_unlock(&http_mu);
	}
	return NULL;
}
static void post(const char *path, const char *body, enum ack what)
{
	struct mutation *m = calloc(1, sizeof *m);
	if (!m)
		return;
	snprintf(m->path, sizeof m->path, "%s", path);
	if (!strcmp(path, "/api/alarms/action"))
		snprintf(m->body, sizeof m->body, "{\"occurrence\":\"%s\",%s", occurrence, body + 1);
	else
		snprintf(m->body, sizeof m->body, "%s", body);
	m->what = what;
	pthread_mutex_lock(&http_mu);
	/* Snooze and Stop must not queue behind Spotify requests. */
	int lane = !strcmp(path, "/api/alarms/action");
	enqueue(&outgoing[lane], m);
	pthread_cond_signal(&ready[lane]);
	pthread_mutex_unlock(&http_mu);
}
static void http_post_async(const char *path, const char *body)
{
	post(path, body, SILENT);
}
struct request_arg {
	int kind;
	unsigned epoch;
	char path[512], body[320];
};
static void *request_thread(void *arg)
{
	struct request_arg *ga = arg;
	char *result = http_sync_req(*ga->body ? "POST" : "GET", ga->path, *ga->body ? ga->body : NULL);
	pthread_mutex_lock(&http_mu);
	if (ga->epoch == http_epoch) {
		free(http_job_body);
		http_job_body = result;
		http_job_kind = ga->kind;
	} else
		free(result);
	pthread_mutex_unlock(&http_mu);
	free(ga);
	return NULL;
}
static void cancel_page_request(void)
{
	pthread_mutex_lock(&http_mu);
	++http_epoch;
	free(http_job_body);
	http_job_body = NULL;
	http_job_kind = 0;
	pthread_mutex_unlock(&http_mu);
}
/* One active page request. Leaving a page discards its late response. */
static bool page_request(int kind, const char *path, const char *body)
{
	struct request_arg *ga = calloc(1, sizeof *ga);
	pthread_t th;
	if (!ga)
		return false;
	cancel_page_request();
	ga->kind = kind;
	ga->epoch = http_epoch;
	snprintf(ga->path, sizeof ga->path, "%s", path);
	if (body)
		snprintf(ga->body, sizeof ga->body, "%s", body);
	if (pthread_create(&th, NULL, request_thread, ga)) {
		free(ga);
		return false;
	}
	pthread_detach(th);
	return true;
}
static void http_get_async(int kind, const char *path)
{
	page_request(kind, path, NULL);
}
static uint32_t tick_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static uint32_t night_lut[256];
static void push_fb(int x1, int y1, int x2, int y2)
{
	for (int x = x1; x <= x2; x++) {
		uint32_t *row = (uint32_t *)(fb + (size_t)x * fix.line_length);
		for (int y = y2; y >= y1; y--) {
			uint32_t s = wx_work[y * PW + x];
			if (night && strcmp(alarm_state, "ringing"))
				s = night_lut[(77 * (s >> 16 & 255) + 150 * (s >> 8 & 255) +
					       29 * (s & 255)) >>
					      8];
			row[var.xres - 1 - y] =
			    0xff000000 | (s & 0xff00) | ((s >> 16) & 255) | ((s & 255) << 16);
		}
	}
}
static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
	int w = lv_area_get_width(a);
	for (int y = a->y1; y <= a->y2; y++)
		memcpy(wx_comp + y * PW + a->x1, px + (y - a->y1) * w * 4, w * 4);
	const lv_area_t digits = {12, 42, 787, 320};
	wx_on_flush(a->x1, a->y1, a->x2, a->y2, wx_scene == WX_RAIN ? &digits : NULL);
	push_fb(a->x1, a->y1, a->x2, a->y2);
	if (lv_display_flush_is_last(d)) {
		var.yoffset = 0;
		ioctl(fb_fd, FBIOPAN_DISPLAY, &var);
	}
	lv_display_flush_ready(d);
}
static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
	struct input_event ev[16];
	ssize_t n;
	int i, sx, sy;

	(void)indev;
	while ((n = read(touch_fd, ev, sizeof(ev))) > 0) {
		for (i = 0; i < n / (ssize_t)sizeof(ev[0]); i++) {
			if (ev[i].type == EV_ABS && ev[i].code == ABS_MT_POSITION_X)
				touch_x = ev[i].value;
			else if (ev[i].type == EV_ABS && ev[i].code == ABS_MT_POSITION_Y)
				touch_y = ev[i].value;
			else if (ev[i].type == EV_KEY && ev[i].code == BTN_TOUCH) {
				touch_down = ev[i].value;
				if (touch_down)
					touch_tapped = 1;
			}
		}
	}
	sx = touch_y;
	sy = SCREEN_H - 1 - touch_x;
	data->point.x = sx < 0 ? 0 : sx >= SCREEN_W ? SCREEN_W - 1 : sx;
	data->point.y = sy < 0 ? 0 : sy >= SCREEN_H ? SCREEN_H - 1 : sy;
	data->state = touch_down || touch_tapped ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
	touch_tapped = 0;
}

static void *read_file(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	void *data = NULL;
	long n;

	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0) {
		data = malloc((size_t)n);
		if (data && fread(data, 1, (size_t)n, f) != (size_t)n) {
			free(data);
			data = NULL;
		}
		*len = (size_t)n;
	}
	fclose(f);
	return data;
}

static bool file_changed(const char *path, struct timespec *last)
{
	struct stat st;
	if (stat(path, &st))
		return false;
	if (st.st_mtim.tv_sec == last->tv_sec && st.st_mtim.tv_nsec == last->tv_nsec)
		return false;
	*last = st.st_mtim;
	return true;
}

static void set_text_if(lv_obj_t *lbl, const char *text)
{
	if (lbl && strcmp(lv_label_get_text(lbl), text))
		lv_label_set_text(lbl, text);
}

static lv_obj_t *mk_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
	lv_obj_t *l = lv_label_create(parent);
	lv_label_set_text(l, "");
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
	return l;
}

static lv_obj_t *mk_panel(lv_obj_t *scr)
{
	lv_obj_t *p = lv_obj_create(scr);
	lv_obj_remove_style_all(p);
	lv_obj_set_size(p, SCREEN_W, SCREEN_H);
	lv_obj_set_style_bg_color(p, lv_color_hex(0x060608), 0);
	lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
	lv_obj_set_style_pad_all(p, 20, 0);
	lv_obj_set_clickable(p, true);
	lv_obj_set_hidden(p, true);
	return p;
}

static lv_obj_t *mk_pill_btn(lv_obj_t *parent, const char *text, int w, int h, uint32_t bg, uint32_t fg,
			     const lv_font_t *font, lv_event_cb_t cb, void *data)
{
	lv_obj_t *b = lv_obj_create(parent), *l;
	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, w, h);
	lv_obj_set_clickable(b, true);
	lv_obj_set_scrollable(b, false);
	lv_obj_set_style_radius(b, h / 2, 0);
	lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(b, lv_color_hex(0x484852), LV_STATE_PRESSED);
	if (cb)
		lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
	l = lv_label_create(b);
	lv_label_set_text(l, text);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(fg), 0);
	lv_obj_center(l);
	return b;
}

/* ---- Toast Notification -------------------------------------------------------------- */

static lv_obj_t *toast_box, *toast_lbl;
static lv_timer_t *toast_timer;

static void hide_toast_cb(lv_timer_t *t)
{
	(void)t;
	lv_obj_set_hidden(toast_box, true);
	lv_timer_pause(toast_timer);
}

static void show_toast(const char *msg)
{
	lv_label_set_text(toast_lbl, msg);
	lv_obj_set_hidden(toast_box, false);
	lv_obj_move_foreground(toast_box);
	lv_timer_reset(toast_timer);
	lv_timer_resume(toast_timer);
}

/* ---- Weather Icon Helpers ------------------------------------------------------------ */

static void init_ha_icons(void)
{
	size_t i;
	int l;
	for (i = 0; i < N_ICONS; i++) {
		for (l = 0; l < 2; l++) {
			lv_image_dsc_t *d = &ha_dsc[i][l];
			d->header.magic = LV_IMAGE_HEADER_MAGIC;
			d->header.cf = LV_COLOR_FORMAT_RAW_ALPHA;
			d->header.w = d->header.h = l ? HA_LARGE : HA_SMALL;
			d->data = weather_icons[i].png[l];
			d->data_size = weather_icons[i].png_end[l] - weather_icons[i].png[l];
		}
	}
}

static int find_icon_idx(const char *cond)
{
	int i;
	for (i = 0; i < (int)N_ICONS; i++)
		if (!strcmp(cond, weather_icons[i].condition))
			return i;
	return (int)N_ICONS - 1;
}

#include "widgets.h"

static lv_obj_t *forecast_panel, *fc_day[FORECAST_DAYS], *fc_icon[FORECAST_DAYS];
static lv_obj_t *fc_high[FORECAST_DAYS], *fc_low[FORECAST_DAYS], *fc_loading;
static lv_timer_t *forecast_timer;

static int load_forecast(void)
{
	char line[128], *f[4], *p;
	FILE *fp = fopen(FORECAST_FILE, "r");
	int n = 0, i;

	if (!fp)
		return 0;
	while (n < FORECAST_DAYS && fgets(line, sizeof(line), fp)) {
		line[strcspn(line, "\n")] = 0;
		for (i = 0, p = line; i < 4; i++) {
			f[i] = p;
			p += strcspn(p, "|");
			if (*p)
				*p++ = 0;
		}
		lv_image_set_src(fc_icon[n], &ha_dsc[find_icon_idx(f[0])][1]);
		lv_label_set_text(fc_day[n], f[1]);
		lv_label_set_text_fmt(fc_high[n], "%s°", f[2]);
		lv_label_set_text_fmt(fc_low[n], "%s%s", f[3], *f[3] ? "°" : "");
		n++;
	}
	fclose(fp);
	return n;
}

static void hide_forecast(lv_timer_t *t)
{
	(void)t;
	lv_obj_set_hidden(forecast_panel, true);
	lv_timer_pause(forecast_timer);
}

static void on_forecast_tap(lv_event_t *e)
{
	(void)e;
	hide_forecast(NULL);
}

static void open_forecast(void)
{
	int n = load_forecast(), i;
	lv_obj_set_hidden(fc_loading, n > 0);
	for (i = 0; i < FORECAST_DAYS; i++)
		lv_obj_set_hidden(lv_obj_get_parent(fc_day[i]), i >= n);
	lv_obj_set_hidden(forecast_panel, false);
	lv_obj_move_foreground(forecast_panel);
	lv_timer_reset(forecast_timer);
	lv_timer_resume(forecast_timer);
}

static void create_forecast_panel(lv_obj_t *scr)
{
	int i;
	forecast_panel = mk_panel(scr);
	lv_obj_set_flex_flow(forecast_panel, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(forecast_panel, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
			      LV_FLEX_ALIGN_CENTER);
	lv_obj_add_event_cb(forecast_panel, on_forecast_tap, LV_EVENT_SHORT_CLICKED, NULL);

	for (i = 0; i < FORECAST_DAYS; i++) {
		lv_obj_t *col = lv_obj_create(forecast_panel);
		lv_obj_remove_style_all(col);
		lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
		lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
		lv_obj_set_style_pad_row(col, 6, 0);
		lv_obj_set_clickable(col, false);
		fc_day[i] = mk_label(col, f_small, 0x9898a2);
		fc_icon[i] = lv_image_create(col);
		fc_high[i] = mk_label(col, f_small, 0xf5f5f7);
		fc_low[i] = mk_label(col, f_small, 0x70707a);
	}
	fc_loading = mk_label(forecast_panel, f_small, 0x808088);
	lv_label_set_text(fc_loading, "Waiting for weather · Check Wi-Fi and location");
	lv_obj_set_floating(fc_loading, true);
	lv_obj_center(fc_loading);
	lv_obj_set_hidden(fc_loading, true);

	forecast_timer = lv_timer_create(hide_forecast, FORECAST_MS, NULL);
	lv_timer_pause(forecast_timer);
}

/* ---- Now Playing & Cover Art --------------------------------------------------------- */

#define COVER_SIZE 300

static struct {
	char state[16], title[160], artist[160], album[160], cover[128];
	long duration, position, position_at;
} media;

static lv_obj_t *np_panel, *np_cover, *np_title, *np_artist, *np_bar, *np_elapsed, *np_total;
static lv_obj_t *np_play, *np_time, *np_pill, *np_pill_text;

static time_t np_inactive_since;

struct jpeg_src {
	FILE *f;
	uint8_t *rgb;
	unsigned w;
};

static size_t jpeg_in(JDEC *jd, uint8_t *buf, size_t len)
{
	struct jpeg_src *src = jd->device;
	if (!buf)
		return fseek(src->f, (long)len, SEEK_CUR) ? 0 : len;
	return fread(buf, 1, len, src->f);
}

static int jpeg_out(JDEC *jd, void *bitmap, JRECT *r)
{
	struct jpeg_src *src = jd->device;
	unsigned w = r->right - r->left + 1, y;
	for (y = r->top; y <= r->bottom; y++)
		memcpy(src->rgb + ((size_t)y * src->w + r->left) * 3,
		       (uint8_t *)bitmap + (size_t)(y - r->top) * w * 3, w * 3);
	return 1;
}

static int decode_cover(const char *path, uint32_t *out)
{
	static uint8_t pool[16384];
	struct jpeg_src src = {0};
	JDEC jd;
	unsigned x, y, iw, ih;
	int ret = -1;

	if (!(src.f = fopen(path, "rb")))
		return -1;
	if (jd_prepare(&jd, jpeg_in, pool, sizeof(pool), &src) != JDR_OK)
		goto out;
	iw = jd.width;
	ih = jd.height;
	src.w = iw;
	if (!iw || !ih || iw > 2048 || ih > 2048)
		goto out;
	if (!(src.rgb = malloc((size_t)iw * ih * 3)))
		goto out;
	if (jd_decomp(&jd, jpeg_out, 0) != JDR_OK)
		goto out;
	for (y = 0; y < COVER_SIZE; y++) {
		unsigned y0 = y * ih / COVER_SIZE, y1 = (y + 1) * ih / COVER_SIZE;
		if (y1 <= y0)
			y1 = y0 + 1;
		for (x = 0; x < COVER_SIZE; x++) {
			unsigned x0 = x * iw / COVER_SIZE, x1 = (x + 1) * iw / COVER_SIZE;
			unsigned r = 0, g = 0, b = 0, n, xx, yy;
			if (x1 <= x0)
				x1 = x0 + 1;
			n = (x1 - x0) * (y1 - y0);
			for (yy = y0; yy < y1; yy++) {
				const uint8_t *p = src.rgb + ((size_t)yy * iw + x0) * 3;
				for (xx = x0; xx < x1; xx++, p += 3) {
					r += p[0];
					g += p[1];
					b += p[2];
				}
			}
			out[y * COVER_SIZE + x] = 0xff000000 | (b / n) << 16 | (g / n) << 8 | (r / n);
		}
	}
	ret = 0;
out:
	free(src.rgb);
	fclose(src.f);
	return ret;
}

static void set_cover(const char *path)
{
	static uint32_t *buf[2];
	static lv_image_dsc_t dsc[2];
	static int cur;

	for (int i = 0; i < 2; i++)
		if (!buf[i])
			buf[i] = malloc(COVER_SIZE * COVER_SIZE * 4);
	if (!*path || !buf[0] || !buf[1]) {
		lv_image_set_src(np_cover, NULL);
		return;
	}
	cur = !cur;
	if (decode_cover(path, buf[cur])) {
		lv_image_set_src(np_cover, NULL);
		return;
	}
	dsc[cur].header.magic = LV_IMAGE_HEADER_MAGIC;
	dsc[cur].header.cf = LV_COLOR_FORMAT_XRGB8888;
	dsc[cur].header.w = dsc[cur].header.h = COVER_SIZE;
	dsc[cur].header.stride = COVER_SIZE * 4;
	dsc[cur].data = (const uint8_t *)buf[cur];
	dsc[cur].data_size = COVER_SIZE * COVER_SIZE * 4;
	lv_image_set_src(np_cover, &dsc[cur]);
}

static bool media_active(void)
{
	return !strcmp(media.state, "playing") || !strcmp(media.state, "paused");
}

static void open_now_playing_force(void);
static void on_mod_sp_tap(lv_event_t *e)
{
	(void)e;
	if (media_active())
		open_now_playing_force();
	else
		open_spotify(0);
}

static void on_media_btn(lv_event_t *e)
{
	const char *cmd = lv_event_get_user_data(e);
	char body[64];
	snprintf(body, sizeof(body), "{\"cmd\":\"%s\"}", cmd);
	http_post_async("/api/spotify/control", body);
	if (!strcmp(cmd, "play_pause"))
		lv_label_set_text(np_play,
				  !strcmp(media.state, "playing") ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE);
}

static void on_np_close(lv_event_t *e)
{
	(void)e;

	lv_obj_set_hidden(np_panel, true);
	home();
}

static void on_np_open_sp(lv_event_t *e)
{
	(void)e;

	lv_obj_set_hidden(np_panel, true);
	open_spotify(0);
}

static void open_now_playing_force(void)
{

	lv_obj_set_hidden(forecast_panel, true);
	lv_obj_set_hidden(np_panel, false);
	lv_obj_move_foreground(np_panel);
}

static void on_pill_tap(lv_event_t *e)
{
	(void)e;
	home();
	open_now_playing_force();
}

static void create_now_playing(lv_obj_t *scr)
{
	lv_obj_t *col, *row;

	np_panel = mk_panel(scr);
	lv_obj_set_style_pad_all(np_panel, 0, 0);

	np_cover = lv_image_create(np_panel);
	lv_obj_set_size(np_cover, COVER_SIZE, COVER_SIZE);
	lv_obj_align(np_cover, LV_ALIGN_LEFT_MID, 36, 10);
	lv_obj_set_style_radius(np_cover, 20, 0);
	lv_obj_set_style_clip_corner(np_cover, true, 0);
	lv_obj_set_style_bg_color(np_cover, lv_color_hex(0x1c1c22), 0);
	lv_obj_set_style_bg_opa(np_cover, LV_OPA_COVER, 0);
	lv_obj_set_clickable(np_cover, true);
	lv_obj_add_event_cb(np_cover, on_np_close, LV_EVENT_CLICKED, NULL);

	/* Top bar inside Now Playing */
	mk_pill_btn(np_panel, LV_SYMBOL_LEFT " Clock", 136, 48, 0x1c1c24, 0xe8e8f0, f_tiny, on_np_close,
		    NULL);
	lv_obj_align(lv_obj_get_child(np_panel, 1), LV_ALIGN_TOP_LEFT, 36, 18);

	mk_pill_btn(np_panel, LV_SYMBOL_LIST " Library", 154, 48, 0x152c1c, 0x1db954, f_tiny, on_np_open_sp,
		    NULL);
	lv_obj_align(lv_obj_get_child(np_panel, 2), LV_ALIGN_TOP_LEFT, 184, 18);

	np_time = mk_label(np_panel, f_small, 0x8e8e93);
	lv_obj_align(np_time, LV_ALIGN_TOP_RIGHT, -36, 22);

	col = lv_obj_create(np_panel);
	lv_obj_remove_style_all(col);
	lv_obj_set_size(col, 404, LV_SIZE_CONTENT);
	lv_obj_align(col, LV_ALIGN_TOP_LEFT, 364, 98);
	lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(col, 8, 0);

	np_title = mk_label(col, f_med, 0xf5f5f7);
	lv_obj_set_size(np_title, LV_PCT(100), 2 * lv_font_get_line_height(f_med));
	lv_label_set_long_mode(np_title, LV_LABEL_LONG_MODE_DOTS);

	np_artist = mk_label(col, f_small, 0x9898a2);
	lv_obj_set_size(np_artist, LV_PCT(100), lv_font_get_line_height(f_small));
	lv_label_set_long_mode(np_artist, LV_LABEL_LONG_MODE_DOTS);

	np_bar = lv_bar_create(col);
	lv_obj_set_size(np_bar, LV_PCT(100), 8);
	lv_obj_set_style_margin_top(np_bar, 24, 0);
	lv_obj_set_style_bg_color(np_bar, lv_color_hex(0x32323c), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(np_bar, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_bg_color(np_bar, lv_color_hex(0x1db954), LV_PART_INDICATOR);
	lv_obj_set_style_radius(np_bar, 4, LV_PART_MAIN);
	lv_obj_set_style_radius(np_bar, 4, LV_PART_INDICATOR);

	row = lv_obj_create(col);
	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
	np_elapsed = mk_label(row, f_tiny, 0x767682);
	lv_obj_align(np_elapsed, LV_ALIGN_LEFT_MID, 0, 0);
	np_total = mk_label(row, f_tiny, 0x767682);
	lv_obj_align(np_total, LV_ALIGN_RIGHT_MID, 0, 0);

	row = lv_obj_create(col);
	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_style_margin_top(row, 22, 0);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

	mk_pill_btn(row, LV_SYMBOL_PREV, 96, 80, 0x1c1c24, 0xf5f5f7, &lv_font_montserrat_48, on_media_btn,
		    "previous");
	{
		lv_obj_t *pb = mk_pill_btn(row, LV_SYMBOL_PLAY, 110, 84, 0x1db954, 0x000000,
					   &lv_font_montserrat_48, on_media_btn, "play_pause");
		np_play = lv_obj_get_child(pb, 0);
	}
	mk_pill_btn(row, LV_SYMBOL_NEXT, 96, 80, 0x1c1c24, 0xf5f5f7, &lv_font_montserrat_48, on_media_btn,
		    "next");

	/* Mini Now Playing pill on clock screen */
	np_pill = lv_obj_create(scr);
	lv_obj_set_scrollable(np_pill, false);
	lv_obj_remove_style_all(np_pill);
	lv_obj_set_size(np_pill, 752, 76);
	lv_obj_align(np_pill, LV_ALIGN_BOTTOM_MID, 0, -16);
	lv_obj_set_style_bg_color(np_pill, lv_color_hex(0x16241a), 0);
	lv_obj_set_style_bg_opa(np_pill, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(np_pill, 1, 0);
	lv_obj_set_style_border_color(np_pill, lv_color_hex(0x224d30), 0);
	lv_obj_set_style_radius(np_pill, 24, 0);
	lv_obj_set_style_pad_hor(np_pill, 20, 0);
	lv_obj_set_style_pad_column(np_pill, 12, 0);
	lv_obj_set_flex_flow(np_pill, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(np_pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_clickable(np_pill, true);
	lv_obj_add_event_cb(np_pill, on_pill_tap, LV_EVENT_CLICKED, NULL);
	lv_obj_set_hidden(np_pill, true);
	{
		lv_obj_t *ico = mk_label(np_pill, &lv_font_montserrat_28, 0x1db954);
		lv_label_set_text(ico, LV_SYMBOL_AUDIO);
	}
	np_pill_text = mk_label(np_pill, f_tiny, 0xe8f5ec);
	lv_obj_set_style_max_width(np_pill_text, 480, 0);
	lv_label_set_long_mode(np_pill_text, LV_LABEL_LONG_MODE_DOTS);
}

/* ---- Alarms Data, Ringing Overlay & On-Device Editor --------------------------------- */

/* ---- Volume HUD ---------------------------------------------------------------------- */

static lv_obj_t *vol_panel, *vol_icon, *vol_bar;
static lv_timer_t *vol_hide_timer;

static void hide_volume(lv_timer_t *t)
{
	(void)t;
	lv_obj_set_hidden(vol_panel, true);
	lv_timer_pause(vol_hide_timer);
}

static void check_volume(lv_timer_t *t)
{
	static struct timespec last;
	static bool started;
	FILE *f;
	int level = -1;
	(void)t;

	if (!file_changed(VOLUME_FILE, &last))
		return;
	if (!started) {
		started = true;
		return;
	}
	if ((f = fopen(VOLUME_FILE, "r"))) {
		if (fscanf(f, "%d", &level) != 1)
			level = -1;
		fclose(f);
	}
	if (level < 0 || !strcmp(alarm_state, "ringing"))
		return;
	lv_bar_set_value(vol_bar, level, LV_ANIM_OFF);
	lv_label_set_text(vol_icon, level == 0	 ? LV_SYMBOL_MUTE
				    : level < 50 ? LV_SYMBOL_VOLUME_MID
						 : LV_SYMBOL_VOLUME_MAX);
	lv_obj_set_hidden(vol_panel, false);
	lv_obj_move_foreground(vol_panel);
	lv_timer_reset(vol_hide_timer);
	lv_timer_resume(vol_hide_timer);
}

static void create_volume_hud(lv_obj_t *scr)
{
	vol_panel = lv_obj_create(scr);
	lv_obj_remove_style_all(vol_panel);
	lv_obj_set_size(vol_panel, 500, 80);
	lv_obj_align(vol_panel, LV_ALIGN_BOTTOM_MID, 0, -28);
	lv_obj_set_style_bg_color(vol_panel, lv_color_hex(0x181820), 0);
	lv_obj_set_style_bg_opa(vol_panel, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(vol_panel, 40, 0);
	lv_obj_set_style_pad_hor(vol_panel, 28, 0);
	lv_obj_set_style_pad_column(vol_panel, 20, 0);
	lv_obj_set_flex_flow(vol_panel, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(vol_panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_hidden(vol_panel, true);

	vol_icon = mk_label(vol_panel, &lv_font_montserrat_28, 0xf5f5f7);
	lv_obj_set_width(vol_icon, 36);
	vol_bar = lv_bar_create(vol_panel);
	lv_obj_set_flex_grow(vol_bar, 1);
	lv_obj_set_height(vol_bar, 12);
	lv_bar_set_range(vol_bar, 0, VOLUME_MAX);
	lv_obj_set_style_bg_color(vol_bar, lv_color_hex(0x3a3a46), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(vol_bar, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_bg_color(vol_bar, lv_color_hex(0xf5f5f7), LV_PART_INDICATOR);
	lv_obj_set_style_radius(vol_bar, 6, LV_PART_MAIN);
	lv_obj_set_style_radius(vol_bar, 6, LV_PART_INDICATOR);

	vol_hide_timer = lv_timer_create(hide_volume, VOLUME_SHOW_MS, NULL);
	lv_timer_pause(vol_hide_timer);
	check_volume(NULL);
	lv_timer_create(check_volume, 100, NULL);
}

#include "panels.h"
#include "music.h"
#include "faces.h"
static void poll_media_cb(lv_timer_t *t)
{
	static struct timespec last;
	static struct timespec cover_time;
	FILE *f;
	char line[256], *v;
	(void)t;

	if (file_changed(MEDIA_FILE, &last) && (f = fopen(MEDIA_FILE, "r"))) {
		media.state[0] = media.title[0] = media.artist[0] = media.album[0] = media.cover[0] = 0;
		media.duration = 0;
		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (!(v = strchr(line, '=')))
				continue;
			*v++ = 0;
			if (!strcmp(line, "state"))
				snprintf(media.state, sizeof(media.state), "%s", v);
			else if (!strcmp(line, "title"))
				snprintf(media.title, sizeof(media.title), "%s", v);
			else if (!strcmp(line, "artist"))
				snprintf(media.artist, sizeof(media.artist), "%s", v);
			else if (!strcmp(line, "album"))
				snprintf(media.album, sizeof(media.album), "%s", v);
			else if (!strcmp(line, "cover"))
				snprintf(media.cover, sizeof(media.cover), "%s", v);
			else if (!strcmp(line, "duration"))
				media.duration = atol(v);
			else if (!strcmp(line, "position") && *v)
				media.position = atol(v);
			else if (!strcmp(line, "position_at") && *v)
				media.position_at = atol(v);
		}
		fclose(f);

		set_text_if(np_title, media.title);
		set_text_if(np_artist, media.artist);
		{
			char pill[340];
			snprintf(pill, sizeof(pill), *media.artist ? "%s  ·  %s" : "%s", media.title,
				 media.artist);
			set_text_if(np_pill_text, pill);
			set_text_if(mod_sp_lbl, media_active()
						    ? pill
						    : (sp_connected ? "Browse Spotify" : "Connect Spotify"));
		}
		set_text_if(np_play, !strcmp(media.state, "playing") ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
		if (!*media.cover || file_changed(media.cover, &cover_time))
			set_cover(media.cover);
	}
	if (media_active())
		np_inactive_since = 0;
	else if (!lv_obj_is_hidden(np_panel)) {
		if (!np_inactive_since)
			np_inactive_since = time(NULL);
		else if (time(NULL) - np_inactive_since >= MEDIA_LINGER_S)
			lv_obj_set_hidden(np_panel, true);
	}

	if (!lv_obj_is_hidden(np_panel)) {
		long pos = media.position;
		char buf[32];
		if (!strcmp(media.state, "playing") && media.position_at > 0)
			pos += time(NULL) - media.position_at;
		if (media.duration > 0 && pos > media.duration)
			pos = media.duration;
		if (pos < 0)
			pos = 0;
		lv_bar_set_range(np_bar, 0, media.duration > 0 ? media.duration : 1);
		lv_bar_set_value(np_bar, media.duration > 0 ? pos : 0, LV_ANIM_OFF);
		snprintf(buf, sizeof(buf), "%ld:%02ld", pos / 60, pos % 60);
		set_text_if(np_elapsed, media.duration > 0 ? buf : "");
		snprintf(buf, sizeof(buf), "%ld:%02ld", media.duration / 60, media.duration % 60);
		set_text_if(np_total, media.duration > 0 ? buf : "");
	}

	{
		bool show_pill = media_active() && home_visible() && cur_face != FACE_WATCH_MODULAR &&
				 cur_face != FACE_WATCH_ANALOG && cur_face != FACE_ORBIT &&
				 cur_face != FACE_NIXIE && cur_face != FACE_WORDS &&
				 cur_face != FACE_STANDBY_NIGHT;
		if (foot)
			lv_obj_set_hidden(foot, show_pill);
		lv_obj_set_hidden(np_pill, !show_pill);
	}
}

#include "runtime.h"
int main(int argc, char **argv)
{
	static uint32_t draw_buf[2][SCREEN_W * DRAW_LINES];
	lv_display_t *disp;
	signal(SIGPIPE, SIG_IGN);
	fb_fd = open("/dev/fb0", O_RDWR);
	if (fb_fd < 0 || ioctl(fb_fd, FBIOGET_VSCREENINFO, &var) || ioctl(fb_fd, FBIOGET_FSCREENINFO, &fix)) {
		perror("/dev/fb0");
		return 1;
	}
	fb = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
	if (fb == MAP_FAILED) {
		perror("mmap /dev/fb0");
		return 1;
	}

	lv_init();
	lv_tick_set_cb(tick_ms);
	init_ha_icons();

	disp = lv_display_create(SCREEN_W, SCREEN_H);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(disp, draw_buf[0], draw_buf[1], sizeof(draw_buf[0]),
			       LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, flush_cb);

	setup_ui();
	touch_fd = open(TOUCH_DEV, O_RDONLY | O_NONBLOCK);
	if (touch_fd >= 0) {
		lv_indev_t *touch = lv_indev_create();
		lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
		lv_indev_set_read_cb(touch, touch_read_cb);
	}

	for (;;) {
		uint32_t idle = lv_timer_handler();
		usleep((idle > 100 ? 100 : idle) * 1000);
	}
}
