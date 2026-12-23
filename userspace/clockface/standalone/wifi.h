/* Keep the SSID bytes separate from the text displayed on the touchscreen. */
struct wifi_network {
	char hex[65], name[33];
	bool secured;
};
static struct wifi_network wifi_networks[32];
static int wifi_count, wifi_selected;
static lv_obj_t *wifi_password;
static char wifi_status[128];

static void wifi_scan(lv_event_t *e);
static void wifi_choose(lv_event_t *e);

static void wifi_list(lv_event_t *e)
{
	screen(WIFI);
	button(page, 20, 10, 152, 64, LV_SYMBOL_LEFT " System", CARD, AMB, pick_settings, SYSTEM);
	text_at(page, semi(32), W_, "Wi-Fi", LV_ALIGN_TOP_MID, 0, 22);
	button(page, 616, 10, 164, 64, "Rescan", CARD, AMB, wifi_scan, 0);
	title(page, 32, 94, 736, wifi_status, 26, W_);
	lv_obj_t *list = listbox(page, 144);
	for (int i = 0; i < wifi_count; i++) {
		struct wifi_network *net = &wifi_networks[i];
		lv_obj_t *row = box(list, 24, i * 82, 752, 76, CARD, 20);
		bind_click(row, wifi_choose, i);
		title(row, 20, 20, 525, net->name, 28, W_);
		text_at(row, semi(23), AMB, net->secured ? "Password  " LV_SYMBOL_RIGHT
							  : "Open  " LV_SYMBOL_RIGHT,
			LV_ALIGN_RIGHT_MID, -24, 0);
	}
}
static void wifi_request(enum view kind, const char *body)
{
	screen(kind);
	button(page, 20, 10, 152, 64, LV_SYMBOL_LEFT " System", CARD, AMB, pick_settings, SYSTEM);
	text_at(page, semi(32), W_, kind == WIFI ? "Scanning for Wi-Fi…" : "Connecting…",
		LV_ALIGN_CENTER, 0, -24);
	if (kind == WIFI_JOIN)
		text_at(page, semi(26), G_, wifi_networks[wifi_selected].name, LV_ALIGN_CENTER, 0, 30);
	if (!page_request(kind, "/api/ui/wifi", body)) {
		COPY(wifi_status, "Wi-Fi unavailable. Try again.");
		wifi_list(NULL);
	}
}
static void wifi_scan(lv_event_t *e)
{
	wifi_count = 0;
	wifi_request(WIFI, "{\"action\":\"scan\"}");
}
static void wifi_connect(lv_event_t *e)
{
	struct wifi_network *net = &wifi_networks[wifi_selected];
	const char *password = net->secured ? lv_textarea_get_text(wifi_password) : "";
	if (net->secured && strlen(password) < 8) {
		show_toast("Enter at least 8 characters");
		return;
	}
	char escaped[132], body[320];
	json_escape(password, escaped, sizeof escaped);
	snprintf(body, sizeof body,
		 "{\"action\":\"connect\",\"ssid\":\"%s\",\"mode\":\"%s\",\"password\":\"%s\"}",
		 net->hex, net->secured ? "psk" : "open", escaped);
	wifi_request(WIFI_JOIN, body);
}
static void wifi_symbol(lv_event_t *e)
{
	lv_textarea_add_char(wifi_password, user_id(e));
}
static void wifi_choose(lv_event_t *e)
{
	wifi_selected = user_id(e);
	struct wifi_network *net = &wifi_networks[wifi_selected];
	screen(WIFI_INPUT);
	button(page, 20, 10, 152, 64, LV_SYMBOL_LEFT " Wi-Fi", CARD, AMB, wifi_list, 0);
	title(page, 194, 23, 402, net->name, 28, W_);
	button(page, 616, 10, 164, 64, "Connect", AMB, 0, wifi_connect, 0);
	if (!net->secured) {
		text_at(page, semi(32), W_, "This network is open.", LV_ALIGN_CENTER, 0, -24);
		text_at(page, semi(25), G_, "Only connect if you trust this network.", LV_ALIGN_CENTER, 0, 30);
		return;
	}
	wifi_password = lv_textarea_create(page);
	lv_textarea_set_one_line(wifi_password, true);
	lv_textarea_set_max_length(wifi_password, 63);
	lv_textarea_set_password_mode(wifi_password, true);
	lv_textarea_set_placeholder_text(wifi_password, "Wi-Fi password");
	lv_obj_set_style_text_font(wifi_password, f_tiny, 0);
	lv_obj_set_style_bg_color(wifi_password, lv_color_hex(CARD), 0);
	lv_obj_set_style_text_color(wifi_password, lv_color_hex(W_), 0);
	lv_obj_set_pos(wifi_password, 24, 92);
	lv_obj_set_size(wifi_password, 460, 66);
	/* Complete the printable ASCII set missing from LVGL's symbol keyboard. */
	const char *extra[] = {"^", "~", "\x60", "|"};
	for (int i = 0; i < 4; i++)
		button(page, 496 + i * 72, 92, 64, 66, extra[i], CARD, W_, wifi_symbol, extra[i][0]);
	lv_obj_t *kb = touch_keyboard(wifi_password);
	lv_obj_add_event_cb(kb, wifi_list, LV_EVENT_CANCEL, NULL);
	lv_obj_add_event_cb(wifi_password, wifi_connect, LV_EVENT_READY, NULL);
}
static void wifi_results(int kind, char *body)
{
	if (view != kind)
		return;
	if (body && !strncmp(body, "OK ", 3)) {
		COPY(cur_ip, body + 3);
		settings(SYSTEM);
		show_toast("Wi-Fi connected");
		return;
	}
	if (!body || strncmp(body, "LIST ", 5)) {
		COPY(wifi_status, body && !strncmp(body, "ERROR ", 6) ? body + 6 : "Wi-Fi unavailable. Try again.");
		wifi_list(NULL);
		return;
	}
	char *next, *summary = strtok_r(body + 5, "\n", &next);
	for (char *row = strtok_r(NULL, "\n", &next); row && wifi_count < 32; row = strtok_r(NULL, "\n", &next)) {
		char *mode = strchr(row, ' ');
		if (!mode)
			continue;
		*mode++ = 0;
		char *name = strchr(mode, ' ');
		if (!name)
			continue;
		*name++ = 0;
		struct wifi_network *net = &wifi_networks[wifi_count++];
		COPY(net->hex, row);
		COPY(net->name, name);
		net->secured = !strcmp(mode, "psk");
	}
	COPY(wifi_status, wifi_count && summary ? summary : "No supported networks found. Try Rescan.");
	wifi_list(NULL);
}
