/* Feed a pointer to the same LVGL timers and callbacks used on the device. */
#include <assert.h>
#include <string.h>
#define HEADLESS_TEST
#define RUNTIME_DIR "./"
#define main device_main
#include <stdatomic.h>
#include <stdbool.h>
static atomic_int stop_requests;
static atomic_bool reject_answer;
static atomic_int play_requests;
static char *http_sync_req(const char *method, const char *path, const char *body)
{
	if (!strcmp(path, "/api/spotify/play")) {
		assert(!strcmp(body, "{\"uri\":\"spotify:track:test\",\"shuffle\":false}"));
		return strdup(play_requests++ ? "{\"ok\": true}" : "{\"ok\": false}");
	}
	if (!strcmp(path, "/api/ui/playlists"))
		return strdup("spotify:collection:tracks|Liked Songs|Collection\n");
	if (!strncmp(path, "/api/ui/tracks?", 15))
		return strdup("spotify:track:test|Test Song|Artist\n");
	if (body && strstr(body, "\"answer\""))
		return strdup(reject_answer ? "{\"ok\": false}" : "{\"ok\": true, \"correct\": false}");
	if (body && strstr(body, "\"stop\""))
		stop_requests++;
	if (!strcmp(method, "GET"))
		return strdup("DISCONNECTED\n");
	return strdup("{\"ok\": true}");
}
#include "main.c"
#undef main

