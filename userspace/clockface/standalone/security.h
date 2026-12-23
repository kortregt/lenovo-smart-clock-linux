/* Local only. clockd and browsers cannot submit Developer Mode commands. */
static char pin_digits[7], pin_first[7], admin_note[96];
static int has_pin, dev_left, bt_left, pin_wait;
static char bt_macs[32][18], phone_ids[12][13];
static int bt_count;
static lv_obj_t *pin_mask, *pin_heading, *security_note;
static void privacy(lv_event_t *e);
static void clear_pin(void)
{
	memset(pin_digits, 0, sizeof pin_digits);
	memset(pin_first, 0, sizeof pin_first);
}

#ifdef HEADLESS_TEST
static char test_admin[80];
#endif
static bool admin_request(const char *msg)
{
#ifdef HEADLESS_TEST
	snprintf(test_admin, sizeof test_admin, "%s", msg);
	return true;
#else
	struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = HARDWARE_DIR "admin.sock"};
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0);
	if (fd < 0)
		return false;
	ssize_t sent = sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&addr, sizeof addr);
	close(fd);
	return sent == (ssize_t)strlen(msg);
#endif
}

static void read_security(void)
{
	FILE *f = fopen(HARDWARE_DIR "security", "r");
	has_pin = dev_left = bt_left = pin_wait = bt_count = 0;
	strcpy(admin_note, "Security service unavailable");
	if (!f)
		return;
	if (fscanf(f, "%d %d %d %d\n", &has_pin, &dev_left, &bt_left, &pin_wait) == 4 &&
	    fgets(admin_note, sizeof admin_note, f)) {
		admin_note[strcspn(admin_note, "\n")] = 0;
		while (bt_count < 32 && fscanf(f, "%17s", bt_macs[bt_count]) == 1)
			bt_count++;
	}
	fclose(f);
}
static void pin_key(lv_event_t *e)
{
	int k = user_id(e), n = strlen(pin_digits);
	if (k == 10) {
		if (n)
			pin_digits[--n] = 0;
	} else if (k == 11) {
		if (n != 6)
			return;
		if (!has_pin && !*pin_first) {
			strcpy(pin_first, pin_digits);
			memset(pin_digits, 0, sizeof pin_digits);
			lv_label_set_text(pin_heading, "Confirm your PIN");
		} else if (!has_pin && strcmp(pin_digits, pin_first)) {
			clear_pin();
			lv_label_set_text(pin_heading, "Mismatch. Start again");
		} else {
			char msg[32];
			if (has_pin)
				snprintf(msg, sizeof msg, "unlock %s", pin_digits);
			else
				snprintf(msg, sizeof msg, "create %s %s", pin_first, pin_digits);
			bool sent = admin_request(msg);
			memset(msg, 0, sizeof msg);
			privacy(NULL);
			lv_label_set_text(security_note, sent ? "Checking PIN..." : "Security service unavailable");
			return;
		}
	} else if (n < 6) {
		pin_digits[n] = '0' + k;
	}
	char mask[] = "------";
	memset(mask, '*', strlen(pin_digits));
	lv_label_set_text(pin_mask, mask);
}
static void developer(lv_event_t *e)
{
	if (dev_left) {
		admin_request("lock");
		return;
	}
	if (pin_wait)
		return;
	screen(PIN_ENTRY);
	header("Cancel", privacy, "Developer Mode");
	pin_heading = title(page, 35, 136, 355, has_pin ? "Enter your PIN" : "Create a 6-digit PIN", 30, W_);
	pin_mask = title(page, 35, 200, 330, "------", 48, AMB);
	title(page, 35, 294, 350, "Enables key-only root SSH", 24, W_);
	title(page, 35, 328, 350, "for 15 minutes.", 24, G_);
	const char *keys[] = {"1","2","3","4","5","6","7","8","9","Delete","0","OK"};
	for (int i = 0; i < 12; i++)
		button(page, 390 + (i % 3) * 130, 90 + (i / 3) * 94, 122, 84, keys[i], CARD,
		       i == 11 ? AMB : W_, pin_key, i < 9 ? i + 1 : i == 9 ? 10 : i == 10 ? 0 : 11);
}
static void forget_phone(lv_event_t *e)
{
	char body[48];
	snprintf(body, sizeof body, "{\"id\":\"%s\"}", phone_ids[user_id(e)]);
	http_post_async("/api/phones/revoke", body);
}
static void bluetooth_action(lv_event_t *e)
{
	int k = user_id(e);
	char msg[48];
	if (k < 0)
		admin_request(bt_left ? "close" : "pair");
	else {
		snprintf(msg, sizeof msg, "%s %s", k % 2 ? "remove" : "trust", bt_macs[k / 2]);
		admin_request(msg);
	}
}
static void back_system(lv_event_t *e)
{
	settings(SYSTEM);
}
static void security_status(void)
{
	char status[128];
	if (pin_wait)
		snprintf(status, sizeof status, "Try again in %d s", pin_wait);
	else if (dev_left || bt_left)
		snprintf(status, sizeof status, "SSH %02d:%02d     Bluetooth pairing %02d:%02d",
			 dev_left / 60, dev_left % 60, bt_left / 60, bt_left % 60);
	else
		snprintf(status, sizeof status, "%s", admin_note);
	lv_label_set_text(security_note, status);
}
static void privacy(lv_event_t *e)
{
	screen(PRIVACY);
	read_security();
	header("System", back_system, "Privacy & security");
	security_note = title(page, 32, 90, 730, "", 26, AMB);
	security_status();
	button(page, 28, 133, 366, 74, dev_left ? "Lock Developer Mode" : "Developer Mode", CARD, W_, developer, 0);
	button(page, 406, 133, 366, 74, bt_left ? "End pairing" : "Pair Bluetooth · 2 min", CARD, W_, bluetooth_action, -1);
	lv_obj_t *list = listbox(page, 225);
	title(list, 32, 0, 710, "Paired phones", 24, G_);
	int y = 40, count = 0;
	FILE *f = fopen(RUNTIME_DIR "phones", "r");
	if (f) {
		char name[24];
		while (count < 12 && fscanf(f, "%12[0-9a-f] %20[^\n]\n", phone_ids[count], name) == 2) {
			char line[64];
			snprintf(line, sizeof line, "%s  ·  %.6s", name, phone_ids[count]);
			title(list, 32, y + 14, 530, line, 26, W_);
			button(list, 582, y, 190, 64, "Unpair", CARD, AMB, forget_phone, count++);
			y += 72;
		}
		fclose(f);
	}
	if (!count) {
		title(list, 32, y, 730, "No paired phones", 25, W_);
		y += 48;
	}
	title(list, 32, y, 720, "Bluetooth devices", 24, G_);
	y += 40;
	if (!bt_count)
		title(list, 32, y, 720, "No paired devices", 25, W_);
	for (int i = 0; i < bt_count; i++, y += 72) {
		title(list, 32, y + 14, 400, bt_macs[i], 25, W_);
		button(list, 432, y, 156, 64, "Trust", CARD, W_, bluetooth_action, 2 * i);
		button(list, 600, y, 172, 64, "Remove", CARD, AMB, bluetooth_action, 2 * i + 1);
	}
}
static void poll_security(void)
{
	static struct timespec state, phones;
	if (view != PRIVACY)
		return;
	bool redraw = file_changed(RUNTIME_DIR "phones", &phones);
	if (file_changed(HARDWARE_DIR "security", &state)) {
		int dev = dev_left, bt = bt_left, count = bt_count;
		read_security();
		redraw |= !!dev != !!dev_left || !!bt != !!bt_left || count != bt_count;
		security_status();
	}
	if (redraw)
		privacy(NULL);
}
