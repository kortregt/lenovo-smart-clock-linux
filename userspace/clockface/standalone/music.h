/* A selection goes through the alarm editor so Cancel leaves the saved alarm alone. */
struct song {
	char uri[160], name[128], sub[128];
};
static struct song tracks[MAX_SP_ITEMS], selection, playlist;
static int picking;
static enum view return_list, playlist_origin;
static char query[128];
static lv_obj_t *keyboard, *input, *music_list, *status_label;
static void browse(enum view v), music_results(int kind, char *body);
static void back_tracks(lv_event_t *e)
{
	browse(playlist_origin);
}
static void back_library(lv_event_t *e)
{
	browse(MUSIC);
}
static void back_music(lv_event_t *e)
{
	browse(return_list);
}
static void exit_music(lv_event_t *e)
{
	if (picking)
		sounds();
	else
		home();
}
static void search_tab(lv_event_t *e)
{
	query[0] = 0;
	browse(SEARCH);
}
static void use_selection(void)
{
	COPY(draft.source_type, "spotify");
	COPY(draft.spotify_uri, selection.uri);
	COPY(draft.source_disp, selection.name);
	draft.daily_shuffle = !strstr(selection.uri, ":track:");
	draft.enabled = true;
	picking = 0;
	edit_alarm();
}
static void choose_target(lv_event_t *e)
{
	begin_edit(user_id(e));
	use_selection();
}
static void alarm_for_selection(void)
{
	if (picking) {
		use_selection();
		return;
	}
	screen(TARGET);
	header("Back", back_music, "Wake to music");
	load_alarms_file();
	if (n_alarms < MAX_ALARMS)
		button(page, 620, 10, 156, 64, "+ New", CARD, AMB, choose_target, -1);
	lv_obj_t *list = listbox(page, 88);
	for (int i = 0; i < n_alarms; i++) {
		char when[40], label[220];
		fmt_hm_str(when, sizeof when, al_recs[i].hour, al_recs[i].minute);
		snprintf(label, sizeof label, "%s    %s    %s", when, al_recs[i].label, al_recs[i].days);
		button(list, 24, 94 * i, 752, 84, label, CARD, W_, choose_target, i);
	}
}
static void play(const char *uri, bool shuffle)
{
	char b[320];
	snprintf(b, sizeof b, "{\"uri\":\"%s\",\"shuffle\":%s}", uri, shuffle ? "true" : "false");
	show_toast("Starting Spotify…");
	post("/api/spotify/play", b, START_PLAY);
}
static void playlist_action(lv_event_t *e)
{
	if (user_id(e) == 0)
		play(playlist.uri, true);
	else {
		selection = playlist;
		return_list = TRACKS;
		alarm_for_selection();
	}
}
static void song_action(lv_event_t *e)
{
	char b[256];
	switch (user_id(e)) {
	case 0:
		play(selection.uri, false);
		break;
	case 1:
		snprintf(b, sizeof b, "{\"track_uri\":\"%s\",\"liked\":true}", selection.uri);
		post("/api/spotify/like", b, LIKE);
		break;
	case 2:
		browse(ADD_TO);
		break;
	case 3:
		alarm_for_selection();
		break;
	}
}
static void item_tap(lv_event_t *e)
{
	struct song item = tracks[user_id(e)];
	if (view == ADD_TO) {
		char b[480];
		snprintf(b, sizeof b, "{\"track_uri\":\"%s\",\"playlist_uri\":\"%s\"}", selection.uri,
			 item.uri);
		post("/api/spotify/playlist/add", b, ADD_TRACK);
		browse(return_list);
	} else if (!strstr(item.uri, ":track:")) {
		playlist_origin = view;
		playlist = item;
		browse(TRACKS);
	} else {
		selection = item;
		return_list = view;
		if (picking) {
			use_selection();
			return;
		}
		screen(ACTIONS);
		title(page, 28, 14, 600, item.name, 32, W_);
		title(page, 28, 58, 600, item.sub, 25, G_);
		button(page, 634, 16, 142, 68, "Close", CARD, W_, back_music, 0);
		const char *opts[] = {LV_SYMBOL_PLAY "  Play now", LV_SYMBOL_PLUS "  Add to Liked Songs",
				      LV_SYMBOL_LIST "  Add to playlist",
				      LV_SYMBOL_BELL "  Wake to this song"};
		for (int k = 0; k < 4; k++)
			button(page, 24 + k % 2 * 384, 112 + k / 2 * 176, 368, 160, opts[k], CARD,
			       k == 3 ? AMB : W_, song_action, k);
	}
}
static void show_keyboard(lv_event_t *e)
{
	lv_obj_set_hidden(keyboard, false);
	lv_obj_move_foreground(keyboard);
}
static void do_search(lv_event_t *e)
{
	if (e && lv_event_get_code(e) == LV_EVENT_CANCEL) {
		lv_obj_set_hidden(keyboard, true);
		return;
	}
	COPY(query, lv_textarea_get_text(input));
	if (!*query)
		return;
	lv_obj_set_hidden(keyboard, true);
	lv_obj_clean(music_list);
	lv_obj_set_hidden(status_label, false);
	lv_label_set_text(status_label, "Searching…");
	char enc[384], path[420];
	url_encode(query, enc, sizeof enc);
	snprintf(path, sizeof path, "/api/ui/search?q=%s", enc);
	http_get_async(SEARCH, path);
}
static void browse(enum view v)
{
	screen(v);
	bool root = v == MUSIC || v == SEARCH;
	button(page, 20, 10, 136, 64, root ? (picking ? "Sounds" : "Clock") : "Back", CARD, W_,
	       root	     ? exit_music
	       : v == ADD_TO ? back_music
			     : back_tracks,
	       0);
	if (root) {
		button(page, 168, 10, 194, 64, "Playlists", v == MUSIC ? GRN : CARD, v == MUSIC ? 0 : W_,
		       back_library, 0);
		button(page, 374, 10, 164, 64, "Search", v == SEARCH ? GRN : CARD, v == SEARCH ? 0 : W_,
		       search_tab, 0);
		if (picking)
			title(page, 566, 26, 230, "Pick alarm music", 23, AMB);
		else if (media_active())
			button(page, 550, 10, 226, 64, "Now playing", CARD, GRN, on_pill_tap, 0);
	} else if (v == TRACKS) {
		title(page, 170, 24, 272, playlist.name, 27, W_);
		button(page, 448, 10, 156, 64, "Shuffle", GRN, 0, playlist_action, 0);
		button(page, 616, 10, 160, 64, LV_SYMBOL_BELL " Alarm", CARD, AMB, playlist_action, 1);
	} else
		title(page, 180, 22, 596, "Add to playlist", 32, W_);
	music_list = listbox(page, v == SEARCH ? 174 : 88);
	status_label = text_at(page, semi(26), G_, "Loading…", LV_ALIGN_CENTER, 0, 20);
	if (v == SEARCH) {
		input = lv_textarea_create(page);
		lv_textarea_set_one_line(input, true);
		lv_obj_set_style_text_font(input, f_tiny, 0);
		lv_obj_set_pos(input, 24, 92);
		lv_obj_set_size(input, 586, 66);
		lv_textarea_set_max_length(input, 80);
		lv_textarea_set_placeholder_text(input, "Find a song or playlist");
		lv_textarea_set_text(input, query);
		lv_obj_add_event_cb(input, show_keyboard, LV_EVENT_CLICKED, NULL);
		button(page, 624, 92, 152, 66, "Search", CARD, GRN, do_search, 0);
		keyboard = lv_keyboard_create(page);
		lv_keyboard_set_textarea(keyboard, input);
		lv_obj_set_size(keyboard, 800, 306);
		lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
		lv_obj_set_style_text_font(keyboard, f_tiny, LV_PART_ITEMS);
		lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x101012), 0);
		lv_obj_set_style_bg_color(keyboard, lv_color_hex(CARD2), LV_PART_ITEMS);
		lv_obj_set_style_text_color(keyboard, lv_color_hex(W_), LV_PART_ITEMS);
		lv_obj_set_style_bg_color(input, lv_color_hex(CARD), 0);
		lv_obj_set_style_text_color(input, lv_color_hex(W_), 0);
		lv_obj_add_event_cb(keyboard, do_search, LV_EVENT_READY, NULL);
		lv_obj_add_event_cb(keyboard, do_search, LV_EVENT_CANCEL, NULL);
		lv_obj_set_hidden(status_label, true);
		if (*query)
			do_search(NULL);
	} else if (v == TRACKS) {
		char enc[350], path[420];
		url_encode(playlist.uri, enc, sizeof enc);
		snprintf(path, sizeof path, "/api/ui/tracks?uri=%s", enc);
		http_get_async(v, path);
	} else
		http_get_async(v, v == MUSIC ? "/api/ui/playlists" : "/api/ui/playlists?editable=1");
}
static void open_spotify(int picker)
{
	picking = picker;
	browse(MUSIC);
}
static void music_results(int kind, char *body)
{
	if (view != kind)
		return;
	if (body && !strncmp(body, "ERROR ", 6)) {
		lv_label_set_text(status_label, body + 6);
		return;
	}
	if (!body || !strncmp(body, "DISCONNECTED", 12)) {
		lv_label_set_text(status_label, "In Spotify, select Smart Clock from your devices.");
		return;
	}
	int n = 0;
	char *p;
	for (char *line = strtok_r(body, "\n", &p); line && n < MAX_SP_ITEMS;
	     line = strtok_r(NULL, "\n", &p)) {
		char *name = strchr(line, '|');
		if (!name)
			continue;
		*name++ = 0;
		char *sub = strchr(name, '|');
		if (!sub)
			continue;
		*sub++ = 0;
		COPY(tracks[n].uri, line);
		COPY(tracks[n].name, name);
		COPY(tracks[n].sub, sub);
		lv_obj_t *b = box(music_list, 24, n * 96, 752, 90, CARD, 20);
		bind_click(b, item_tap, n);
		text_at(b, &lv_font_montserrat_28, GRN,
			strstr(line, ":track:") ? LV_SYMBOL_AUDIO : LV_SYMBOL_LIST, LV_ALIGN_LEFT_MID, 18, 0);
		title(b, 74, 8, 598, name, 28, W_);
		title(b, 74, 47, 598, sub, 22, G_);
		text_at(b, semi(28), G_, strstr(line, ":track:") && !picking ? "•••" : LV_SYMBOL_RIGHT,
			LV_ALIGN_RIGHT_MID, -22, 0);
		n++;
	}
	if (n)
		lv_obj_set_hidden(status_label, true);
	else
		lv_label_set_text(status_label, kind == ADD_TO ? "No editable playlists found"
							       : "No results yet · Try again");
}