static uint32_t now_ms;
static lv_indev_data_t pointer;
static uint32_t simulated_clock(void)
{
	return now_ms;
}
static void advance(unsigned ms)
{
	for (unsigned n = 0; n < ms; n += 20) {
		now_ms += 20;
		lv_timer_handler();
	}
}
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
	lv_display_flush_ready(d);
}
static void read_pointer(lv_indev_t *indev, lv_indev_data_t *data)
{
	data->state = pointer.state;
	data->point = pointer.point;
}
static void press(int x, int y, unsigned ms)
{
	pointer.point.x = x;
	pointer.point.y = y;
	pointer.state = LV_INDEV_STATE_PRESSED;
	advance(ms);
}
static void release(void)
{
	pointer.state = LV_INDEV_STATE_RELEASED;
	advance(120);
}
static void tap(int x, int y, enum view expected)
{
	press(x, y, 120);
	release();
	assert(view == expected);
}
static void fixture(const char *name, const char *text)
{
	FILE *fp = fopen(name, "w");
	assert(fp);
	fputs(text, fp);
	assert(!fclose(fp));
}
int main(void)
{
	char dir[] = "/tmp/clock-ui-XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir));
	fixture(UI_SETTINGS_FILE, "face=standby_bold\nweather_bg=0\n");
	fixture(UI_ALARMS_FILE,
		"1|1|7|0|Weekdays|spotify|Wake up|1|chime.wav|spotify:playlist:x|Morning|hard|65|30\n");
	fixture(UI_SOUNDS_FILE, "chime.wav\n");
	fixture(ALARM_FILE, "state=idle\n");
	fixture(FORECAST_FILE, "sunny|Today|28|12\n");
	static uint32_t buffers[2][PW * 60];
	lv_init();
	lv_tick_set_cb(simulated_clock);
	init_ha_icons();
	lv_display_t *d = lv_display_create(PW, PH);
	lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_buffers(d, buffers[0], buffers[1], sizeof buffers[0], LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(d, flush);
	setup_ui();
	lv_indev_t *touch = lv_indev_create();
	lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(touch, read_pointer);
	advance(120);
	tap(340, 180, QUICK);
	tap(650, 380, STYLE);
	tap(715, 42, SYSTEM);
	tap(416, 44, GALLERY);
	tap(82, 42, HOME);
	press(330, 180, 800);
	release();
	assert(view == GALLERY);
	tap(95, 47, HOME);
	press(150, 200, 120);
	for (int i = 1; i <= 6; i++)
		press(150 + i * 60, 200, 110);
	release();
	assert(!lv_obj_is_hidden(forecast_panel));
	tap(250, 310, HOME);
	assert(home_visible());
	tap(420, 120, QUICK);
	tap(154, 180, ALARMS);
	tap(355, 142, EDIT);
	tap(522, 415, LEVELS);
	tap(600, 176, EDIT);
	assert(!strcmp(draft.math, "easy"));
	tap(490, 181, SOUNDS);
	tap(635, 54, MUSIC);
	tap(420, 58, SEARCH);
	tap(75, 40, SOUNDS);
	tap(64, 30, EDIT);
	tap(78, 42, ALARMS);
	tap(80, 42, HOME);
	tap(340, 180, QUICK);
	tap(395, 180, MUSIC);
	for (int i = 0; i < 2; i++) {
		for (int tries = 0; !lv_obj_is_hidden(status_label) && tries < 200; tries++) {
			usleep(1000);
			responses();
		}
		assert(lv_obj_is_hidden(status_label));
		tap(300, 135, i == 0 ? TRACKS : ACTIONS);
	}
	for (int i = 0; i < 2; i++) {
		tap(200, 180, ACTIONS);
		const char *msg = i ? "Playing on Smart Clock" : "Spotify playback did not start";
		for (int tries = 0; strcmp(lv_label_get_text(toast_lbl), msg) && tries < 200; tries++) {
			usleep(1000);
			responses();
		}
		assert(play_requests == i + 1 && !strcmp(lv_label_get_text(toast_lbl), msg));
	}
	home();
	fixture(
	    ALARM_FILE,
	    "state=ringing\nlabel=Morning\nmath_idx=1\nmath_total=3\nmath_q=9 × 7 + 14\nsnoozes_left=1\n");
	poll_alarm();
	advance(120);
	tap(560, 400, HOME);
	assert(solving);
	tap(453, 60, HOME);
	assert(!strcmp(answer, "1"));
	tap(470, 412, HOME);
	assert(!*answer);
	for (int rejected = 0; rejected <= 1; rejected++) {
		reject_answer = rejected;
		tap(453, 60, HOME);
		tap(713, 413, HOME);
		for (int tries = 0; answer_pending && tries < 100; tries++) {
			usleep(1000);
			responses();
		}
		assert(!answer_pending);
		assert(!strcmp(answer, rejected ? "1" : ""));
		assert(!strcmp(lv_label_get_text(feedback),
			       rejected ? "Could not stop. Try again." : "Not quite. Try again."));
	}
	fixture(
	    ALARM_FILE,
	    "state=snoozed\nlabel=Morning\nmath_idx=0\nmath_total=3\nmath_q=9 × 7 + 14\nsnoozes_left=0\n");
	poll_alarm();
	advance(120);
	tap(420, 120, QUICK);
	tap(154, 180, HOME);
	assert(!lv_obj_is_hidden(ring_panel));
	tap(560, 400, HOME);
	assert(solving);
	fixture(
	    ALARM_FILE,
	    "state=snoozed\nlabel=Morning\nmath_idx=1\nmath_total=3\nmath_q=5 × 8 + 11\nsnoozes_left=0\n");
	poll_alarm();
	advance(120);
	assert(solving && problem_index == 1 && !lv_obj_is_hidden(ring_panel));
	fixture(ALARM_FILE, "state=ringing\nlabel=Morning\nmath_total=0\nsnoozes_left=-1\n");
	poll_alarm();
	advance(120);
	tap(708, 416, HOME);
	usleep(50000);
	assert(!stop_requests);
	press(83, 416, 100);
	press(381, 416, 100);
	press(710, 416, 100);
	release();
	usleep(50000);
	assert(stop_requests == 1);
	unlink(ALARM_FILE);
	unlink(UI_SETTINGS_FILE);
	unlink(UI_ALARMS_FILE);
	unlink(UI_SOUNDS_FILE);
	unlink(FORECAST_FILE);
	assert(!chdir("/") && !rmdir(dir));
	puts("Touch navigation, forecast swipe, editor and math keypad passed");
	return 0;
}
