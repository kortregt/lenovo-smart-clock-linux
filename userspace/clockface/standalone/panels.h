#include "../../brightness.h"

struct alarm_rec {
	int id;
	bool enabled;
	int hour, minute;
	char days[32];
	char source_type[16];
	char source_disp[256];
	bool daily_shuffle;
	char sound_file[128];
	char spotify_uri[160];
	char label[128], math[12];
	int volume;
};

static struct alarm_rec al_recs[MAX_ALARMS];
static int n_alarms = 0;
static char sound_files[MAX_SOUNDS][128];
static int n_sounds = 0;

static const char *const day_opts[] = {"Every day", "Weekdays", "Weekends", "Once"};
#define N_DAY_OPTS 4
static void fmt_hm_str(char *out, size_t len, int h, int m)
{
	if (time_12h)
		snprintf(out, len, "%d:%02d %s", (h % 12) ? (h % 12) : 12, m, h < 12 ? "AM" : "PM");
	else
		snprintf(out, len, "%02d:%02d", h, m);
}

static void load_sounds_file(void)
{
	FILE *f = fopen(UI_SOUNDS_FILE, "r");
	char line[128];
	n_sounds = 0;
	if (!f)
		return;
	while (n_sounds < MAX_SOUNDS && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (*line)
			snprintf(sound_files[n_sounds++], sizeof(sound_files[0]), "%s", line);
	}
	fclose(f);
}

static void load_alarms_file(void)
{
	FILE *f = fopen(UI_ALARMS_FILE, "r");
	char line[1536];
	n_alarms = 0;
	if (!f)
		return;
	while (n_alarms < MAX_ALARMS && fgets(line, sizeof(line), f)) {
		char *fields[14] = {0}, *p = line;
		int i;
		line[strcspn(line, "\r\n")] = 0;
		if (!*line)
			continue;
		for (i = 0; i < 14; i++) {
			fields[i] = p;
			p += strcspn(p, "|");
			if (*p)
				*p++ = 0;
		}
		struct alarm_rec *a = &al_recs[n_alarms++];
		memset(a, 0, sizeof(*a));
		a->id = atoi(fields[0]);
		a->enabled = atoi(fields[1]) != 0;
		a->hour = atoi(fields[2]);
		a->minute = atoi(fields[3]);
		snprintf(a->days, sizeof(a->days), "%s", fields[4]);
		snprintf(a->source_type, sizeof(a->source_type), "%s", fields[5]);
		snprintf(a->source_disp, sizeof(a->source_disp), "%s", fields[6]);
		a->daily_shuffle = atoi(fields[7]) != 0;
		snprintf(a->sound_file, sizeof(a->sound_file), "%s", fields[8]);
		snprintf(a->spotify_uri, sizeof(a->spotify_uri), "%s", fields[9]);
		snprintf(a->label, sizeof(a->label), "%s", fields[10]);
		snprintf(a->math, sizeof a->math, "%s", *fields[11] ? fields[11] : "off");
		a->volume = atoi(fields[12]);
	}
	fclose(f);
}

static lv_obj_t *mk_roller(lv_obj_t *parent, const char *opts, bool inf, int w, const lv_font_t *f)
{
	lv_obj_t *r = lv_roller_create(parent);
	lv_roller_set_options(r, opts, inf ? LV_ROLLER_MODE_INFINITE : LV_ROLLER_MODE_NORMAL);
	lv_obj_set_width(r, w);
	lv_obj_set_style_text_font(r, f, 0);
	lv_obj_set_style_text_color(r, lv_color_hex(0x50505a), 0);
	lv_obj_set_style_bg_color(r, lv_color_hex(0x060608), 0);
	lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(r, 0, 0);
	lv_obj_set_style_bg_color(r, lv_color_hex(0x1e1e26), LV_PART_SELECTED);
	lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_SELECTED);
	lv_obj_set_style_text_color(r, lv_color_hex(0xf5f5f7), LV_PART_SELECTED);
	lv_obj_set_style_text_font(r, f, LV_PART_SELECTED);
	lv_obj_set_style_radius(r, 14, LV_PART_SELECTED);
	lv_roller_set_visible_row_count(r, 3);
	return r;
}

