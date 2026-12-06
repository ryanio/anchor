#include "ui.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

#include "glyphs.h"
#include "net.h"
#include "view.h"

namespace ui {

static_assert(GLYPH_CELL == glyphs::CELL,
              "ui::GLYPH_CELL and the generated atlas disagree. Regenerate with "
              "tools/glyphs/generate.py, or change the constant to match it.");

static_assert(sizeof(Palette) == 10 * sizeof(uint16_t),
              "ui::Palette has padding in it, so setPalette cannot tell two palettes apart with "
              "memcmp. Keep every member a uint16_t, or compare the fields one at a time.");

namespace {

constexpr uint8_t BRIGHTNESS = 110;

// flint's own scheme, kept as the struct so that a default constructed Palette
// and the ten variables below cannot drift apart. constexpr is what makes those
// ten constant initialised: another translation unit is allowed to build a table
// out of ui::BG at static init time, and initialising these dynamically would
// turn that into an order of initialisation race that only shows on one target.
constexpr Palette DEFAULTS{};

uint8_t spinnerFrame = 0;

// Row 0 sits at the top of the screen until a title moves it down, and the
// body stops above the status bar unless the view owns the whole panel.
int contentTop_ = 0;
int contentBottom_ = BODY_H;

int rowY(int row)
{
	return contentTop_ + row * LINE_H;
}

// Fits text into a width by dropping characters and ending in a period, which
// reads better than a hard cut on a screen this narrow.
// A key written as [ok] in any text drawn here is drawn as a keycap: its name inside a one pixel
// rounded border. A hint then reads as a key to go and find on the keyboard rather than as another
// word in the sentence, which is what "enter scans again" in plain text failed to do.
constexpr int KEYCAP_PAD = 3;    // between the border and the name, each side
constexpr int KEYCAP_SPACE = 1;  // outside the border, each side
constexpr size_t SEGMENT_MAX = 48;

bool hasKeycaps(const char *text)
{
	const char *open = strchr(text, '[');
	return open != nullptr && strchr(open, ']') != nullptr;
}

// Cuts the next run off text: a keycap name when text starts with a closed bracket, plain text up to
// the next bracket otherwise. Returns false at the end.
bool nextSegment(const char *&text, char *out, bool &keycap)
{
	if (*text == '\0') {
		return false;
	}
	const char *close = *text == '[' ? strchr(text, ']') : nullptr;
	const char *from = close != nullptr ? text + 1 : text;
	const char *to = close;
	if (to == nullptr) {
		const char *open = strchr(text + 1, '[');
		to = open != nullptr ? open : text + strlen(text);
	}
	size_t n = (size_t)(to - from);
	if (n > SEGMENT_MAX - 1) {
		n = SEGMENT_MAX - 1;
	}
	memcpy(out, from, n);
	out[n] = '\0';
	keycap = close != nullptr;
	text = close != nullptr ? close + 1 : to;
	return true;
}

int keycapTextWidth(M5GFX &g, const char *text)
{
	int width = 0;
	char segment[SEGMENT_MAX];
	bool keycap = false;
	while (nextSegment(text, segment, keycap)) {
		width += g.textWidth(segment) + (keycap ? 2 * (KEYCAP_PAD + KEYCAP_SPACE) : 0);
	}
	return width;
}

// The same text with the brackets taken out, for when the keycaps do not fit.
void plainText(const char *text, char *out, size_t n)
{
	size_t at = 0;
	for (; *text != '\0' && at + 1 < n; text++) {
		if (*text != '[' && *text != ']') {
			out[at++] = *text;
		}
	}
	out[at] = '\0';
}

// The box stays inside the band its text is drawn in, because each row clears only its own band
// and a border reaching into the next one would be left behind. On the 16 px font that band is a
// 15 px row with the text a pixel down inside it. On the 8 px font the box starts two pixels above
// where the text would have been, and the text moves up one, which centres it in an 11 px box.
bool smallFont(M5GFX &g)
{
	return g.fontHeight() < 12;
}

void drawKeycapText(M5GFX &g, const char *text, int left, int y, uint16_t color,
                    uint16_t background)
{
	const int height = smallFont(g) ? 11 : LINE_H;
	y -= smallFont(g) ? 2 : 0;
	const textdatum_t datum = g.getTextDatum();
	g.setTextDatum(textdatum_t::top_left);
	g.setTextColor(color, background);
	char segment[SEGMENT_MAX];
	bool keycap = false;
	int x = left;
	while (nextSegment(text, segment, keycap)) {
		const int w = g.textWidth(segment);
		if (keycap) {
			const int boxW = w + 2 * KEYCAP_PAD;
			g.drawRoundRect(x + KEYCAP_SPACE, y, boxW, height, 3, color);
			g.drawString(segment, x + KEYCAP_SPACE + KEYCAP_PAD, y + 1);
			x += boxW + 2 * KEYCAP_SPACE;
		} else {
			g.drawString(segment, x, y + 1);
			x += w;
		}
	}
	g.setTextDatum(datum);
}

int leftFor(int x, int width, textdatum_t datum)
{
	if (datum == textdatum_t::top_center) {
		return x - width / 2;
	}
	if (datum == textdatum_t::top_right) {
		return x - width;
	}
	return x;
}

void drawClipped(const char *text, int x, int y, int maxWidth, uint16_t color, uint16_t background,
                 textdatum_t datum)
{
	M5GFX &g = gfx();
	char plain[SEGMENT_MAX * 2];
	if (hasKeycaps(text)) {
		const int width = keycapTextWidth(g, text);
		if (width <= maxWidth) {
			drawKeycapText(g, text, leftFor(x, width, datum), y, color, background);
			return;
		}
		plainText(text, plain, sizeof(plain));
		text = plain;
	}
	g.setTextColor(color, background);
	g.setTextDatum(datum);
	if (g.textWidth(text) <= maxWidth) {
		g.drawString(text, x, y);
		return;
	}
	String cut(text);
	while (cut.length() > 1 && g.textWidth((cut + ".").c_str()) > maxWidth) {
		cut.remove(cut.length() - 1);
	}
	cut += ".";
	g.drawString(cut.c_str(), x, y);
}

uint16_t radioColor()
{
	switch (net::state()) {
		case net::Wifi::Online:
			return GOOD;
		case net::Wifi::Joining:
			return WARN;
		case net::Wifi::Failed:
			return BAD;
		default:
			return DIM;
	}
}

}  // namespace

uint16_t BG = DEFAULTS.bg;
uint16_t FG = DEFAULTS.fg;
uint16_t DIM = DEFAULTS.dim;
uint16_t RULE = DEFAULTS.rule;
uint16_t BAR = DEFAULTS.bar;
uint16_t PANEL = DEFAULTS.panel;
uint16_t CORAL = DEFAULTS.accent;
uint16_t GOOD = DEFAULTS.good;
uint16_t WARN = DEFAULTS.warn;
uint16_t BAD = DEFAULTS.bad;

Palette palette()
{
	// Built from the ten variables rather than from a copy kept beside them,
	// so there is one answer to what colour the screen is and it is the one the
	// screen was drawn with.
	Palette p;
	p.bg = BG;
	p.fg = FG;
	p.dim = DIM;
	p.rule = RULE;
	p.bar = BAR;
	p.panel = PANEL;
	p.accent = CORAL;
	p.good = GOOD;
	p.warn = WARN;
	p.bad = BAD;
	return p;
}

void setPalette(const Palette &p)
{
	const Palette now = palette();
	if (memcmp(&now, &p, sizeof(Palette)) == 0) {
		return;
	}
	BG = p.bg;
	FG = p.fg;
	DIM = p.dim;
	RULE = p.rule;
	BAR = p.bar;
	PANEL = p.panel;
	CORAL = p.accent;
	GOOD = p.good;
	WARN = p.warn;
	BAD = p.bad;
	// Whatever is on the panel was drawn in the old colours, and nothing else is
	// going to ask for it again: a view repaints when its own data changes, and
	// the menu when it moves. Without this the new scheme arrives a card and a
	// row at a time, which looks like a seam that half works.
	view::repaint();
}

M5GFX &gfx()
{
	return M5Cardputer.Display;
}

void begin()
{
	M5GFX &g = gfx();
	g.setRotation(1);
	g.setBrightness(BRIGHTNESS);
	g.setTextWrap(false);
	g.setTextSize(1);
	g.fillScreen(BG);
}

uint16_t hsl(float h, float s, float l)
{
	h = fmodf(h, 360.0f);
	if (h < 0.0f) {
		h += 360.0f;
	}
	s = constrain(s, 0.0f, 1.0f);
	l = constrain(l, 0.0f, 1.0f);

	const float c = (1.0f - fabsf(2.0f * l - 1.0f)) * s;
	const float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
	const float m = l - c / 2.0f;

	float r = 0.0f, g = 0.0f, b = 0.0f;
	if (h < 60.0f) {
		r = c;
		g = x;
	} else if (h < 120.0f) {
		r = x;
		g = c;
	} else if (h < 180.0f) {
		g = c;
		b = x;
	} else if (h < 240.0f) {
		g = x;
		b = c;
	} else if (h < 300.0f) {
		r = x;
		b = c;
	} else {
		r = c;
		b = x;
	}

	return rgb565((uint8_t)lroundf((r + m) * 255.0f), (uint8_t)lroundf((g + m) * 255.0f),
	              (uint8_t)lroundf((b + m) * 255.0f));
}

bool parseHsl(const char *css, uint16_t &out)
{
	if (css == nullptr) {
		return false;
	}
	const char *p = strchr(css, '(');
	if (p == nullptr) {
		return false;
	}
	p++;

	float v[3] = {0.0f, 0.0f, 0.0f};
	int n = 0;
	while (*p != '\0' && n < 3) {
		while (*p == ' ' || *p == ',' || *p == '/') {
			p++;
		}
		char *end = nullptr;
		const float f = strtof(p, &end);
		if (end == p) {
			break;
		}
		v[n++] = f;
		p = end;
		// Skip the unit: a percent sign, or deg / rad / turn on the hue.
		while (*p == '%' || isalpha((unsigned char)*p)) {
			p++;
		}
	}
	if (n < 3) {
		return false;
	}
	out = hsl(v[0], v[1] / 100.0f, v[2] / 100.0f);
	return true;
}

void clearBody(uint16_t background)
{
	contentTop_ = 0;
	contentBottom_ = BODY_H;
	gfx().fillRect(0, 0, W, BODY_H, background);
}

void clearAll(uint16_t background)
{
	contentTop_ = 0;
	contentBottom_ = H;
	gfx().fillScreen(background);
}

int contentTop()
{
	return contentTop_;
}

int rows()
{
	return (contentBottom_ - contentTop_) / LINE_H;
}

void title(const char *text, uint16_t color)
{
	M5GFX &g = gfx();
	g.fillRect(0, 0, W, TITLE_H, BG);
	g.setFont(&fonts::Font2);
	drawClipped(text, 3, 0, W - 6, color, BG, textdatum_t::top_left);
	// A descender in the title reaches the row above TITLE_H, so the rule sits
	// one lower than it looks like it should: at TITLE_H - 2 the tail of a p or
	// a g lands on the line.
	g.drawFastHLine(0, TITLE_H - 1, W, RULE);
	contentTop_ = TITLE_H;
}

void header(const char *text, const char *right, uint16_t rightColor)
{
	M5GFX &g = gfx();
	g.fillRect(0, 0, W, TITLE_H, BG);
	int titleRoom = W - 8;
	if (right != nullptr && right[0] != '\0') {
		g.setFont(&fonts::Font0);
		const int width = hasKeycaps(right) ? keycapTextWidth(g, right) : (int)g.textWidth(right);
		const int room = width < W / 2 ? width : W / 2;
		drawClipped(right, W - 4, 5, room, rightColor, BG, textdatum_t::top_right);
		titleRoom -= room + 8;
	}
	g.setFont(&fonts::Font2);
	drawClipped(text, 4, 1, titleRoom, CORAL, BG, textdatum_t::top_left);
	g.drawFastHLine(0, TITLE_H - 1, W, RULE);
	contentTop_ = TITLE_H;
}

void hint(const char *left, const char *right)
{
	M5GFX &g = gfx();
	g.fillRect(0, HINT_Y, W, HINT_H, BG);
	g.setFont(&fonts::Font0);
	int rightWidth = 0;
	if (right != nullptr && right[0] != '\0') {
		rightWidth = hasKeycaps(right) ? keycapTextWidth(g, right) : (int)g.textWidth(right);
		drawClipped(right, W - 4, HINT_Y + 1, W - 8, DIM, BG, textdatum_t::top_right);
	}
	if (left != nullptr && left[0] != '\0') {
		drawClipped(left, 4, HINT_Y + 1, W - 8 - rightWidth - (rightWidth > 0 ? 8 : 0), DIM, BG,
		            textdatum_t::top_left);
	}
	if (contentBottom_ > HINT_Y) {
		contentBottom_ = HINT_Y;
	}
}

void line(int row, const char *text, uint16_t color, int x)
{
	if (row < 0) {
		return;
	}
	const int y = rowY(row);
	if (y + LINE_H > contentBottom_) {
		return;
	}
	M5GFX &g = gfx();
	g.fillRect(0, y, W, LINE_H, BG);
	g.setFont(&fonts::Font2);
	drawClipped(text, x, y, W - x - 3, color, BG, textdatum_t::top_left);
}

void clip(const char *text, int x, int y, int maxWidth, uint16_t color, uint16_t background,
          textdatum_t datum)
{
	drawClipped(text, x, y, maxWidth, color, background, datum);
}

void text(const char *text, int x, int y, uint16_t color, textdatum_t datum)
{
	drawClipped(text, x, y, W, color, BG, datum);
}

void lineAt(int y, const char *text, uint16_t color, textdatum_t datum)
{
	M5GFX &g = gfx();
	g.setFont(&fonts::Font2);
	const int x =
	    datum == textdatum_t::top_center ? W / 2 : (datum == textdatum_t::top_right ? W - 3 : 3);
	drawClipped(text, x, y, W - 6, color, BG, datum);
}

void bigNumber(const char *text, uint16_t color, const char *suffix, int y)
{
	M5GFX &g = gfx();
	const lgfx::IFont *fonts_by_size[] = {&fonts::DejaVu40, &fonts::DejaVu24, &fonts::Font2};

	const int suffixWidth = [&]() {
		if (suffix == nullptr) {
			return 0;
		}
		g.setFont(&fonts::Font2);
		return (int)g.textWidth(suffix) + 6;
	}();

	const lgfx::IFont *chosen = fonts_by_size[2];
	int numberWidth = 0;
	for (const lgfx::IFont *f : fonts_by_size) {
		g.setFont(f);
		numberWidth = g.textWidth(text);
		if (numberWidth + suffixWidth <= W - 8) {
			chosen = f;
			break;
		}
	}

	g.setFont(chosen);
	const int height = g.fontHeight();
	g.fillRect(0, y, W, min(height + 4, contentBottom_ - y), BG);

	const int left = (W - (numberWidth + suffixWidth)) / 2;
	g.setTextColor(color, BG);
	g.setTextDatum(textdatum_t::top_left);
	g.drawString(text, left, y);

	if (suffix != nullptr) {
		g.setFont(&fonts::Font2);
		g.setTextColor(DIM, BG);
		g.drawString(suffix, left + numberWidth + 6, y + height - g.fontHeight() - 2);
	}
}

void banner(int y, int h, uint16_t color)
{
	if (y >= contentBottom_) {
		return;
	}
	gfx().fillRect(0, y, W, min(h, contentBottom_ - y), color);
}

bool parseColor(const char *css, uint16_t &out)
{
	if (css == nullptr || css[0] == '\0') {
		return false;
	}
	if (css[0] != '#') {
		return parseHsl(css, out);
	}

	const char *digits = css + 1;
	const size_t length = strlen(digits);
	if (length != 3 && length != 6) {
		return false;
	}
	uint8_t channel[3] = {0, 0, 0};
	for (int i = 0; i < 3; i++) {
		char pair[3] = {0, 0, 0};
		if (length == 3) {
			pair[0] = pair[1] = digits[i];  // #0f8 is #00ff88
		} else {
			pair[0] = digits[i * 2];
			pair[1] = digits[i * 2 + 1];
		}
		if (!isxdigit((unsigned char)pair[0]) || !isxdigit((unsigned char)pair[1])) {
			return false;
		}
		channel[i] = (uint8_t)strtol(pair, nullptr, 16);
	}
	out = rgb565(channel[0], channel[1], channel[2]);
	return true;
}

void icon(const icons::Icon &art, int x, int y, uint16_t color)
{
	if (art.data == nullptr) {
		return;
	}
	gfx().drawBitmap(x, y, art.data, art.width, art.height, color);
}

void icon(uint8_t id, int x, int y, uint16_t color)
{
	if (id >= icons::COUNT) {
		return;
	}
	icon(icons::ALL[id], x, y, color);
}

bool glyph(uint32_t codepoint, int x, int y, uint16_t color)
{
	// The atlas is sorted, so this is a binary search.
	int lo = 0;
	int hi = glyphs::COUNT - 1;
	while (lo <= hi) {
		const int mid = (lo + hi) / 2;
		const uint32_t at = glyphs::CODEPOINTS[mid];
		if (at == codepoint) {
			gfx().drawBitmap(x, y, glyphs::BITMAPS[mid], glyphs::CELL, glyphs::CELL, color);
			return true;
		}
		if (at < codepoint) {
			lo = mid + 1;
		} else {
			hi = mid - 1;
		}
	}
	return false;
}

uint32_t nextCodepoint(const char *&text)
{
	const uint8_t c = (uint8_t)*text;
	if (c == 0) {
		return 0;
	}
	int extra = 0;
	uint32_t point = c;
	if (c >= 0xF0) {
		extra = 3;
		point = c & 0x07;
	} else if (c >= 0xE0) {
		extra = 2;
		point = c & 0x0F;
	} else if (c >= 0xC0) {
		extra = 1;
		point = c & 0x1F;
	}
	text++;
	for (int i = 0; i < extra; i++) {
		if (((uint8_t)*text & 0xC0) != 0x80) {
			return 0xFFFD;  // truncated, and a replacement is better than a loop
		}
		point = (point << 6) | ((uint8_t)*text & 0x3F);
		text++;
	}
	return point;
}

void card(int x, int y, int w, int h, bool selected)
{
	M5GFX &g = gfx();
	g.fillRoundRect(x, y, w, h, 4, selected ? CORAL : PANEL);
	if (!selected) {
		g.drawRoundRect(x, y, w, h, 4, RULE);
	}
}

void message(const char *headline, const char *detail, uint16_t color)
{
	M5GFX &g = gfx();
	clearBody();
	g.setFont(&fonts::Font2);
	drawClipped(headline, W / 2, contentBottom_ / 2 - (detail == nullptr ? 8 : 16), W - 8, color,
	            BG, textdatum_t::top_center);
	if (detail != nullptr) {
		g.setFont(&fonts::Font0);
		drawClipped(detail, W / 2, contentBottom_ / 2 + 6, W - 8, DIM, BG, textdatum_t::top_center);
	}
}

void spinner(int x, int y, uint16_t color, uint16_t background)
{
	M5GFX &g = gfx();
	constexpr int dots = 8;
	constexpr int radius = 7;
	for (int i = 0; i < dots; i++) {
		const float a = (float)i * (2.0f * PI / dots);
		const int px = x + (int)lroundf(cosf(a) * radius);
		const int py = y + (int)lroundf(sinf(a) * radius);
		const bool lit = i == (spinnerFrame % dots);
		// Every cell is painted to its full size each frame, lit or not, so a
		// caller can animate this in place. Clearing the body eight times a
		// second to move one dot is a strobe on the panel.
		g.fillCircle(px, py, 2, lit ? color : background);
		if (!lit) {
			g.fillCircle(px, py, 1, RULE);
		}
	}
	spinnerFrame++;
}

void statusBar(const char *source, const char *note)
{
	M5GFX &g = gfx();
	const int top = H - STATUS_H;
	g.fillRect(0, top, W, STATUS_H, BAR);
	g.drawFastHLine(0, top, W, RULE);
	g.setFont(&fonts::Font0);
	g.setTextSize(1);

	if (source != nullptr) {
		g.setTextColor(DIM, BAR);
		g.setTextDatum(textdatum_t::top_left);
		g.drawString(source, 3, top + 3);
	}

	// Battery on the right. M5Unified answers -1 on hardware it cannot read,
	// which is a dash rather than a zero.
	const int level = M5.Power.getBatteryLevel();
	const bool charging = M5.Power.isCharging() == m5::Power_Class::is_charging;
	char battery[10];
	if (level < 0) {
		snprintf(battery, sizeof(battery), "--");
	} else {
		snprintf(battery, sizeof(battery), "%s%d%%", charging ? "+" : "",
		         (int)constrain(level, 0, 100));
	}
	const uint16_t batteryColor =
	    charging ? GOOD : (level < 0 ? DIM : (level > 40 ? FG : (level > 15 ? WARN : BAD)));
	g.setTextColor(batteryColor, BAR);
	g.setTextDatum(textdatum_t::top_right);
	g.drawString(battery, W - 3, top + 3);
	const int batteryWidth = g.textWidth(battery);

	// Radio state as one dot, left of the battery.
	const int dotX = W - 8 - batteryWidth;
	g.fillCircle(dotX, top + 6, 2, radioColor());

	if (note != nullptr && note[0] != '\0') {
		const int left = 3 + g.textWidth(source == nullptr ? "" : source) + 6;
		const int width = dotX - 5 - left;
		char plain[96];
		if (width > 20 && hasKeycaps(note)) {
			if (keycapTextWidth(g, note) <= width) {
				drawKeycapText(g, note, left, top + 2, FG, BAR);
				return;
			}
			plainText(note, plain, sizeof(plain));
			note = plain;
		}
		if (width > 20) {
			g.setTextColor(FG, BAR);
			g.setTextDatum(textdatum_t::top_left);
			String cut(note);
			while (cut.length() > 1 && (int)g.textWidth(cut.c_str()) > width) {
				cut.remove(cut.length() - 1);
			}
			g.drawString(cut.c_str(), left, top + 3);
		}
	}
}

void small(int x, int y, const char *text, uint16_t color)
{
	const int room = (W - 3 - x) / 6;
	if (room <= 0) {
		return;
	}
	M5GFX &g = gfx();
	g.setFont(&fonts::Font0);
	char plain[96];
	if (hasKeycaps(text)) {
		if (x + keycapTextWidth(g, text) <= W - 3) {
			drawKeycapText(g, text, x, y, color, BG);
			return;
		}
		plainText(text, plain, sizeof(plain));
		text = plain;
	}
	char cut[48];
	if ((int)strlen(text) > room) {
		const int keep = room - 1 < (int)sizeof(cut) - 2 ? room - 1 : (int)sizeof(cut) - 2;
		memcpy(cut, text, keep);
		cut[keep] = '.';
		cut[keep + 1] = '\0';
		text = cut;
	}
	g.setTextColor(color, BG);
	g.setTextDatum(textdatum_t::top_left);
	g.drawString(text, x, y);
}

int wrap(const char *text, int chars, char lines[][WRAP_MAX], int maxLines)
{
	if (chars > WRAP_MAX - 1) {
		chars = WRAP_MAX - 1;
	}
	int count = 0;
	int at = 0;
	const int len = (int)strlen(text);
	while (at < len && count < maxLines) {
		int take = len - at;
		if (take > chars) {
			take = chars;
			int space = take;
			while (space > 0 && text[at + space] != ' ') {
				space--;
			}
			if (space > 0) {
				take = space;
			}
		}
		memcpy(lines[count], text + at, take);
		lines[count][take] = '\0';
		count++;
		at += take;
		while (at < len && text[at] == ' ') {
			at++;
		}
	}
	return count;
}

void usd(float value, char *out, size_t n)
{
	if (value <= 0) {
		snprintf(out, n, "unknown");
	} else if (value >= 1e9f) {
		snprintf(out, n, "$%.2fB", value / 1e9f);
	} else if (value >= 1e6f) {
		snprintf(out, n, "$%.2fM", value / 1e6f);
	} else if (value >= 1e3f) {
		snprintf(out, n, "$%.1fK", value / 1e3f);
	} else {
		snprintf(out, n, "$%.0f", value);
	}
}

void fit(const char *text, int budget, char *out, size_t n)
{
	M5GFX &g = gfx();
	g.setFont(&fonts::Font2);
	snprintf(out, n, "%s", text);
	while (out[0] != '\0' && (int)g.textWidth(out) > budget) {
		out[strlen(out) - 1] = '\0';
	}
}

void asciify(const char *src, char *out, size_t n)
{
	size_t at = 0;
	while (*src != '\0' && at + 1 < n) {
		const uint8_t c = (uint8_t)*src;
		if (c < 0x80) {
			out[at++] = *src++;
			continue;
		}
		const uint8_t next = (uint8_t)src[1];
		if (c == 0xC2 && next == 0xB7) {  // a middle dot, which separates two halves
			out[at++] = '|';
			src += 2;
			continue;
		}
		if (c == 0xE2 && next == 0x80) {
			const uint8_t last = (uint8_t)src[2];
			if (last == 0x99 || last == 0x98) {
				out[at++] = '\'';
			} else if (last == 0x9C || last == 0x9D) {
				out[at++] = '"';
			} else if (last == 0x93 || last == 0x94) {
				// An en or em dash. Anchor draws one where a reading is
				// missing, so dropping it would turn no answer into a blank,
				// which reads as a different thing entirely.
				out[at++] = '-';
			}
			src += 3;
			continue;
		}
		// Some other multibyte run: step over its continuation bytes.
		src++;
		while (((uint8_t)*src & 0xC0) == 0x80) {
			src++;
		}
	}
	out[at] = '\0';
}

}  // namespace ui
