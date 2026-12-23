/* Ringing has priority over every other surface, including a new Spotify track. */
static int problem_index, problem_total, snoozes;
static char problem[96], answer[4], snooze_label[48];
static bool solving, answer_pending;
static lv_obj_t *entered, *feedback, *ring_clock;
static uint32_t last_key;
static void show_ring(void);
#define ACTION "/api/alarms/action"
static void ring_action(lv_event_t *e)
{
	if (user_id(e)) {
		solving = true;
		last_key = tick_ms();
		show_ring();
	} else
		http_post_async(ACTION, "{\"action\":\"snooze\"}");
}
static bool dragging_stop;
static void start_slide(lv_event_t *e)
{
	lv_point_t pt;
	lv_indev_get_point(lv_indev_active(), &pt);
	dragging_stop = pt.x < 160;
}
static void stop_slide(lv_event_t *e)
{
	lv_obj_t *o = lv_event_get_target(e);
	if (dragging_stop && lv_slider_get_value(o) >= 90)
		http_post_async(ACTION, "{\"action\":\"stop\"}");
	dragging_stop = false;
	lv_slider_set_value(o, 0, LV_ANIM_OFF);
}
static void key_press(lv_event_t *e)
{
	if (answer_pending)
		return;
	int key = user_id(e);
	int n = strlen(answer);
	last_key = tick_ms();
	if (key == 11) {
		if (!n)
			return;
		char b[96];
		snprintf(b, sizeof b, "{\"action\":\"answer\",\"value\":%d}", atoi(answer));
		answer_pending = true;
		post(ACTION, b, ANSWER);
		return;
	}
	if (key == 9) {
		if (n)
			answer[n - 1] = 0;
	} else if (n < 3) {
		answer[n] = key == 10 ? '0' : '1' + key;
		answer[n + 1] = 0;
	}
	set_text_if(entered, answer);
	set_text_if(feedback, !strcmp(alarm_state, "snoozed") ? "Solve to cancel snooze"
							      : "Alarm is quieter while you solve");
	lv_obj_set_style_text_color(feedback, lv_color_hex(G_), 0);
	http_post_async(ACTION, "{\"action\":\"duck\"}");
}
static void back_from_snooze(lv_event_t *e)
{
	solving = false;
	lv_obj_set_hidden(ring_panel, true);
	open_alarm_list();
}
static void show_ring(void)
{
	bool sleeping = !strcmp(alarm_state, "snoozed");
	lv_obj_t *p = ring_panel;
	lv_obj_clean(p);
	lv_obj_set_hidden(p, false);
	lv_obj_move_foreground(p);
	answer[0] = 0;
	if (!solving) {
		ring_clock = text_at(p, font("Bold", 128), W_, walltime, LV_ALIGN_TOP_MID, 0, 4);
		lv_obj_t *label = title(p, 32, 154, 736, alarm_ring_label, 28, AMB);
		lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
		if (sleeping) {
			button(p, 24, 202, 752, 152, "Keep snoozing  ·  View alarms", CARD, W_,
			       back_from_snooze, 0);
		} else {
			lv_obj_t *b = box(p, 24, 202, 752, 152, snoozes ? AMB : CARD, 42);
			if (snoozes)
				bind_click(b, ring_action, 0);
			text_at(b, font("Bold", 58), snoozes ? 0 : G_, snoozes ? "Snooze" : "Snooze used",
				LV_ALIGN_CENTER, 0, -16);
			text_at(b, f_tiny, snoozes ? 0x41270b : G_,
				snoozes < 0 ? "9 minutes   ·   or press a top button"
				: snoozes   ? "9 minutes   ·   1 left"
					    : "Solve the challenge below",
				LV_ALIGN_CENTER, 0, 42);
		}
		if (problem_total) {
			char label[64];
			snprintf(label, sizeof label, "Solve %d to stop   " LV_SYMBOL_RIGHT,
				 problem_total - problem_index);
			button(p, 24, 372, 752, 88, label, CARD2, W_, ring_action, 1);
		} else {
			lv_obj_t *slider = lv_slider_create(p);
			lv_obj_set_size(slider, 642, 62);
			lv_obj_set_pos(slider, 79, 384);
			lv_obj_set_style_bg_color(slider, lv_color_hex(CARD2), 0);
			lv_obj_set_style_bg_color(slider, lv_color_hex(W_), LV_PART_KNOB);
			lv_obj_add_event_cb(slider, start_slide, LV_EVENT_PRESSED, NULL);
			lv_obj_add_event_cb(slider, stop_slide, LV_EVENT_RELEASED, NULL);
			text_at(p, semi(28), W_, "Slide to stop", LV_ALIGN_TOP_MID, 0, 398);
		}
		return;
	}
	ring_clock = text_at(p, semi(28), W_, walltime, LV_ALIGN_TOP_LEFT, 28, 22);
	lv_label_set_text_fmt(text_at(p, semi(28), AMB, "", LV_ALIGN_TOP_RIGHT, -424, 22), "%d of %d",
			      problem_index + 1, problem_total);
	int w = (352 - 10 * (problem_total - 1)) / problem_total;
	for (int i = 0; i < problem_total; i++)
		box(p, 24 + i * (w + 10), 68, w, 10,
		    i < problem_index	 ? GRN
		    : i == problem_index ? AMB
					 : CARD2,
		    5);
	text_at(p, font("Bold", strlen(problem) > 9 ? 54 : 72), W_, problem, LV_ALIGN_CENTER, -200, -102);
	lv_obj_t *b = box(p, 24, 204, 352, 112, CARD, 28);
	outline(b, AMB);
	text_at(b, semi(56), G_, "=", LV_ALIGN_LEFT_MID, 24, 0);
	entered = text_at(b, font("Bold", 76), W_, "", LV_ALIGN_CENTER, 12, 0);
	feedback =
	    text_at(p, semi(22), G_, sleeping ? "Solve to cancel snooze" : "Alarm is quieter while you solve",
		    LV_ALIGN_TOP_MID, -200, 334);
	if (sleeping)
		button(p, 24, 380, 352, 84, "Keep snoozing", CARD, W_, back_from_snooze, 0);
	else if (snoozes)
		button(p, 24, 380, 352, 84, "Snooze 9 min  ·  1 left", AMB, 0, ring_action, 0);
	else
		text_at(p, semi(26), G_, "Snooze used", LV_ALIGN_CENTER, -200, 176);
	const char *keys[] = {"1", "2",		"3", "4", "5", "6", "7", "8", "9", LV_SYMBOL_BACKSPACE,
			      "0", LV_SYMBOL_OK};
	for (int i = 0; i < 12; i++) {
		b = box(p, 400 + (i % 3) * 128, 16 + (i / 3) * 114, 120, 106, i == 11 ? GRN : CARD2, 26);
		bind_click(b, key_press, i);
		text_at(b, i == 9 || i == 11 ? &lv_font_montserrat_48 : semi(56), i == 11 ? 0 : W_, keys[i],
			LV_ALIGN_CENTER, 0, 0);
	}
}
static bool dirty = true;
static void poll_alarm(void)
{
	static struct timespec last;
	if (solving && tick_ms() - last_key > 30000) {
		solving = false;
		show_ring();
	}
	if (!file_changed(ALARM_FILE, &last))
		return;
	FILE *f = fopen(ALARM_FILE, "r");
	if (!f)
		return;
	char line[512], *v, prev[32], previous_id[sizeof occurrence];
	COPY(previous_id, occurrence);
	long until = 0;
	COPY(prev, alarm_state);
	problem_total = 0;
	snoozes = -1;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!(v = strchr(line, '=')))
			continue;
		*v++ = 0;
		if (!strcmp(line, "state"))
			COPY(alarm_state, v);
		else if (!strcmp(line, "occurrence"))
			COPY(occurrence, v);
		else if (!strcmp(line, "label"))
			COPY(alarm_ring_label, v);
		else if (!strcmp(line, "math_idx"))
			problem_index = atoi(v);
		else if (!strcmp(line, "math_total"))
			problem_total = atoi(v);
		else if (!strcmp(line, "math_q"))
			COPY(problem, v);
		else if (!strcmp(line, "snoozes_left"))
			snoozes = atoi(v);
		else if (!strcmp(line, "snooze_until"))
			until = atol(v);
	}
	fclose(f);
	snooze_label[0] = 0;
	if (!strcmp(alarm_state, "ringing")) {
		if (strcmp(prev, "ringing") || strcmp(previous_id, occurrence)) {
			home();
			solving = false;
			hide_volume(NULL);
			hide_toast_cb(NULL);
		}
		if (!problem_total)
			solving = false;
		show_ring();
	} else {
		if (!strcmp(alarm_state, "snoozed") && until) {
			time_t t = until;
			strftime(snooze_label, sizeof snooze_label,
				 time_12h ? "Snooze %l:%M" : "Snooze %H:%M", localtime(&t));
		}
		if (solving && !strcmp(prev, "snoozed") && !strcmp(alarm_state, "snoozed") &&
		    !strcmp(previous_id, occurrence) && problem_total > 0) {
			show_ring();
			dirty = true;
			return;
		}
		lv_obj_set_hidden(ring_panel, true);
		if (solving && !strcmp(alarm_state, "idle"))
			show_toast("Good morning");
		solving = false;
	}
	dirty = true;
}
static void responses(void)
{
	pthread_mutex_lock(&http_mu);
	struct mutation *done = finished;
	finished = NULL;
	int kind = http_job_kind;
	char *body = http_job_body;
	http_job_kind = 0;
	http_job_body = NULL;
	pthread_mutex_unlock(&http_mu);
	if (kind == WIFI || kind == WIFI_JOIN)
		wifi_results(kind, body);
	else if (kind)
		music_results(kind, body);
	free(body);
	while (done) {
		struct mutation *m = done;
		done = m->next;
		if (m->what == ANSWER) {
			answer_pending = false;
			if (!m->ok && solving) {
				if (m->incorrect) {
					answer[0] = 0;
					set_text_if(entered, "");
				}
				set_text_if(feedback, m->incorrect ? "Not quite. Try again."
								   : "Could not stop. Try again.");
				lv_obj_set_style_text_color(feedback, lv_color_hex(RED), 0);
			}
		} else {
			if (m->what == SAVE_ALARM)
				saving = false;
			if (!strcmp(alarm_state, "ringing") && !m->ok && !strcmp(m->path, ACTION))
				show_toast("Alarm still active. Try again.");
			if (strcmp(alarm_state, "ringing")) {
				if (!m->ok)
					show_toast(m->what == START_PLAY ? "Spotify playback did not start"
									 : "Could not complete that action");
				else
					switch (m->what) {
					case SAVE_ALARM:
					case REMOVE_ALARM:
						if (view == EDIT)
							open_alarm_list();
						break;
					case UPDATE_LIST:
						if (view == ALARMS)
							open_alarm_list();
						break;
					case LIKE:
						show_toast("Added to Liked Songs");
						break;
					case ADD_TRACK:
						show_toast("Added to playlist");
						break;
					case START_PLAY:
						show_toast("Playing on Smart Clock");
						break;
					default:
						break;
					}
			}
		}
		free(m);
	}
}
static void read_settings(void)
{
	static struct timespec last;
	if (!file_changed(UI_SETTINGS_FILE, &last))
		return;
	FILE *f = fopen(UI_SETTINGS_FILE, "r");
	if (!f)
		return;
	char line[512], *v;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!(v = strchr(line, '=')))
			continue;
		*v++ = 0;
		if (!strcmp(line, "face")) {
			for (int i = 0; i < N_FACES; i++)
				if (!strcmp(v, face_defs[i].id))
					cur_face = i;
		} else if (!strcmp(line, "accent") && *v == '#')
			cur_accent = strtoul(v + 1, NULL, 16);
		else if (!strcmp(line, "time_format"))
			time_12h = atoi(v) == 12;
		else if (!strcmp(line, "temp_unit"))
			COPY(temp_unit, v);
		else if (!strcmp(line, "weather_bg"))
			weather_bg = atoi(v);
		else if (!strcmp(line, "clock_anim"))
			motion = atoi(v);
		else if (!strcmp(line, "night_mode_auto"))
			night_auto = atoi(v);
		else if (!strcmp(line, "night_mode_manual"))
			night_manual = atoi(v);
		else if (!strcmp(line, "icon_style"))
			icon_style = !strcmp(v, "meteocons") ? STYLE_METEOCONS : STYLE_HA;
		else if (!strcmp(line, "numerals"))
			california = !strcmp(v, "california");
		else if (!strcmp(line, "ip"))
			COPY(cur_ip, v);
		else if (!strcmp(line, "city"))
			COPY(cur_city, v);
		else if (!strcmp(line, "pair_code"))
			COPY(pair_code, v);
		else if (!strcmp(line, "sp_connected"))
			sp_connected = atoi(v);
	}
	fclose(f);
	dirty = true;
	if (view == STYLE || view == SYSTEM || view == GALLERY)
		settings(view);
}
static void read_weather(void)
{
	static struct timespec last, sun, fc;
	struct stat st;
	if (file_changed(RUNTIME_DIR "sun", &sun)) {
		FILE *f = fopen(RUNTIME_DIR "sun", "r");
		long rise, set;
		if (f) {
			if (fscanf(f, "%ld|%ld", &rise, &set) == 2) {
				sunrise = rise;
				sunset = set;
				dirty = true;
			}
			fclose(f);
		}
	}
	if (file_changed(FORECAST_FILE, &fc) && !lv_obj_is_hidden(forecast_panel))
		open_forecast();
	if (stat(WEATHER_FILE, &st) || time(NULL) - st.st_mtime > WEATHER_MAX_AGE) {
		if (*w_cond) {
			*w_cond = *w_text = *hi_lo = *temperature = 0;
			dirty = true;
		}
		return;
	}
	if (!file_changed(WEATHER_FILE, &last))
		return;
	FILE *f = fopen(WEATHER_FILE, "r");
	if (!f)
		return;
	int hi, lo, t;
	if (fgets(w_cond, sizeof w_cond, f) && fgets(w_text, sizeof w_text, f)) {
		w_cond[strcspn(w_cond, "\r\n")] = 0;
		w_text[strcspn(w_text, "\r\n")] = 0;
		if (fscanf(f, "%d|%d|%d", &hi, &lo, &t) == 3) {
			snprintf(temperature, sizeof temperature, "%d°", t);
			snprintf(hi_lo, sizeof hi_lo, "H %d°  L %d°", hi, lo);
		}
		dirty = true;
	}
	fclose(f);
}
static void tick_ui(lv_timer_t *timer)
{
	static time_t prev;
	static uint32_t dark_since;
	static struct timespec alarms;
	static uint32_t face_time;
	poll_alarm();
	poll_security();
	responses();
	read_settings();
	uint32_t idle_ms = view == QUICK || view == BRIGHTNESS ? 8000 : PANEL_IDLE_MS;
	if (lv_obj_is_hidden(ring_panel) && !home_visible() && lv_display_get_inactive_time(NULL) > idle_ms)
		home();
	if (view == BRIGHTNESS && brightness_auto && !lv_slider_is_dragged(brightness_slider))
		refresh_brightness(0);
	if (file_changed(UI_ALARMS_FILE, &alarms) && view == ALARMS)
		open_alarm_list();
	time_t now = time(NULL);
	if (now == prev && !dirty)
		return;
	tm_now = *localtime(&now);
	dirty |= prev / 60 != now / 60;
	prev = now;
	strftime(walltime, sizeof walltime, time_12h ? "%I:%M" : "%H:%M", &tm_now);
	if (time_12h && walltime[0] == '0')
		memmove(walltime, walltime + 1, 5);
	strftime(today, sizeof today, "%a %e", &tm_now);
	set_text_if(np_time, walltime);
	if (!lv_obj_is_hidden(ring_panel))
		set_text_if(ring_clock, walltime);
	char next[64] = "";
	FILE *f = fopen(ALARM_NEXT_FILE, "r");
	if (f) {
		char d[8];
		int h, m;
		if (fscanf(f, "%3s %d:%d", d, &h, &m) == 3) {
			char hm[40];
			fmt_hm_str(hm, sizeof hm, h, m);
			snprintf(next, sizeof next, "%s %s", d, hm);
		}
		fclose(f);
	}
	if (*snooze_label)
		COPY(next, snooze_label);
	if (strcmp(next, next_alarm_disp)) {
		COPY(next_alarm_disp, next);
		dirty = true;
	}
	read_weather();
	f = fopen(HARDWARE_DIR "lux", "r");
	float lux;
	if (f) {
		if (fscanf(f, "%f", &lux) == 1 && (dark ? lux >= 12 : lux <= 3)) {
			if (!dark_since)
				dark_since = tick_ms();
			if (tick_ms() - dark_since >= 60000) {
				dark = !dark;
				dark_since = 0;
			}
		} else
			dark_since = 0;
		fclose(f);
	}
	bool red = night_manual || (night_auto && dark);
	if (night != red) {
		night = red;
		dirty = true;
		lv_obj_invalidate(lv_screen_active());
	}
	if (dirty) {
		render_face();
		face_time = tick_ms();
		dirty = false;
	} else if (home_visible())
		update_hands();
	if (anim_icon && (!home_visible() || tick_ms() - face_time > 3500)) {
		lv_anim_t *a = lv_lottie_get_anim(anim_icon);
		if (a)
			lv_anim_pause(a);
	}
	poll_media_cb(NULL);
}
static void setup_ui(void)
{
	f_med = semi(42);
	f_small = semi(32);
	f_tiny = font("Medium", 24);
	for (int i = 0; i < 256; i++) {
		float v = powf(fmaxf(i - 14, 0) / 241.f, 1.25f);
		night_lut[i] = (int)(232 * v) << 16 | (int)(44 * v) << 8 | (int)(30 * v);
	}
	lv_obj_t *scr = lv_screen_active();
	lv_obj_set_scrollable(scr, false);
	face = box(scr, 0, 0, 800, 480, 0, 0);
	lv_obj_set_clickable(face, true);
	lv_obj_set_gesture_bubble(face, false);
	lv_obj_add_event_cb(face, quick_actions, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(face, long_press, LV_EVENT_LONG_PRESSED, NULL);
	lv_obj_add_event_cb(face, gesture, LV_EVENT_GESTURE, NULL);
	create_forecast_panel(scr);
	create_now_playing(scr);
	lv_obj_set_gesture_bubble(np_pill, false);
	lv_obj_add_event_cb(np_pill, gesture, LV_EVENT_GESTURE_UP, NULL);
	page = mk_panel(scr);
	ring_panel = mk_panel(scr);
	lv_obj_set_style_pad_all(page, 0, 0);
	lv_obj_set_style_pad_all(ring_panel, 0, 0);
	lv_obj_set_scrollable(page, false);
	lv_obj_set_scrollable(ring_panel, false);
	create_volume_hud(scr);
	toast_box = box(scr, 90, 396, 620, 60, CARD2, 30);
	lv_obj_set_hidden(toast_box, true);
	toast_lbl = text_at(toast_box, f_tiny, W_, "", LV_ALIGN_CENTER, 0, 0);
	toast_timer = lv_timer_create(hide_toast_cb, 2400, NULL);
	lv_timer_pause(toast_timer);
	pthread_t th;
	if (pthread_create(&th, NULL, post_thread, NULL) ||
	    pthread_create(&th, NULL, post_thread, (void *)1) || pthread_create(&th, NULL, paint_sky, NULL))
		exit(1);
	tick_ui(NULL);
	lv_timer_create(tick_ui, 160, NULL);
	lv_timer_create(step_scene, 67, NULL);
}
