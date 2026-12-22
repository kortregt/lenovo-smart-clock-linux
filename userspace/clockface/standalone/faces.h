/* A single painter thread owns the floating-point canvas. LVGL only reads completed frames. */
struct sky_job {
	int style;
	bool storm;
	struct tm tm;
	time_t rise, set, now;
};
enum { CLOUDS = 10, HORIZON, ORBIT };
static pthread_mutex_t sky_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sky_cond = PTHREAD_COND_INITIALIZER;
static struct sky_job sky_job;
static unsigned requested, complete, shown;
static uint32_t sky_result[PW * PH];
static time_t sunrise, sunset;
static lv_obj_t *background, *anim_icon;
static bool animate_clock(void)
{
	return motion && !night && cur_face != FACE_STANDBY_NIGHT;
}
static void *paint_sky(void *unused)
{
	static uint32_t tmp[PW * PH];
	if (nice(10) == -1 && errno)
		perror("nice");
	unsigned seen = 0;
	for (;;) {
		pthread_mutex_lock(&sky_mu);
		while (requested == seen)
			pthread_cond_wait(&sky_cond, &sky_mu);
		struct sky_job j = sky_job;
		seen = requested;
		pthread_mutex_unlock(&sky_mu);
		switch (j.style) {
		case HORIZON: {
			bool moon = j.now < j.rise || j.now >= j.set;
			double t = moon ? (j.now < j.rise ? j.now + 86400 - j.set : j.now - j.set) /
					      (double)(86400 - j.set + j.rise)
					: (j.now - j.rise) / (double)(j.set - j.rise);
			face_horizon(tmp,
				     moon	? &SKY_NIGHT
				     : t < 0.60 ? &SKY_DAWN
						: &SKY_DUSK,
				     clampf(t, 0, 1), moon,
				     fmod(j.now / 86400.0 - 10962.76, 29.530588) / 29.530588,
				     moon ? 0 : .56f);
			break;
		}
		case ORBIT:
			face_orbit(tmp, (j.tm.tm_hour % 12 + j.tm.tm_min / 60.f) / 12.f, j.tm.tm_min / 60.f);
			break;
		case WX_SNOW:
			sc_snow(tmp);
			break;
		case WX_RAIN:
		case CLOUDS:
			sc_rain(tmp, j.storm);
			break;
		case WX_STARS:
			sc_stars(tmp);
			break;
		case WX_SUN:
			sc_sun(tmp);
			break;
		default:
			continue;
		}
		pthread_mutex_lock(&sky_mu);
		if (seen == requested) {
			memcpy(sky_result, tmp, sizeof tmp);
			complete = seen;
		}
		pthread_mutex_unlock(&sky_mu);
	}
	return NULL;
}
static void backdrop(void)
{
	static lv_image_dsc_t art = {.header = {.magic = LV_IMAGE_HEADER_MAGIC,
						.cf = LV_COLOR_FORMAT_XRGB8888,
						.w = PW,
						.h = PH,
						.stride = PW * 4},
				     .data = (const uint8_t *)wx_bg,
				     .data_size = sizeof wx_bg};
	int sc = WX_NONE;
	bool storm = strstr(w_cond, "lightning") != NULL;
	if (weather_bg && !night && supports_weather() && *w_cond) {
		if (strstr(w_cond, "snow") || !strcmp(w_cond, "hail"))
			sc = WX_SNOW;
		else if (strstr(w_cond, "rain") || storm || !strcmp(w_cond, "pouring"))
			sc = WX_RAIN;
		else if (strstr(w_cond, "night"))
			sc = WX_STARS;
		else if (!strcmp(w_cond, "sunny") || !strcmp(w_cond, "partlycloudy"))
			sc = WX_SUN;
		else
			sc = CLOUDS;
	}
	int style = sc;
	if (cur_face == FACE_HORIZON) {
		style = HORIZON;
		if (sc != WX_RAIN && sc != WX_SNOW)
			sc = WX_NONE;
	}
	if (cur_face == FACE_ORBIT)
		style = ORBIT;
	if (sc == CLOUDS)
		sc = WX_NONE;
	if (sc != wx_scene)
		wx_init(sc, 1);
	time_t now = time(NULL);
	struct tm day = tm_now;
	day.tm_sec = day.tm_min = 0;
	day.tm_hour = 6;
	time_t rise = mktime(&day), set = rise + 43200;
	if (sunrise < sunset && sunset - sunrise < 86400 && llabs(now - sunrise) < 86400) {
		rise = sunrise;
		set = sunset;
	}
	pthread_mutex_lock(&sky_mu);
	bool change = style != sky_job.style || storm != sky_job.storm;
	if (style == ORBIT)
		change |= now / 60 != sky_job.now / 60;
	if (style == HORIZON)
		change |= now / 300 != sky_job.now / 300 || rise != sky_job.rise || set != sky_job.set;
	if (change) {
		if (style != sky_job.style)
			memset(wx_bg, 0, sizeof wx_bg);
		sky_job = (struct sky_job){style, storm, tm_now, rise, set, now};
		++requested;
		pthread_cond_signal(&sky_cond);
	}
	pthread_mutex_unlock(&sky_mu);
	background = NULL;
	if (style) {
		background = lv_image_create(face);
		lv_image_set_src(background, &art);
	}
}
static void step_scene(lv_timer_t *timer)
{
	if (!home_visible())
		return;
	pthread_mutex_lock(&sky_mu);
	if (background && complete == requested && shown != complete) {
		shown = complete;
		memcpy(wx_bg, sky_result, sizeof wx_bg);
		lv_obj_invalidate(background);
	}
	pthread_mutex_unlock(&sky_mu);
	if (!wx_scene || night || shown != requested)
		return;
	static uint32_t last, window;
	static double cpu;
	static unsigned period = 67;
	uint32_t now = tick_ms();
	if (now - window > 5000) {
		struct timespec ts;
		clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
		double used = ts.tv_sec * 1000. + ts.tv_nsec / 1e6;
		if (window && used - cpu > (now - window) * .12)
			period = period == 67 ? 83 : 100;
		cpu = used;
		window = now;
	}
	lv_timer_set_period(timer, wx_scene == WX_STARS || wx_scene == WX_SUN ? 100 : period);
	wx_step(fminf((now - last) / 1000.f, .12f), push_fb);
	last = now;
	ioctl(fb_fd, FBIOPAN_DISPLAY, &var);
}
static void weather_icon_at(lv_obj_t *p, int x, int y, int large)
{
	if (!*w_cond)
		return;
	int idx = find_icon_idx(w_cond);
	lv_obj_t *o;
	if (icon_style == STYLE_METEOCONS && !night) {
		static uint32_t pixels[96 * 96];
		int sz = large ? 96 : 56;
		o = anim_icon = lv_lottie_create(p);
		lv_lottie_set_buffer(o, sz, sz, pixels);
		lv_lottie_set_src_data(o, weather_icons[idx].lottie,
				       weather_icons[idx].lottie_end - weather_icons[idx].lottie + 1);
	} else {
		o = lv_image_create(p);
		lv_image_set_src(o, &ha_dsc[idx][large]);
	}
	lv_obj_set_pos(o, x, y);
}
static void digits(lv_obj_t *p, const char *weight, int size, const char *s, int cx, int top, double step,
		   double colon, uint32_t color)
{
	const lv_font_t *f = font(weight, size);
	double w = 0;
	for (const char *q = s; *q; q++)
		w += (*q == ':' ? colon : step) * size;
	double x = cx - w / 2;
	int asc = lv_font_get_line_height(f) - f->base_line;
	for (int k = 0; s[k]; k++) {
		double cw = (s[k] == ':' ? colon : step) * size;
		char str[2] = {s[k], 0};
		lv_obj_t *l = text_at(p, f, color, str, LV_ALIGN_TOP_LEFT, x + cw / 2 - size * .45,
				      top - asc + .727 * size - (s[k] == ':' ? .09 * size : 0));
		lv_obj_set_width(l, size * .9);
		lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
		if (p == face && cur_face == FACE_FLOAT) {
			lv_obj_set_style_text_opa(l, 225, 0);
			lv_obj_set_style_text_color(
			    l, lv_color_mix(lv_color_hex(0xffbe80), lv_color_hex(color), k * 55), 0);
		}
		x += cw;
	}
}
static lv_point_precise_t line_points[80][2], orbit_path[241];
static lv_obj_t *hands[3], *orbit_line;
static int nlines;
static void aim(lv_obj_t *l, int idx, double deg, int r0, int r1)
{
	double a = (deg - 90) * M_PI / 180;
	lv_point_precise_t *p = line_points[idx];
	p[0].x = 240 + cos(a) * r0;
	p[0].y = 240 + sin(a) * r0;
	p[1].x = 240 + cos(a) * r1;
	p[1].y = 240 + sin(a) * r1;
	lv_line_set_points(l, p, 2);
	lv_obj_invalidate(l);
}
static lv_obj_t *line_at(double deg, int r0, int r1, int width, uint32_t c)
{
	lv_obj_t *l = lv_line_create(face);
	lv_obj_set_style_line_color(l, lv_color_hex(c), 0);
	lv_obj_set_style_line_width(l, width, 0);
	lv_obj_set_style_line_rounded(l, true, 0);
	aim(l, nlines++, deg, r0, r1);
	return l;
}
static void update_hands(void)
{
	if (cur_face == FACE_WATCH_ANALOG) {
		aim(hands[0], nlines - 3, (tm_now.tm_hour + tm_now.tm_min / 60.) * 30, 0, 112);
		aim(hands[1], nlines - 2, tm_now.tm_min * 6, 0, 190);
		if (animate_clock())
			aim(hands[2], nlines - 1, tm_now.tm_sec * 6, -32, 208);
	} else if (cur_face == FACE_ORBIT && animate_clock()) {
		lv_line_set_points(orbit_line, orbit_path, 2 + tm_now.tm_sec * 4);
	}
}
static void analog(void)
{
	const char *arabic[] = {"12", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"};
	const char *cal[] = {"▽", "I", "II", "", "4", "5", "", "7", "8", "", "X", "XI"};
	nlines = 0;
	for (int i = 0; i < 60; i++)
		line_at(i * 6, i % 5 ? 214 : 204, 222, i % 5 ? 2 : 6,
			i % 5	 ? 0x74747f
			: i % 15 ? W_
				 : cur_accent);
	for (int i = 0; i < 12; i++) {
		double a = (i * 30 - 90) * M_PI / 180;
		if (california && i % 3 == 0)
			line_at(i * 30, 152, 184, 13, i ? W_ : cur_accent);
		else
			text_at(face, semi(46), W_, california ? cal[i] : arabic[i], LV_ALIGN_CENTER,
				-160 + cos(a) * 168, sin(a) * 168);
	}
	hands[0] = line_at(0, 0, 112, 16, W_);
	hands[1] = line_at(0, 0, 190, 12, W_);
	hands[2] = line_at(0, -34, 208, 3, cur_accent);
	lv_obj_set_hidden(hands[2], !animate_clock());
	box(face, 231, 231, 18, 18, cur_accent, 10);
	update_hands();
	title(face, 514, 62, 274, today, 56, W_);
	weather_icon_at(face, 514, 204, 0);
	title(face, 586, 207, 192, temperature, 42, W_);
	title(face, 514, 349, 274, next_alarm_disp, 32, AMB);
}
static void seconds_track(void)
{
	if (!animate_clock())
		return;
	double len = 640 + 2 * M_PI * 218;
	for (int i = 0; i <= 240; i++) {
		double d = len * i / 240, x = 0, y = 0;
		if (d < 160) {
			x = d;
			y = -218;
		} else if (d < 160 + M_PI * 218) {
			double a = (d - 160) / 218 - M_PI / 2;
			x = 160 + 218 * cos(a);
			y = 218 * sin(a);
		} else if (d < 480 + M_PI * 218) {
			x = 320 + M_PI * 218 - d;
			y = 218;
		} else if (d < len - 160) {
			double a = (d - 480 - M_PI * 218) / 218 + M_PI / 2;
			x = -160 + 218 * cos(a);
			y = 218 * sin(a);
		} else {
			x = d - len;
			y = -218;
		}
		orbit_path[i] = (lv_point_precise_t){400 + x, 240 + y};
	}
	orbit_line = lv_line_create(face);
	lv_obj_set_style_line_color(orbit_line, lv_color_hex(0x26bfff), 0);
	lv_obj_set_style_line_width(orbit_line, 16, 0);
	lv_obj_set_style_line_rounded(orbit_line, true, 0);
	update_hands();
}
static void flap_frame(void *obj, int32_t v)
{
	lv_obj_t *flap = obj;
	int h = abs(v) * 158 / 100;
	lv_obj_set_height(flap, h);
	lv_obj_set_y(flap, v < 0 ? 158 - h : 158);
	lv_obj_set_hidden(lv_obj_get_child(flap, 0), v >= 0);
	lv_obj_set_hidden(lv_obj_get_child(flap, 1), v < 0);
	lv_obj_set_style_bg_color(flap, lv_color_hex(v < 0 ? 0x37322e : 0x211d1a), 0);
}
static void flip_card(int i, char old, char now, bool animate)
{
	int x = 20 + i * 186 + (i >= 2 ? 26 : 0);
	lv_obj_t *card = box(face, x, 26, 176, 316, 0x302b27, 16);
	lv_obj_set_style_clip_corner(card, true, 0);
	box(card, 0, 158, 176, 158, 0x211d1a, 0);
	char val[] = {now, 0}, prev[] = {old, 0};
	const lv_font_t *f = font("BarlowCondensed-SemiBold", 340);
	int y = 158 + 119 - (lv_font_get_line_height(f) - f->base_line);
	text_at(card, f, 0xf6ecd8, val, LV_ALIGN_TOP_MID, 0, y);
	if (animate) {
		lv_obj_t *bottom = box(card, 0, 158, 176, 158, 0x211d1a, 0);
		text_at(bottom, f, 0xf6ecd8, prev, LV_ALIGN_TOP_MID, 0, y - 158);
		lv_obj_t *flap = box(card, 0, 0, 176, 158, 0x36322d, 0);
		text_at(flap, f, 0xf6ecd8, prev, LV_ALIGN_TOP_MID, 0, y);
		text_at(flap, f, 0xf6ecd8, val, LV_ALIGN_TOP_MID, 0, y - 158);
		flap_frame(flap, -100);
		lv_anim_t a;
		lv_anim_init(&a);
		lv_anim_set_var(&a, flap);
		lv_anim_set_values(&a, -100, 100);
		lv_anim_set_exec_cb(&a, flap_frame);
		lv_anim_set_duration(&a, 500);
		lv_anim_set_delay(&a, (3 - i) * 83);
		lv_anim_start(&a);
	}
	box(card, 0, 156, 176, 5, 0x0b0907, 0);
}
static void nixie(int i, int d, bool animate)
{
	static lv_image_dsc_t tubes[10];
	lv_image_dsc_t *desc = &tubes[d];
	if (!desc->data) {
		char path[256];
		size_t n = 0;
		snprintf(path, sizeof path, ART_DIR "nixie/tube_%d.raw", d);
		void *bytes = read_file(path, &n);
		if (!bytes || n != 176 * 420 * 4) {
			free(bytes);
			return;
		}
		*desc = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC,
						    .cf = LV_COLOR_FORMAT_XRGB8888,
						    .w = 176,
						    .h = 420,
						    .stride = 704},
					 .data = bytes,
					 .data_size = n};
	}
	lv_obj_t *img = lv_image_create(face);
	lv_image_set_src(img, desc);
	lv_obj_set_pos(img, 24 + i * 172 + (i >= 2 ? 60 : 0), 0);
	if (animate)
		lv_obj_fade_in(img, 250, 0);
}
static void render_face(void)
{
	static char old[6];
	static int previous = -1;
	bool changing = previous == cur_face && animate_clock() && home_visible();
	lv_obj_clean(face);
	foot = mod_sp_lbl = anim_icon = NULL;
	backdrop();
	char hour[8], mins[8], four[8], date[64], detail[130];
	int h = time_12h ? ((tm_now.tm_hour + 11) % 12 + 1) : tm_now.tm_hour;
	snprintf(hour, sizeof hour, "%02d", h);
	snprintf(mins, sizeof mins, "%02d", tm_now.tm_min);
	snprintf(four, sizeof four, "%02d%02d", h, tm_now.tm_min);
	changing = changing && strcmp(old, four);
	strftime(date, sizeof date, "%A, %B %e", &tm_now);
	switch (cur_face) {
	case FACE_WATCH_ANALOG:
		analog();
		break;
	case FACE_WATCH_MODULAR: {
		digits(face, "Bold", 236, hour, 186, 46, .62, .2, cur_accent);
		digits(face, "Bold", 236, mins, 186, 262, .62, .2, W_);
		lv_obj_t *p = box(face, 384, 24, 392, 200, CARD, 28);
		weather_icon_at(p, 18, 18, 1);
		title(p, 132, 20, 244, temperature, 68, W_);
		title(p, 22, 140, 212, strstr(w_text, "  ") ? strstr(w_text, "  ") + 2 : "Weather", 23, G_);
		text_at(p, f_tiny, G_, hi_lo, LV_ALIGN_BOTTOM_RIGHT, -20, -32);
		bind_click(p, quick_action, 2);
		p = box(face, 384, 240, 188, 216, CARD, 28);
		bind_click(p, quick_action, 0);
		text_at(p, &lv_font_montserrat_28, AMB, LV_SYMBOL_BELL, LV_ALIGN_TOP_LEFT, 20, 20);
		title(p, 18, 106, 160, *next_alarm_disp ? next_alarm_disp : "Alarms", 24, W_);
		title(p, 18, 155, 160, today, 23, G_);
		p = box(face, 588, 240, 188, 216, CARD, 28);
		bind_click(p, quick_action, 1);
		text_at(p, &lv_font_montserrat_28, GRN, LV_SYMBOL_AUDIO, LV_ALIGN_TOP_LEFT, 20, 20);
		mod_sp_lbl = title(p, 18, 106, 154, media_active() ? media.title : "Spotify", 25, W_);
		title(p, 18, 155, 154, "Music", 23, G_);
		break;
	}
	case FACE_ORBIT:
		seconds_track();
		digits(face, "Bold", 196, walltime, 400, 148, .62, .27, W_);
		snprintf(detail, sizeof detail, "%.24s    %s    %s", today, temperature, next_alarm_disp);
		text_at(face, semi(29), G_, detail, LV_ALIGN_TOP_MID, 0, 316);
		break;
	case FACE_HORIZON:
		digits(face, "SemiBold", 212, walltime, 400, 148, .62, .27, W_);
		break;
	case FACE_CLASSIC:
		digits(face, "Light", 240, walltime, 400, 110, .62, .27, W_);
		break;
	case FACE_NUMERALS_DUO:
		digits(face, "Black", 300, hour, 205, 84, .63, .2, cur_accent);
		digits(face, "Black", 300, mins, 595, 84, .63, .2, W_);
		break;
	case FACE_FLOAT:
		digits(face, "Black", 325, four, 400, 88, .56, .2, cur_accent);
		break;
	case FACE_STANDBY_NIGHT:
		digits(face, "Medium", 270, walltime, 400, 100, .60, .27, RED);
		break;
	case FACE_FLIP:
	case FACE_NIXIE:
		for (int i = 0; i < 4; i++) {
			bool animate = changing && old[i] != four[i];
			if (cur_face == FACE_FLIP)
				flip_card(i, old[i], four[i], animate);
			else
				nixie(i, four[i] - '0', animate);
		}
		break;
	case FACE_WORDS: {
		char grid[4][11];
		uint8_t on[4][10];
		words_grid(tm_now.tm_hour, tm_now.tm_min, grid, on);
		lv_obj_t *p = box(face, 0, 0, PW, PH, 0x041912, 0);
		for (int i = 0; i < 4; i++)
			for (int j = 0; j < 10; j++) {
				char ch[2] = {grid[i][j], 0};
				lv_obj_t *l = text_at(p, font("BarlowSemiCondensed-SemiBold", 98),
						      !on[i][j]	      ? 0x1c4238
						      : on[i][j] == 1 ? 0xe6fff4
								      : cur_accent,
						      ch, LV_ALIGN_CENTER, -342 + 76 * j, -190 + 99 * i);
				if (changing && on[i][j])
					lv_obj_fade_in(l, 400, 0);
			}
		break;
	}
	default:
		digits(face, "ExtraBold", 264, walltime, 400, 84, .63, .29, cur_accent);
		break;
	}
	previous = cur_face;
	COPY(old, four);
	if (cur_face == FACE_ORBIT || cur_face == FACE_WATCH_ANALOG || cur_face == FACE_WATCH_MODULAR)
		return;
	int y = cur_face == FACE_NIXIE || cur_face == FACE_WORDS ? 412 : cur_face == FACE_HORIZON ? 398 : 360;
	foot = box(face, 0, y, 800, 66, 0, 0);
	lv_obj_set_style_bg_opa(foot, 0, 0);
	uint32_t col = cur_face == FACE_NIXIE ? 0xd89a68 : cur_face == FACE_FLIP ? 0xf6ecd8 : W_;
	if (cur_face == FACE_CLASSIC)
		text_at(foot, semi(36), G_, date, LV_ALIGN_CENTER, 0, 0);
	else if (cur_face == FACE_STANDBY_NIGHT)
		text_at(foot, semi(34), 0xc42a20, next_alarm_disp, LV_ALIGN_CENTER, 0, 0);
	else {
		char left[96];
		snprintf(left, sizeof left, "%s%s", today,
			 !time_12h		? ""
			 : tm_now.tm_hour >= 12 ? "   PM"
						: "   AM");
		text_at(foot, semi(30), col, left, LV_ALIGN_LEFT_MID, 26, 0);
		if (cur_face == FACE_HORIZON && sunrise && sunset) {
			bool day = time(NULL) >= sunrise && time(NULL) < sunset;
			time_t t = day ? sunset : sunrise;
			char timebuf[40];
			strftime(timebuf, sizeof timebuf, time_12h ? "%l:%M" : "%H:%M", localtime(&t));
			snprintf(detail, sizeof detail, "%s %s", day ? "Sunset" : "Sunrise", timebuf);
			text_at(foot, semi(29), 0xffe2b8, detail, LV_ALIGN_CENTER, 0, 0);
		} else if (*w_cond) {
			weather_icon_at(foot, 313, 5, 0);
			text_at(foot, semi(34), col, temperature, LV_ALIGN_CENTER, 25, 0);
		}
		if (*next_alarm_disp) {
			snprintf(detail, sizeof detail, LV_SYMBOL_BELL "  %s", next_alarm_disp);
			text_at(foot, semi(27), col, detail, LV_ALIGN_RIGHT_MID, -24, 0);
		}
	}
	if (!lv_obj_is_hidden(np_pill) && cur_face != FACE_WORDS && cur_face != FACE_NIXIE)
		lv_obj_set_hidden(foot, true);
}
