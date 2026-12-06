#include "os.h"

#include <M5Cardputer.h>
#include <stdio.h>

#include "../../party/party_game.h"
#include "../../party/party_radio.h"
#include "store.h"
#include "ui.h"

namespace os {

namespace {

constexpr const char *SOUND_KEY = "os.sound";
constexpr const char *BRIGHT_KEY = "os.bright";
constexpr const char *AVATAR_KEY = "party.avatar";  // Party's key from before Me existed
constexpr const char *OLD_FLOOR_BEST_KEY = "floor.best";
constexpr uint8_t LEVELS[BRIGHTNESS_LEVELS] = {50, 110, 200};
constexpr const char *LEVEL_NAMES[BRIGHTNESS_LEVELS] = {"low", "medium", "high"};

shell::PlayerStats loaded;
bool statsRead = false;

// NVS here holds strings and numbers, so the stats bytes are kept as hex: thirty characters.
void saveStats()
{
	uint8_t bytes[shell::STATS_BYTES];
	shell::encodeStats(loaded, bytes);
	char hex[shell::STATS_BYTES * 2 + 1];
	for (size_t i = 0; i < shell::STATS_BYTES; i++) {
		snprintf(hex + i * 2, 3, "%02x", bytes[i]);
	}
	store::setString(shell::STATS_KEY, String(hex));
}

int nibble(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	return -1;
}

void readStats()
{
	if (statsRead) {
		return;
	}
	statsRead = true;
	const String hex = store::getString(shell::STATS_KEY, "");
	uint8_t bytes[shell::STATS_BYTES];
	bool ok = hex.length() == shell::STATS_BYTES * 2;
	for (size_t i = 0; ok && i < shell::STATS_BYTES; i++) {
		const int hi = nibble(hex[i * 2]);
		const int lo = nibble(hex[i * 2 + 1]);
		ok = hi >= 0 && lo >= 0;
		bytes[i] = (uint8_t)(hi << 4 | lo);
	}
	if (!ok || !shell::decodeStats(bytes, shell::STATS_BYTES, loaded)) {
		loaded = shell::PlayerStats{};
	}
	// Floor Guess kept its own best streak before there were stats. Carry it over once.
	const int32_t oldBest = store::getInt(OLD_FLOOR_BEST_KEY, 0);
	if (oldBest > (int32_t)loaded.floorBest) {
		loaded.floorBest = (uint16_t)(oldBest > 0xFFFF ? 0xFFFF : oldBest);
		saveStats();
	}
	if (oldBest > 0) {
		store::remove(OLD_FLOOR_BEST_KEY);
	}
}

Note queue[6];
uint8_t queueLen = 0;
uint8_t queueAt = 0;
uint32_t queueDue = 0;
bool speakerUp = false;

}  // namespace

// Read once: play() asks on every note and NVS is not where a per-note answer should come from.
int8_t soundCache = -1;

bool soundOn()
{
	if (soundCache < 0) {
		soundCache = store::getBool(SOUND_KEY, true) ? 1 : 0;
	}
	return soundCache == 1;
}

void setSound(bool on)
{
	soundCache = on ? 1 : 0;
	store::setBool(SOUND_KEY, on);
	if (!on) {
		stopSound();
	}
}

uint8_t brightness()
{
	const int32_t level = store::getInt(BRIGHT_KEY, 1);
	return (uint8_t)(level < 0 || level >= BRIGHTNESS_LEVELS ? 1 : level);
}

void setBrightness(uint8_t level)
{
	level = level % BRIGHTNESS_LEVELS;
	store::setInt(BRIGHT_KEY, level);
	ui::gfx().setBrightness(LEVELS[level]);
}

const char *brightnessName(uint8_t level)
{
	return LEVEL_NAMES[level % BRIGHTNESS_LEVELS];
}

void applySettings()
{
	ui::gfx().setBrightness(LEVELS[brightness()]);
}

uint8_t avatar()
{
	const int32_t saved = store::getInt(AVATAR_KEY, -1);
	if (saved >= 0) {
		return (uint8_t)(saved % party::AVATAR_COUNT);
	}
	// A starting name from the unit's own id, so two units handed out side by side differ. Kept once
	// worked out, so Me and Party never disagree about it.
	const uint32_t uid = party_radio::selfId();
	const uint8_t a = party::defaultAvatar(uid);
	if (uid != 0) {
		store::setInt(AVATAR_KEY, a);
	}
	return a;
}

void setAvatar(uint8_t a)
{
	store::setInt(AVATAR_KEY, a % party::AVATAR_COUNT);
}

const char *name()
{
	return party::avatarName(avatar());
}

uint16_t avatarColour(uint8_t a)
{
	switch (party::avatarTone(a)) {
		case 0: return ui::CORAL;
		case 1: return ui::GOOD;
		case 2: return ui::WARN;
		case 3: return ui::FG;
		default: return ui::BAD;
	}
}

const shell::PlayerStats &stats()
{
	readStats();
	return loaded;
}

void recordPartyGame(uint32_t points, bool won)
{
	readStats();
	shell::recordPartyGame(loaded, points, won);
	saveStats();
}

bool recordFloorAnswer(bool right, uint16_t streak)
{
	readStats();
	const bool best = shell::recordFloorAnswer(loaded, right, streak);
	saveStats();
	return best;
}

void play(std::initializer_list<Note> notes)
{
	if (!soundOn()) {
		return;
	}
	if (!speakerUp) {
		M5Cardputer.Speaker.begin();
		M5Cardputer.Speaker.setVolume(80);
		speakerUp = true;
	}
	queueLen = 0;
	for (const Note &n : notes) {
		if (queueLen < sizeof(queue) / sizeof(queue[0])) {
			queue[queueLen++] = n;
		}
	}
	queueAt = 0;
	queueDue = millis();
	tickSound();
}

void tickSound()
{
	if (queueAt >= queueLen || (int32_t)(millis() - queueDue) < 0) {
		return;
	}
	const Note &n = queue[queueAt++];
	if (n.hz > 0 && soundOn()) {
		M5Cardputer.Speaker.tone(n.hz, n.ms);
	}
	queueDue = millis() + n.ms + 20;
}

void stopSound()
{
	queueLen = queueAt = 0;
	if (speakerUp) {
		M5Cardputer.Speaker.stop();
	}
}

void tap()
{
	play({{988.0f, 40}});
}

void right()
{
	play({{1046.5f, 70}, {1568.0f, 120}});
}

void wrong()
{
	play({{233.1f, 90}, {174.6f, 200}});
}

void win()
{
	play({{1046.5f, 110}, {1318.5f, 110}, {1568.0f, 110}, {2093.0f, 320}});
}

void menuRow(int index, const char *label, const char *detail, bool selected, uint16_t detailColour)
{
	M5GFX &g = ui::gfx();
	const int y = ROWS_TOP + index * ROW_PITCH;
	const uint16_t ground = selected ? ui::PANEL : ui::BG;
	g.fillRect(0, y - 1, ui::W, ROW_H + 2, ui::BG);
	g.fillRect(2, y, ui::W - 4, ROW_H, ground);
	if (selected) {
		g.fillRect(3, y + 2, 3, ROW_H - 4, ui::CORAL);
	}
	char number[3];
	snprintf(number, sizeof(number), "%d", index + 1);
	g.setFont(&fonts::Font2);
	const int middle = y + ROW_H / 2;
	ui::clip(number, 12, middle, 12, selected ? ui::CORAL : ui::DIM, ground, textdatum_t::middle_left);
	int room = ui::W - 32 - 6;
	if (detail != nullptr && detail[0] != '\0') {
		g.setFont(&fonts::Font0);
		const int width = (int)g.textWidth(detail);
		const int detailRoom = width < 120 ? width : 120;
		ui::clip(detail, ui::W - 8, middle, detailRoom, detailColour, ground, textdatum_t::middle_right);
		room -= detailRoom + 8;
	}
	g.setFont(&fonts::Font2);
	ui::clip(label, 28, middle, room, ui::FG, ground, textdatum_t::middle_left);
}

}  // namespace os