enum view {
	HOME,
	QUICK,
	BRIGHTNESS,
	GALLERY,
	STYLE,
	SYSTEM,
	WIFI,
	WIFI_INPUT,
	WIFI_JOIN,
	ALARMS,
	EDIT,
	LEVELS,
	SOUNDS,
	REPEAT,
	MUSIC,
	TRACKS,
	SEARCH,
	ACTIONS,
	ADD_TO,
	TARGET,
	PRIVACY,
	PIN_ENTRY
};
static enum view view = HOME;
static struct alarm_rec draft;
static lv_obj_t *hours, *minutes, *ampm, *volume;
static bool editor_12h, saving;
static void edit_alarm(void), sounds(void), settings(int tab), begin_edit(int idx);
static bool home_visible(void)
{
	return view == HOME && lv_obj_is_hidden(ring_panel) && lv_obj_is_hidden(np_panel) &&
	       lv_obj_is_hidden(forecast_panel);
}
static void clear_pin(void);
static void home(void)
{
	clear_pin();
	if (view == WIFI_INPUT)
		lv_obj_clean(page);
	view = HOME;
	cancel_page_request();
	lv_obj_set_hidden(page, true);
	lv_obj_set_hidden(np_panel, true);
	hide_forecast(NULL);
}
static void screen(enum view v)
{
	clear_pin();
	cancel_page_request();
	view = v;
	lv_obj_clean(page);
	lv_obj_set_style_bg_opa(page, v == BRIGHTNESS ? LV_OPA_40 : LV_OPA_COVER, 0);
	lv_obj_set_hidden(page, false);
	lv_obj_move_foreground(page);
}
static void close_page(lv_event_t *e)
{
	home();
}
static void header(const char *back, lv_event_cb_t cb, const char *heading)
{
	button(page, 20, 10, 152, 64, back, CARD, AMB, cb, 0);
	text_at(page, semi(32), W_, heading, LV_ALIGN_TOP_MID, 0, 22);
}
static void pick_settings(lv_event_t *e)
{
	settings(user_id(e));
}
#include "wifi.h"
#include "security.h"
static void change_setting(lv_event_t *e)
{
	int k = user_id(e);
	char body[96];
	const char *keys[] = {"weather_bg", "clock_anim",  "night_mode_auto", "icon_style",
			      "numerals",   "time_format", "temp_unit"};
	const char *val[] = {weather_bg ? "false" : "true",
			     motion ? "false" : "true",
			     night_auto ? "false" : "true",
			     icon_style == STYLE_HA ? "\"meteocons\"" : "\"ha\"",
			     california ? "\"arabic\"" : "\"california\"",
			     time_12h ? "24" : "12",
			     *temp_unit == 'F' ? "\"C\"" : "\"F\""};
	if (k >= 20)
		snprintf(body, sizeof body, "{\"accent\":\"%s\"}", accent_defs[k - 20].hex_str);
	else
		snprintf(body, sizeof body, "{\"%s\":%s}", keys[k], val[k]);
	http_post_async("/api/settings", body);
}
static void choose_face(lv_event_t *e)
{
	char b[96];
	snprintf(b, sizeof b, "{\"face\":\"%s\"}", face_defs[user_id(e)].id);
	http_post_async("/api/settings", b);
	home();
}
static void thumbnail(lv_obj_t *p, int id, int x, int y)
{
	char path[256];
	snprintf(path, sizeof path, "A:" ART_DIR "thumbs/%s.png", face_defs[id].id);
	lv_obj_t *i = lv_image_create(p);
	lv_image_set_src(i, path);
	lv_obj_set_pos(i, x, y);
	lv_obj_set_clickable(i, false);
}
static bool supports_weather(void)
{
	return cur_face != FACE_STANDBY_NIGHT && (cur_face <= FACE_FLOAT || cur_face == FACE_HORIZON);
}
static void settings(int tab)
{
	screen(tab);
	button(page, 20, 10, 146, 64, LV_SYMBOL_LEFT " Clock", CARD, AMB, close_page, 0);
	const char *tabs[] = {"Faces", "Style", "System"};
	for (int i = 0; i < 3; i++)
		button(page, 348 + i * 144, 10, 140, 64, tabs[i], tab == GALLERY + i ? 0x545458 : CARD, W_,
		       pick_settings, GALLERY + i);
	if (tab == GALLERY) {
		const int order[] = {FACE_FLIP,		 FACE_HORIZON,	    FACE_ORBIT,	  FACE_WORDS,
				     FACE_NIXIE,	 FACE_STANDBY_BOLD, FACE_FLOAT,	  FACE_NUMERALS_DUO,
				     FACE_WATCH_MODULAR, FACE_WATCH_ANALOG, FACE_CLASSIC, FACE_STANDBY_NIGHT};
		const char *names[] = {"Flip",	"Horizon", "Orbit",   "Words",	"Nixie",   "Bold",
				       "Float", "Duo",	   "Modular", "Analog", "Classic", "Night"};
		for (int i = 0; i < N_FACES; i++) {
			int id = order[i];
			lv_obj_t *o = box(page, 30 + (i % 4) * 193, 88 + (i / 4) * 129, 160, 96, CARD, 14);
			bind_click(o, choose_face, id);
			thumbnail(o, id, 0, 0);
			if (cur_face == id)
				outline(o, AMB);
			text_at(page, semi(21), cur_face == id ? AMB : W_, names[i], LV_ALIGN_TOP_MID,
				-290 + (i % 4) * 193, 188 + i / 4 * 129);
		}
	} else if (tab == STYLE) {
		const char *names[] = {"Weather scene", "Clock motion", "Auto night", "Weather icons",
				       "Numerals",	"Time",		"Temperature"};
		const char *desc[] = {supports_weather() ? "Snow, rain, stars, sun" : "Not used by this face",
				      "Flips, fades, sweeps", "Red in a dark room"};
		bool on[] = {weather_bg, motion, night_auto};
		const char *values[] = {icon_style == STYLE_HA ? "Still" : "Animated",
					california ? "California" : "Arabic",
					time_12h ? "12 hour" : "24 hour", *temp_unit == 'F' ? "°F" : "°C"};
		for (int i = 0; i < 7; i++) {
			lv_obj_t *row = i < 3 ? box(page, 24, 88 + i * 88, 334, 85, CARD, 18)
					      : box(page, 374, 88 + (i - 3) * 66, 402, 63, CARD, 16);
			bind_click(row, change_setting, i);
			title(row, 18, i < 3 ? 12 : 16, 220, names[i], i < 3 ? 27 : 24, W_);
			if (i < 3) {
				title(row, 18, 48, 220, desc[i], 19, G_);
				toggle(row, 236, 17, on[i]);
			} else
				text_at(row, semi(23), AMB, values[i - 3], LV_ALIGN_RIGHT_MID, -22, 0);
		}
		lv_obj_t *p = box(page, 24, 368, 752, 96, CARD, 28);
		text_at(p, semi(28), W_, "Accent", LV_ALIGN_LEFT_MID, 22, 0);
		for (int i = 0; i < N_ACCENTS; i++) {
			lv_obj_t *tile = box(p, 133 + i * 75, 4, 74, 88, CARD, 16);
			bind_click(tile, change_setting, 20 + i);
			lv_obj_t *sw = box(tile, 13, 20, 48, 48, accent_defs[i].hex, 24);
			if (cur_accent == accent_defs[i].hex)
				outline(sw, W_);
		}
	} else {
		lv_obj_t *wifi = box(page, 24, 88, 752, 78, CARD, 20);
		bind_click(wifi, wifi_scan, 0);
		text_at(wifi, semi(28), W_, LV_SYMBOL_WIFI "  Wi-Fi", LV_ALIGN_LEFT_MID, 20, 0);
		text_at(wifi, semi(25), AMB, *cur_ip ? "Change network  " LV_SYMBOL_RIGHT
						    : "Join a network  " LV_SYMBOL_RIGHT,
			LV_ALIGN_RIGHT_MID, -24, 0);
		title(page, 34, 182, 730, "Connect your phone on the same Wi-Fi", 25, W_);
		char url[128];
		snprintf(url, sizeof url, "https://%s:8443", cur_ip);
		title(page, 34, 216, 730, *cur_ip ? url : "Join Wi-Fi to see the clock’s address", 32, AMB);
		lv_obj_t *pair = box(page, 24, 268, 752, 72, CARD, 20);
		title(pair, 20, 19, 410, "Phone pairing code", 28, W_);
		text_at(pair, semi(38), AMB, pair_code, LV_ALIGN_RIGHT_MID, -24, 0);
		title(page, 34, 362, 415,
		      sp_connected ? "Spotify connected" : "Spotify · Select Smart Clock in Spotify Connect",
		      29, GRN);
		button(page, 460, 356, 315, 96, "Privacy & security", CARD, AMB, privacy, 0);
		title(page, 34, 416, 415, *cur_city ? cur_city : "Set your weather location from your phone",
		      25, G_);
	}
}
static void show_ring(void);
static void quick_action(lv_event_t *e)
{
	home();
	switch (user_id(e)) {
	case 0:
		if (!strcmp(alarm_state, "snoozed"))
			show_ring();
		else
			open_alarm_list();
		break;
	case 1:
		on_mod_sp_tap(NULL);
		break;
	case 2:
		open_forecast();
		break;
	case 3:
		settings(GALLERY);
		break;
	case 4:
		http_post_async("/api/settings", night_manual ? "{\"night_mode_manual\":false}"
							      : "{\"night_mode_manual\":true}");
		break;
	case 5:
		settings(STYLE);
		break;
	}
}
static void quick_actions(lv_event_t *e)
{
	if (!home_visible())
		return;
	screen(QUICK);
	title(page, 26, 14, 240, walltime, 58, W_);
	title(page, 260, 39, 390, today, 28, G_);
	button(page, 704, 14, 72, 72, LV_SYMBOL_CLOSE, CARD2, W_, close_page, 0);
	const char *names[] = {"Alarms", "Music", "Forecast", "Faces", "Night mode", "Settings"};
	const char *detail[] = {*next_alarm_disp ? next_alarm_disp : "No alarm set",
				media_active() ? media.title : "Spotify",
				*w_text ? w_text : "Weather",
				face_defs[cur_face].name,
				night_manual ? "Until sunrise"
				: night	     ? "Automatic"
					     : "Off",
				"Style, system"};
	const char *icons[] = {LV_SYMBOL_BELL, LV_SYMBOL_AUDIO,	   LV_SYMBOL_IMAGE,
			       LV_SYMBOL_LIST, LV_SYMBOL_EYE_OPEN, LV_SYMBOL_SETTINGS};
	const uint32_t colors[] = {AMB, GRN, 0x5ac8fa, 0xbf5af2, RED, G_};
	for (int i = 0; i < 6; i++) {
		lv_obj_t *b = box(page, 24 + 256 * (i % 3), 106 + 180 * (i / 3), 240, 168, CARD, 30);
		bind_click(b, quick_action, i);
		if (i == 2 && *w_cond) {
			lv_obj_t *icon = lv_image_create(b);
			lv_image_set_src(icon, &ha_dsc[find_icon_idx(w_cond)][0]);
			lv_obj_set_pos(icon, 18, 14);
		} else
			text_at(b, &lv_font_montserrat_48, colors[i], icons[i], LV_ALIGN_TOP_LEFT, 20, 14);
		title(b, 20, 80, 204, names[i], 32, W_);
		title(b, 20, 122, 204, detail[i], 23, G_);
	}
}
static void long_press(lv_event_t *e)
{
	if (home_visible())
		settings(GALLERY);
}
static lv_obj_t *brightness_slider, *brightness_label, *auto_button;
static bool brightness_auto;

