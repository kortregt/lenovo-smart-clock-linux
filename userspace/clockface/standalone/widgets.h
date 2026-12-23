/* Each size shares the underlying font file. TinyTTF keeps a pointer to its bytes. */
static lv_font_t *font(const char *name, int size)
{
	static struct {
		const char *name;
		void *bytes;
		size_t length;
	} files[12];
	static struct {
		int file, size;
		lv_font_t *font;
	} fonts[64];
	int k = 0, i = 0;
	while (k < 12 && files[k].name && strcmp(files[k].name, name))
		k++;
	if (k == 12)
		return (lv_font_t *)&lv_font_montserrat_28;
	if (!files[k].name) {
		char path[256];
		snprintf(path, sizeof path, ART_DIR "fonts/%s%s.ttf",
			 strncmp(name, "Barlow", 6) ? "InterDisplay-" : "", name);
		files[k].bytes = read_file(path, &files[k].length);
		files[k].name = name;
	}
	if (!files[k].bytes)
		return (lv_font_t *)&lv_font_montserrat_28;
	while (i < 64 && fonts[i].font) {
		if (fonts[i].file == k && fonts[i].size == size)
			return fonts[i].font;
		i++;
	}
	if (i == 64)
		return (lv_font_t *)&lv_font_montserrat_28;
	lv_font_t *f = lv_tiny_ttf_create_data(files[k].bytes, files[k].length, size);
	if (!f)
		return (lv_font_t *)&lv_font_montserrat_28;
	f->fallback = &lv_font_montserrat_28;
	fonts[i].font = f;
	fonts[i].size = size;
	fonts[i].file = k;
	return f;
}
#define semi(sz) font("SemiBold", sz)
#define user_id(e) ((int)(intptr_t)lv_event_get_user_data(e))
static lv_obj_t *text_at(lv_obj_t *p, const lv_font_t *f, uint32_t c, const char *text, lv_align_t a, int x,
			 int y)
{
	lv_obj_t *l = mk_label(p, f, c);
	lv_label_set_text(l, text);
	lv_obj_align(l, a, x, y);
	return l;
}
static lv_obj_t *title(lv_obj_t *p, int x, int y, int width, const char *text, int size, uint32_t c)
{
	lv_obj_t *l = text_at(p, semi(size), c, text, LV_ALIGN_TOP_LEFT, x, y);
	lv_obj_set_size(l, width, lv_font_get_line_height(semi(size)));
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	return l;
}
static lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, uint32_t c, int r)
{
	lv_obj_t *o = lv_obj_create(p);
	lv_obj_remove_style_all(o);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_scrollable(o, false);
	lv_obj_set_clickable(o, false);
	lv_obj_set_style_radius(o, r, 0);
	lv_obj_set_style_bg_color(o, lv_color_hex(c), 0);
	lv_obj_set_style_bg_opa(o, 255, 0);
	return o;
}
static void bind_click(lv_obj_t *o, lv_event_cb_t cb, int id)
{
	lv_obj_set_clickable(o, true);
	lv_obj_set_style_bg_color(o, lv_color_hex(0x48484a), LV_STATE_PRESSED);
	lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, (void *)(intptr_t)id);
}
static lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, const char *s, uint32_t bg, uint32_t fg,
			lv_event_cb_t cb, int id)
{
	lv_obj_t *o = box(p, x, y, w, h, bg, LV_MIN(28, h / 2));
	bind_click(o, cb, id);
	lv_obj_t *l = text_at(o, semi(26), fg, s, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_width(l, w - 12);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_height(l, lv_font_get_line_height(semi(26)));
	return o;
}
static void outline(lv_obj_t *o, uint32_t c)
{
	lv_obj_set_style_outline_color(o, lv_color_hex(c), 0);
	lv_obj_set_style_outline_width(o, 4, 0);
	lv_obj_set_style_outline_pad(o, 3, 0);
}
static lv_obj_t *listbox(lv_obj_t *p, int y)
{
	lv_obj_t *o = box(p, 0, y, 800, 480 - y, 0, 0);
	lv_obj_set_scrollable(o, true);
	lv_obj_set_clickable(o, true);
	lv_obj_set_scroll_dir(o, LV_DIR_VER);
	lv_obj_set_style_pad_bottom(o, 16, 0);
	return o;
}
static void toggle(lv_obj_t *p, int x, int y, bool on)
{
	lv_obj_t *sw = box(p, x, y, 80, 50, on ? GRN : 0x48484a, 25);
	box(sw, on ? 34 : 4, 4, 42, 42, 0xffffff, 21);
}
static void copy_text(char *dst, size_t n, const char *s)
{
	size_t len = strlen(s);
	if (len >= n) {
		len = n - 1;
		while (len && (s[len] & 0xc0) == 0x80)
			len--;
	}
	memcpy(dst, s, len);
	dst[len] = 0;
}
#define COPY(dst, src) copy_text(dst, sizeof(dst), src)
static lv_obj_t *touch_keyboard(lv_obj_t *input)
{
	lv_obj_t *keyboard = lv_keyboard_create(page);
	lv_keyboard_set_textarea(keyboard, input);
	lv_obj_set_size(keyboard, 800, 306);
	lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
	lv_obj_set_style_text_font(keyboard, f_tiny, LV_PART_ITEMS);
	lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x101012), 0);
	lv_obj_set_style_bg_color(keyboard, lv_color_hex(CARD2), LV_PART_ITEMS);
	lv_obj_set_style_text_color(keyboard, lv_color_hex(W_), LV_PART_ITEMS);
	return keyboard;
}