static void refresh_brightness(int percent)
{
	if (!percent) {
		FILE *f = fopen(BACKLIGHT_LED, "r");
		int level;
		if (f && fscanf(f, "%d", &level) == 1)
			percent = brightness_percent(LV_CLAMP(1, level, 255));
		if (f)
			fclose(f);
	}
	char value[12] = "—";
	if (percent) {
		lv_slider_set_value(brightness_slider, percent, LV_ANIM_OFF);
		snprintf(value, sizeof value, "%d%%", percent);
	}
	set_text_if(brightness_label, value);
}

static void display_brightness(int percent)
{
	brightness_auto = !percent;
	lv_obj_set_style_bg_color(auto_button, lv_color_hex(brightness_auto ? AMB : CARD2), 0);
	lv_obj_t *label = lv_obj_get_child(auto_button, 0);
	lv_obj_set_style_text_color(label, lv_color_hex(brightness_auto ? 0 : W_), 0);
	set_text_if(label, brightness_auto ? "Auto on" : "Use Auto");
	refresh_brightness(percent);
}

static bool set_brightness(int percent)
{
	if (!percent)
		return !unlink(BRIGHTNESS_FILE) || errno == ENOENT;
	FILE *f = fopen(BRIGHTNESS_FILE ".tmp", "w");
	if (!f)
		return false;
	bool ok = fprintf(f, "%d\n", percent) > 0;
	if (fclose(f) || !ok || rename(BRIGHTNESS_FILE ".tmp", BRIGHTNESS_FILE)) {
		unlink(BRIGHTNESS_FILE ".tmp");
		return false;
	}
	return true;
}

static void change_brightness(lv_event_t *e)
{
	int percent = lv_slider_get_value(brightness_slider);
	if (lv_event_get_target(e) == auto_button && !brightness_auto)
		percent = 0;
	if (!set_brightness(percent)) {
		show_toast("Could not change brightness");
		percent = brightness_override();
	}
	display_brightness(percent);
}

static void slide_up(void *obj, int32_t y)
{
	lv_obj_set_y(obj, y);
}
static void dismiss_brightness(lv_event_t *e)
{
	lv_indev_wait_release(lv_indev_active());
	home();
}
static void open_brightness(void)
{
	screen(BRIGHTNESS);
	lv_obj_t *outside = box(page, 0, 0, 800, 480, 0, 0);
	lv_obj_set_style_bg_opa(outside, LV_OPA_TRANSP, 0);
	lv_obj_set_clickable(outside, true);
	lv_obj_add_event_cb(outside, close_page, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_t *sheet = box(page, 16, 274, 768, 190, CARD, 32);
	lv_obj_set_clickable(sheet, true);
	lv_obj_t *targets[] = {outside, sheet};
	for (int i = 0; i < 2; i++) {
		lv_obj_set_gesture_bubble(targets[i], false);
		lv_obj_add_event_cb(targets[i], dismiss_brightness, LV_EVENT_GESTURE_DOWN, NULL);
	}
	box(sheet, 348, 12, 72, 6, 0x68686e, 3);
	text_at(sheet, semi(32), W_, "Brightness", LV_ALIGN_TOP_LEFT, 36, 36);
	brightness_label = text_at(sheet, semi(32), AMB, "", LV_ALIGN_TOP_LEFT, 222, 36);
	auto_button = button(sheet, 572, 24, 164, 64, "", CARD2, W_, change_brightness, 0);
	brightness_slider = lv_slider_create(sheet);
	lv_obj_set_pos(brightness_slider, 54, 116);
	lv_obj_set_size(brightness_slider, 660, 28);
	lv_obj_set_ext_click_area(brightness_slider, 26);
	lv_obj_set_style_bg_color(brightness_slider, lv_color_hex(0x48484a), 0);
	lv_obj_set_style_bg_opa(brightness_slider, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(brightness_slider, lv_color_hex(AMB), LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(brightness_slider, lv_color_hex(W_), LV_PART_KNOB);
	lv_obj_set_style_pad_all(brightness_slider, 12, LV_PART_KNOB);
	lv_slider_set_range(brightness_slider, 1, 100);
	display_brightness(brightness_override());
	lv_obj_add_event_cb(brightness_slider, change_brightness, LV_EVENT_VALUE_CHANGED, NULL);
	if (motion && !night && cur_face != FACE_STANDBY_NIGHT) {
		lv_anim_t a;
		lv_anim_init(&a);
		lv_anim_set_var(&a, sheet);
		lv_anim_set_values(&a, SCREEN_H, 274);
		lv_anim_set_exec_cb(&a, slide_up);
		lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
		lv_anim_set_duration(&a, 180);
		lv_anim_start(&a);
	}
}
static void gesture(lv_event_t *e)
{
	if (home_visible()) {
		lv_indev_t *touch = lv_indev_active();
		lv_indev_wait_release(touch);
		if (lv_indev_get_gesture_dir(touch) == LV_DIR_TOP)
			open_brightness();
		else
			open_forecast();
	}
}
static void edit_row(lv_event_t *e)
{
	begin_edit(user_id(e));
	edit_alarm();
}
static void toggle_alarm(lv_event_t *e)
{
	struct alarm_rec *a = &al_recs[user_id(e)];
	char body[96];
	snprintf(body, sizeof body, "{\"id\":%d,\"enabled\":%s}", a->id, a->enabled ? "false" : "true");
	post("/api/alarms", body, UPDATE_LIST);
}
static void open_alarm_list(void)
{
	static lv_obj_t *last_list;
	int offset = view == ALARMS && last_list ? lv_obj_get_scroll_y(last_list) : 0;
	screen(ALARMS);
	load_alarms_file();
	header(LV_SYMBOL_LEFT " Clock", close_page, "Alarms");
	if (n_alarms < MAX_ALARMS)
		button(page, 624, 10, 152, 64, "+ New", CARD, AMB, edit_row, -1);
	lv_obj_t *list = listbox(page, 88);
	last_list = list;
	for (int i = 0; i < n_alarms; i++) {
		struct alarm_rec *a = &al_recs[i];
		char time[48], detail[256];
		fmt_hm_str(time, sizeof time, a->hour, a->minute);
		snprintf(detail, sizeof detail, "%s  ·  %s%s%s", a->days, a->source_disp,
			 strcmp(a->math, "off") ? "  ·  Math " : "", strcmp(a->math, "off") ? a->math : "");
		lv_obj_t *row = box(list, 24, i * 122, 752, 112, CARD, 24);
		bind_click(row, edit_row, i);
		title(row, 22, 20, 256, time, 42, W_);
		title(row, 287, 18, 325, a->label, 28, W_);
		title(row, 287, 58, 325, detail, 22, G_);
		lv_obj_t *btn = box(row, 622, 4, 126, 104, CARD, 28);
		bind_click(btn, toggle_alarm, i);
		toggle(btn, 20, 27, a->enabled);
	}
	if (offset > 0) {
		lv_obj_update_layout(list);
		lv_obj_scroll_to_y(list, offset, LV_ANIM_OFF);
	}
}
static void begin_edit(int idx)
{
	if (idx >= 0)
		draft = al_recs[idx];
	else
		draft = (struct alarm_rec){.hour = 7,
					   .enabled = true,
					   .days = "Every day",
					   .label = "Alarm",
					   .math = "off",
					   .volume = 65,
					   .source_type = "sound",
					   .sound_file = "chime.wav",
					   .source_disp = "chime.wav",
					   .daily_shuffle = true};
	editor_12h = time_12h;
}
static void read_wheels(void)
{
	draft.hour = lv_roller_get_selected(hours);
	draft.minute = lv_roller_get_selected(minutes);
	if (editor_12h)
		draft.hour = (draft.hour + 1) % 12 + 12 * lv_roller_get_selected(ampm);
	draft.volume = lv_slider_get_value(volume);
}
static void back_edit(lv_event_t *e)
{
	edit_alarm();
}
static void back_list(lv_event_t *e)
{
	open_alarm_list();
}
static void save_alarm(lv_event_t *e)
{
	if (saving)
		return;
	read_wheels();
	char body[2048], name[540], uri[340], sound[272];
	json_escape(draft.source_disp, name, sizeof name);
	json_escape(draft.spotify_uri, uri, sizeof uri);
	json_escape(draft.sound_file, sound, sizeof sound);
	snprintf(body, sizeof body,
		 "{\"id\":%d,\"enabled\":%s,\"hour\":%d,\"minute\":%d,\"days\":\"%s\",\"volume\":%d,\"math\":"
		 "\"%s\",\"source_type\":\"%s\",\"sound_file\":\"%s\",\"spotify_uri\":\"%s\",\"spotify_"
		 "name\":\"%s\",\"spotify_type\":\"%s\",\"daily_new_song\":%s}",
		 draft.id, draft.enabled ? "true" : "false", draft.hour, draft.minute, draft.days,
		 draft.volume, draft.math, draft.source_type, sound, uri, name,
		 strstr(uri, ":track:") ? "track" : "playlist", draft.daily_shuffle ? "true" : "false");
	saving = true;
	post("/api/alarms", body, SAVE_ALARM);
}
static void select_sound(lv_event_t *e)
{
	COPY(draft.sound_file, sound_files[user_id(e)]);
	COPY(draft.source_disp, draft.sound_file);
	COPY(draft.source_type, "sound");
	draft.spotify_uri[0] = 0;
	edit_alarm();
}
static void preview(lv_event_t *e)
{
	char b[192];
	snprintf(b, sizeof b, "{\"name\":\"%s\"}", sound_files[user_id(e)]);
	http_post_async("/api/sounds/preview", b);
}
static void spotify_picker(lv_event_t *e)
{
	open_spotify(1);
}
static void sounds(void)
{
	screen(SOUNDS);
	load_sounds_file();
	header("Alarm", back_edit, "Sounds");
	button(page, 580, 10, 196, 64, "Spotify " LV_SYMBOL_RIGHT, CARD, GRN, spotify_picker, 0);
	lv_obj_t *list = listbox(page, 88);
	for (int i = 0; i < n_sounds; i++) {
		button(list, 24, 90 * i, 574, 80, sound_files[i], CARD,
		       strcmp(sound_files[i], draft.sound_file) ? W_ : AMB, select_sound, i);
		button(list, 612, 90 * i, 164, 80, LV_SYMBOL_PLAY " Test", CARD2, W_, preview, i);
	}
}
static const char *levels[] = {"off", "easy", "medium", "hard"};
static const char *level_names[] = {"Off", "Easy", "Medium", "Hard"};
static void choose_option(lv_event_t *e)
{
	if (view == LEVELS)
		COPY(draft.math, levels[user_id(e)]);
	else
		COPY(draft.days, day_opts[user_id(e)]);
	edit_alarm();
}
static void edit_option(lv_event_t *e)
{
	read_wheels();
	int k = user_id(e);
	if (k == 1) {
		sounds();
		return;
	}
	if (k == 2) {
		draft.daily_shuffle = !draft.daily_shuffle;
		edit_alarm();
		return;
	}
	bool math = k == 4;
	screen(math ? LEVELS : REPEAT);
	header("Alarm", back_edit, math ? "Math challenge" : "Repeat");
	const char *examples[] = {"Slide to stop", "8 + 7", "27 + 16", "9 × 7 + 14"};
	for (int i = 0; i < 4; i++) {
		bool sel = math ? !strcmp(levels[i], draft.math) : !strcmp(day_opts[i], draft.days);
		lv_obj_t *b =
		    box(page, 24 + 384 * (i % 2), 88 + 192 * (i / 2), 368, 176, sel ? 0x33260f : CARD, 28);
		bind_click(b, choose_option, i);
		if (sel)
			outline(b, AMB);
		title(b, 22, 20, 300, math ? level_names[i] : day_opts[i], 38, sel ? AMB : W_);
		if (math) {
			title(b, 22, 90, 320, examples[i], 40, i ? W_ : G_);
			if (i)
				lv_label_set_text_fmt(text_at(b, f_tiny, G_, "", LV_ALIGN_TOP_RIGHT, -22, 30),
						      "%d problem%s", i, i == 1 ? "" : "s");
		}
	}
}
static void enable_draft(lv_event_t *e)
{
	read_wheels();
	draft.enabled = !draft.enabled;
	edit_alarm();
}
static void delete_draft(lv_event_t *e)
{
	char b[64];
	snprintf(b, sizeof b, "{\"id\":%d}", draft.id);
	post("/api/alarms/delete", b, REMOVE_ALARM);
}
static void confirm_delete(lv_event_t *e)
{
	read_wheels();
	screen(EDIT);
	header("Cancel", back_edit, "Delete alarm?");
	button(page, 180, 208, 440, 100, "Delete this alarm", CARD, RED, delete_draft, 0);
}
static void slider_text(lv_event_t *e)
{
	lv_label_set_text_fmt(lv_event_get_user_data(e), "%d%%", (int)lv_slider_get_value(volume));
}
static void edit_alarm(void)
{
	screen(EDIT);
	header("Cancel", back_list, "Alarm");
	button(page, 624, 10, 152, 64, "Save", CARD, AMB, save_alarm, 0);
	char h[80] = "", m[200] = "";
	for (int i = 0; i < (editor_12h ? 12 : 24); i++)
		snprintf(h + strlen(h), sizeof h - strlen(h), "%s%02d", i ? "\n" : "", i + editor_12h);
	for (int i = 0; i < 60; i++)
		snprintf(m + strlen(m), sizeof m - strlen(m), "%s%02d", i ? "\n" : "", i);
	hours = mk_roller(page, h, true, 102, semi(56));
	minutes = mk_roller(page, m, true, 102, semi(56));
	lv_obj_set_pos(hours, editor_12h ? 22 : 62, 128);
	lv_obj_set_pos(minutes, editor_12h ? 136 : 184, 128);
	lv_roller_set_selected(hours, editor_12h ? (draft.hour + 11) % 12 : draft.hour, LV_ANIM_OFF);
	lv_roller_set_selected(minutes, draft.minute, LV_ANIM_OFF);
	if (editor_12h) {
		ampm = mk_roller(page, "AM\nPM", false, 102, semi(36));
		lv_obj_align(ampm, LV_ALIGN_LEFT_MID, 250, 0);
		lv_roller_set_selected(ampm, draft.hour >= 12, LV_ANIM_OFF);
	}
	button(page, 24, 388, 156, 68, draft.enabled ? "Enabled" : "Disabled", CARD, draft.enabled ? GRN : G_,
	       enable_draft, 0);
	if (draft.id)
		button(page, 192, 388, 150, 68, "Delete", CARD, RED, confirm_delete, 0);
	const char *names[] = {"Repeat", "Wake to", "Shuffle", "Volume", "Math challenge"};
	int lv = 0;
	for (int i = 1; i < 4; i++)
		if (!strcmp(draft.math, levels[i]))
			lv = i;
	const char *values[] = {draft.days, draft.source_disp, "", "", level_names[lv]};
	for (int k = 0; k < 5; k++) {
		lv_obj_t *row = box(page, 368, 84 + k * 76, 408, 73, CARD, 16);
		title(row, 16, 19, 210, names[k], 26, W_);
		if (k == 3) {
			volume = lv_slider_create(row);
			lv_obj_set_ext_click_area(volume, 20);
			lv_obj_set_size(volume, 160, 18);
			lv_obj_set_pos(volume, 130, 28);
			lv_slider_set_range(volume, 10, 100);
			lv_slider_set_value(volume, draft.volume, LV_ANIM_OFF);
			lv_obj_t *pct = text_at(row, f_tiny, AMB, "", LV_ALIGN_RIGHT_MID, -18, 0);
			lv_label_set_text_fmt(pct, "%d%%", draft.volume);
			lv_obj_add_event_cb(volume, slider_text, LV_EVENT_VALUE_CHANGED, pct);
		} else if (k == 2) {
			bool allowed =
			    !strcmp(draft.source_type, "spotify") && !strstr(draft.spotify_uri, ":track:");
			if (allowed) {
				bind_click(row, edit_option, k);
				toggle(row, 302, 12, draft.daily_shuffle);
			} else
				text_at(row, f_tiny, G_, "Playlists only", LV_ALIGN_RIGHT_MID, -18, 0);
		} else {
			bind_click(row, edit_option, k);
			int x = k == 4 ? 232 : 134;
			lv_obj_t *v = title(row, x, 22, 364 - x, values[k], 22, k == 4 ? AMB : G_);
			lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
			text_at(row, f_tiny, G_, LV_SYMBOL_RIGHT, LV_ALIGN_RIGHT_MID, -14, 0);
		}
	}
}
