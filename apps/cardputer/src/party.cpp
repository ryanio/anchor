#include <stdio.h>
#include <string.h>

#include <initializer_list>

#include "../../party/party_game.h"
#include "../../party/party_radio.h"
#include "store.h"
#include "ui.h"
#include "view.h"

// Party: Higher or Lower for a table of units, over ESP-NOW, with no router and no internet.
//
// One unit hosts a room ([H]); the others see it listed and join with its number. Every round shows
// two tokens from one dated deck and a question, "More 24h volume?"; everybody picks A or B within
// ten seconds, and the reveal shows both readings and who scored. Seven rounds, then a winner.
//
// This file only draws and reads keys. The rules and the protocol are `apps/party/party_game.h`,
// pure C++ that host/party_test.cpp plays on a desktop; the radio is `party_radio`, ESP-NOW on the
// unit and a table of bots in the simulator. Opening this view lends the radio to the party (flint's
// Wi-Fi is held, so nothing fetches), and leaving gives it back.
//
// Practice ([P] in the menu) is the same game against computer players: `party_radio` swaps
// ESP-NOW for `party_bots.h`'s in-memory room, this unit hosts, and three bots join. It needs no
// other unit, no radio and no network, which is the point at a venue whose Wi-Fi will not let a
// unit online. [del] leaves practice for the menu, and the real radio comes back.
//
// Every tick drains the radio, steps the room, sends what it produced, and repaints only when what
// is on screen would change: the whole body when the room changes, just the clock line when only
// the time does, so the countdown does not flicker the cards.
namespace {

using party::Phase;
using party::Player;
using party::RoomView;
using party::SeatView;

enum class Mode : uint8_t { Menu, Hosting, Joined };

Mode mode = Mode::Menu;
party::Host host;
party::Player player;
uint32_t uid = 0;
uint8_t avatar = 0;
bool radioUp = false;

constexpr const char *AVATAR_KEY = "party.avatar";

// What was last drawn, so tick() knows whether to ask for a repaint and draw() knows how much.
uint32_t drawnWhole = 0;
uint32_t drawnClock = 0;
bool whole = true;

// For sounds and the confetti: what the room looked like on the last pass.
Phase lastPhase = Phase::Lobby;
uint8_t lastRound = 0;
uint8_t lastSeats = 0;
uint32_t lastSecond = 0;
Player::Stage lastStage = Player::Stage::Browsing;
uint32_t finalAt = 0;
constexpr uint32_t CONFETTI_MS = 5000;

// ------------------------------------------------------------------------------------ sound
//
// The speaker the way Floor Guess drives it: tone() replaces whatever is playing, so a short queue
// waits in tick() for each note to end.
struct Note {
	float hz;
	uint16_t ms;
};
Note tune[6];
uint8_t tuneLen = 0;
uint8_t tuneAt = 0;
uint32_t tuneDue = 0;

void play(std::initializer_list<Note> notes)
{
	tuneLen = 0;
	for (const Note &n : notes) {
		if (tuneLen < 6) {
			tune[tuneLen++] = n;
		}
	}
	tuneAt = 0;
	tuneDue = millis();
}

void tickSound()
{
	if (tuneAt >= tuneLen || millis() < tuneDue) {
		return;
	}
	const Note &n = tune[tuneAt++];
	if (n.hz > 0) {
		M5Cardputer.Speaker.tone(n.hz, n.ms);
	}
	tuneDue = millis() + n.ms + 20;
}

// ------------------------------------------------------------------------------------- room

uint32_t now()
{
	return millis();
}

RoomView room()
{
	return mode == Mode::Hosting ? host.view(now()) : player.view(now());
}

uint16_t toneColour(uint8_t avatarIndex)
{
	switch (party::avatarTone(avatarIndex)) {
		case 0: return ui::CORAL;
		case 1: return ui::GOOD;
		case 2: return ui::WARN;
		case 3: return ui::FG;
		default: return ui::BAD;
	}
}

const char *hostName(const RoomView &v)
{
	const SeatView *h = party::hostSeat(v);
	return h != nullptr ? party::avatarName(h->avatar) : "the host";
}

void startHosting()
{
	if (!radioUp) {
		return;
	}
	const uint16_t code = (uint16_t)(((uid >> 16) ^ uid ^ millis()) | 1u);
	host.begin(uid, avatar, party::Device::Cardputer, code, uid ^ millis(), now());
	mode = Mode::Hosting;
	whole = true;
	play({{1046.5f, 60}, {1568.0f, 90}});
}

// Swap what party_radio is talking to: the real radio, or a practice room of bots. The listening
// player starts over, so rooms heard on one never show up on the other.
void reopenRadio(bool practice)
{
	party_radio::end();
	party_radio::setPractice(practice);
	radioUp = party_radio::begin();
	if (!radioUp && practice) {
		// Practice could not start (out of memory): back to the radio, and the menu says so.
		party_radio::setPractice(false);
		radioUp = party_radio::begin();
	}
	if (radioUp) {
		uid = party_radio::selfId();
	}
	player.begin(uid, avatar, party::Device::Cardputer, now());
}

void startPractice()
{
	reopenRadio(true);
	if (party_radio::practicing()) {
		startHosting();
	}
	view::repaint();
}

void backToMenu()
{
	if (mode == Mode::Hosting) {
		host.close();
	} else if (mode == Mode::Joined) {
		player.leave(now());
	}
	mode = Mode::Menu;
	whole = true;
}

// Out of practice, back to the menu on the real radio. The bots need no goodbye.
void leavePractice()
{
	backToMenu();
	party::Packet p;
	while (host.pop(p)) {
	}
	while (player.pop(p)) {
	}
	reopenRadio(false);
}

void pump()
{
	uint8_t data[party::MAX_PACKET];
	size_t len = 0;
	for (int i = 0; i < 24 && party_radio::receive(data, sizeof(data), len); i++) {
		if (mode == Mode::Hosting) {
			host.receive(data, len, now());
		} else {
			player.receive(data, len, now());
		}
	}
	if (mode == Mode::Hosting) {
		host.tick(now());
	}
	player.tick(now());
	party::Packet p;
	while (host.pop(p)) {
		party_radio::send(p.data, p.len);
	}
	while (player.pop(p)) {
		party_radio::send(p.data, p.len);
	}
}

// ------------------------------------------------------------------------------- what changed

uint32_t mix(uint32_t h, uint32_t v)
{
	h ^= v;
	return h * 16777619u;
}

uint32_t wholeKey(const RoomView &v)
{
	uint32_t h = 2166136261u;
	h = mix(h, (uint32_t)mode);
	h = mix(h, (uint32_t)player.stage());
	h = mix(h, avatar);
	h = mix(h, radioUp);
	h = mix(h, party_radio::practicing());
	h = mix(h, (uint32_t)v.phase);
	h = mix(h, v.round);
	h = mix(h, v.myChoice);
	h = mix(h, v.answer);
	h = mix(h, v.seatCount);
	for (uint8_t i = 0; i < v.seatCount; i++) {
		const SeatView &s = v.seats[i];
		h = mix(h, s.uid);
		h = mix(h, s.avatar);
		h = mix(h, s.score);
		h = mix(h, (uint32_t)s.connected | (uint32_t)s.answered << 1 | (uint32_t)s.correct << 2);
	}
	if (mode == Mode::Menu) {
		party::RoomInfo rooms[Player::MAX_ROOMS];
		const uint8_t n = player.rooms(rooms, now());
		h = mix(h, n);
		for (uint8_t i = 0; i < n; i++) {
			h = mix(h, rooms[i].room);
			h = mix(h, rooms[i].seats);
			h = mix(h, (uint32_t)rooms[i].phase);
		}
		h = mix(h, player.otherVersions() > 0);
	}
	return h;
}

// The parts that move on their own: the seconds, the timer bar, the confetti.
uint32_t clockKey(const RoomView &v)
{
	if (v.phase == Phase::Countdown || v.phase == Phase::Question) {
		return (v.remainingMs + 999) / 1000 * 1000 + v.remainingMs / 160;
	}
	if (v.phase == Phase::Final && now() - finalAt < CONFETTI_MS) {
		return now() / 120;
	}
	return 0;
}

// --------------------------------------------------------------------------------- drawing

constexpr int CARD_Y = 24;
constexpr int CARD_H = 62;
constexpr int CARD_W = 114;
constexpr int CARD_X[2] = {4, ui::W - 4 - CARD_W};
constexpr int LINE1_Y = 90;
constexpr int LINE2_Y = 110;

void header(const char *left, const char *right)
{
	M5GFX &g = ui::gfx();
	g.setFont(&fonts::Font2);
	ui::clip(left, 4, 1, 160, ui::CORAL, ui::BG, textdatum_t::top_left);
	g.setFont(&fonts::Font0);
	ui::clip(right, ui::W - 4, 5, 96, ui::DIM, ui::BG, textdatum_t::top_right);
	g.drawFastHLine(0, 17, ui::W, ui::RULE);
}

void avatarDot(int x, int y, uint8_t a, bool lit)
{
	M5GFX &g = ui::gfx();
	const uint16_t c = lit ? toneColour(a) : ui::RULE;
	g.fillCircle(x, y, 6, c);
	g.setFont(&fonts::Font0);
	char initial[2] = {party::avatarName(a)[0], 0};
	ui::clip(initial, x + 1, y - 3, 8, ui::BG, c, textdatum_t::top_center);
}

void bigCentre(const char *text, int y, uint16_t colour, const lgfx::IFont *font)
{
	ui::gfx().setFont(font);
	ui::clip(text, ui::W / 2, y, ui::W - 8, colour, ui::BG, textdatum_t::top_center);
}

void drawMenu()
{
	M5GFX &g = ui::gfx();
	header("Party", party::DATASET_DATE);
	g.setFont(&fonts::Font2);
	ui::clip("You are", 4, 21, 60, ui::DIM, ui::BG, textdatum_t::top_left);
	avatarDot(66, 28, avatar, true);
	g.setFont(&fonts::Font2);  // the dot draws its initial in a font of its own
	ui::clip(party::avatarName(avatar), 76, 21, 90, ui::FG, ui::BG, textdatum_t::top_left);
	g.setFont(&fonts::Font0);
	ui::clip("[<] [>] rename", ui::W - 4, 25, 90, ui::DIM, ui::BG, textdatum_t::top_right);

	g.setFont(&fonts::Font2);
	if (radioUp) {
		ui::clip("[H] host a room", 4, 40, 120, ui::CORAL, ui::BG, textdatum_t::top_left);
	} else {
		ui::clip("radio off", 4, 40, 120, ui::BAD, ui::BG, textdatum_t::top_left);
	}
	// Practice needs no radio, so it is offered either way.
	ui::clip("[P] practice", ui::W - 4, 40, 110, ui::CORAL, ui::BG, textdatum_t::top_right);
	g.setFont(&fonts::Font0);
	ui::clip("rooms nearby", 4, 61, 100, ui::DIM, ui::BG, textdatum_t::top_left);
	ui::clip(party_radio::describe(), ui::W - 4, 61, 120, ui::DIM, ui::BG, textdatum_t::top_right);
	g.drawFastHLine(4, 70, ui::W - 8, ui::RULE);

	party::RoomInfo rooms[Player::MAX_ROOMS];
	const uint8_t n = player.rooms(rooms, now());
	if (n == 0) {
		g.setFont(&fonts::Font2);
		ui::clip("listening...", 4, 76, 200, ui::DIM, ui::BG, textdatum_t::top_left);
	}
	for (uint8_t i = 0; i < n && i < 3; i++) {
		const int y = 74 + i * 15;
		char left[32];
		snprintf(left, sizeof(left), "[%u] %s's room", (unsigned)(i + 1), party::avatarName(rooms[i].hostAvatar));
		char right[24];
		if (!rooms[i].sameDeck) {
			snprintf(right, sizeof(right), "other deck");
		} else {
			snprintf(right, sizeof(right), "%u %s", (unsigned)rooms[i].seats,
			         rooms[i].phase == Phase::Lobby ? "waiting" : "playing");
		}
		g.setFont(&fonts::Font2);
		ui::clip(left, 4, y, 150, rooms[i].sameDeck ? ui::FG : ui::DIM, ui::BG, textdatum_t::top_left);
		g.setFont(&fonts::Font0);
		ui::clip(right, ui::W - 4, y + 4, 76, ui::DIM, ui::BG, textdatum_t::top_right);
	}
	g.setFont(&fonts::Font0);
	if (player.otherVersions() > 0 && n < 3) {
		ui::clip("a room on another version is nearby", 4, 113, ui::W - 8, ui::WARN, ui::BG,
		         textdatum_t::top_left);
	} else if (n < 3) {
		ui::clip("pick A or B, fastest right answer wins", 4, 113, ui::W - 8, ui::DIM, ui::BG,
		         textdatum_t::top_left);
	}
}

void drawLobby(const RoomView &v)
{
	M5GFX &g = ui::gfx();
	const bool practice = party_radio::practicing();
	char title[32];
	if (practice) {
		snprintf(title, sizeof(title), "Practice");
	} else {
		snprintf(title, sizeof(title), "%s's room", hostName(v));
	}
	char code[16];
	snprintf(code, sizeof(code), "room %04X", (unsigned)v.room);
	header(title, practice ? "vs computer" : code);
	for (uint8_t i = 0; i < v.seatCount; i++) {
		const SeatView &s = v.seats[i];
		const int x = 4 + (i % 2) * 118;
		const int y = 21 + (i / 2) * 17;
		avatarDot(x + 6, y + 7, s.avatar, s.connected);
		g.setFont(&fonts::Font2);
		const char *name = party::avatarName(s.avatar);
		ui::clip(name, x + 15, y, 62, s.connected ? ui::FG : ui::DIM, ui::BG, textdatum_t::top_left);
		// The tag sits right after its own name, so it never reads as the next column's.
		const int tagX = x + 15 + g.textWidth(name) + 4;
		g.setFont(&fonts::Font0);
		const char *tag = s.me ? "you" : (s.host ? "host" : (s.connected ? "" : "away"));
		ui::clip(tag, tagX, y + 4, x + 116 - tagX, s.me ? ui::CORAL : ui::DIM, ui::BG, textdatum_t::top_left);
	}
	g.setFont(&fonts::Font2);
	char line[40];
	if (v.hosting) {
		snprintf(line, sizeof(line), "[ok] start  (%u playing)", (unsigned)v.connectedCount);
		ui::clip(line, ui::W / 2, 93, ui::W - 8, ui::CORAL, ui::BG, textdatum_t::top_center);
	} else {
		snprintf(line, sizeof(line), "waiting for %s to start", hostName(v));
		ui::clip(line, ui::W / 2, 93, ui::W - 8, ui::DIM, ui::BG, textdatum_t::top_center);
	}
	g.setFont(&fonts::Font0);
	char deck[48];
	if (practice) {
		snprintf(deck, sizeof(deck), "deck %s   [del] quit", party::DATASET_DATE);
	} else {
		snprintf(deck, sizeof(deck), "deck: %s", party::DATASET_LABEL);
	}
	ui::clip(deck, ui::W / 2, 113, ui::W - 8, ui::DIM, ui::BG, textdatum_t::top_center);
}

void drawCountdown(const RoomView &v)
{
	char right[24];
	snprintf(right, sizeof(right), "%u rounds", (unsigned)v.rounds);
	header("Get ready", right);
	char digit[4];
	snprintf(digit, sizeof(digit), "%u", (unsigned)((v.remainingMs + 999) / 1000));
	ui::gfx().fillRect(0, 20, ui::W, 46, ui::BG);
	bigCentre(digit, 22, ui::CORAL, &fonts::DejaVu40);
	bigCentre("pick the bigger number", 72, ui::FG, &fonts::Font2);
	bigCentre("[a] or left for A    [b] or right for B", 96, ui::DIM, &fonts::Font0);
	char deck[48];
	snprintf(deck, sizeof(deck), "deck: %s", party::DATASET_LABEL);
	bigCentre(deck, 113, ui::DIM, &fonts::Font0);
}

// The question's first line and the timer bar under it: the only part a clock tick redraws.
void drawClock(const RoomView &v)
{
	M5GFX &g = ui::gfx();
	g.fillRect(0, 0, ui::W, 21, ui::BG);
	char q[12];
	snprintf(q, sizeof(q), "Q%u/%u", (unsigned)v.round, (unsigned)v.rounds);
	g.setFont(&fonts::Font2);
	ui::clip(q, 4, 1, 40, ui::CORAL, ui::BG, textdatum_t::top_left);
	ui::clip(party::metricQuestion(v.question.metric), 44, 1, 160, ui::FG, ui::BG, textdatum_t::top_left);
	if (v.phase == Phase::Question) {
		const uint32_t secs = (v.remainingMs + 999) / 1000;
		char s[8];
		snprintf(s, sizeof(s), "%us", (unsigned)secs);
		ui::clip(s, ui::W - 4, 1, 30, secs <= 3 ? ui::WARN : ui::DIM, ui::BG, textdatum_t::top_right);
		const party::Timing t;
		const int w = (int)((uint64_t)(ui::W - 8) * v.remainingMs / t.questionMs);
		g.fillRect(4, 18, w, 3, secs <= 3 ? ui::WARN : ui::CORAL);
	} else {
		g.drawFastHLine(0, 19, ui::W, ui::RULE);
	}
}

void drawCard(const RoomView &v, uint8_t which)
{
	M5GFX &g = ui::gfx();
	const uint8_t index = which == 0 ? v.question.a : v.question.b;
	const party::Card &card = party::CARDS[index];
	const int x = CARD_X[which];
	const bool revealed = v.answer != party::NO_CHOICE;
	const bool right = revealed && v.answer == which;
	const bool picked = v.myChoice == which;
	uint16_t edge = ui::RULE;
	if (revealed) {
		edge = right ? ui::GOOD : ui::RULE;
	} else if (picked) {
		edge = ui::CORAL;
	}
	g.fillRoundRect(x, CARD_Y, CARD_W, CARD_H, 6, ui::PANEL);
	g.drawRoundRect(x, CARD_Y, CARD_W, CARD_H, 6, edge);
	if (picked || right) {
		g.drawRoundRect(x + 1, CARD_Y + 1, CARD_W - 2, CARD_H - 2, 5, edge);
	}
	// The letter to press, in a chip.
	g.fillRoundRect(x + 5, CARD_Y + 5, 15, 15, 3, picked ? ui::CORAL : ui::RULE);
	g.setFont(&fonts::Font2);
	ui::clip(which == 0 ? "A" : "B", x + 13, CARD_Y + 5, 12, picked ? ui::BG : ui::FG,
	         picked ? ui::CORAL : ui::RULE, textdatum_t::top_center);
	ui::clip(card.symbol, x + 24, CARD_Y + 5, CARD_W - 28, ui::FG, ui::PANEL, textdatum_t::top_left);
	g.setFont(&fonts::Font0);
	ui::clip(card.name, x + 6, CARD_Y + 24, CARD_W - 12, ui::DIM, ui::PANEL, textdatum_t::top_left);
	ui::clip(card.chain, x + 6, CARD_Y + 33, CARD_W - 12, ui::DIM, ui::PANEL, textdatum_t::top_left);
	// The reading: "?" until the reveal. DejaVu rather than Font4, which draws "$" as a pound sign.
	char reading[24] = "?";
	if (revealed) {
		party::formatReading(card, v.question.metric, reading, sizeof(reading));
	}
	g.setFont(&fonts::DejaVu18);
	if ((int)g.textWidth(reading) > CARD_W - 10) {
		g.setFont(&fonts::Font2);
	}
	ui::clip(reading, x + CARD_W / 2, CARD_Y + 43, CARD_W - 10,
	         revealed ? (right ? ui::GOOD : ui::BAD) : ui::DIM, ui::PANEL, textdatum_t::top_center);
}

void topThree(const RoomView &v, char *out, size_t n)
{
	uint8_t order[party::MAX_SEATS];
	party::standings(v, order);
	out[0] = '\0';
	size_t used = 0;
	for (uint8_t i = 0; i < v.seatCount && i < 3; i++) {
		const SeatView &s = v.seats[order[i]];
		const int w = snprintf(out + used, n - used, "%s%u %s %u", i == 0 ? "" : "   ",
		                       (unsigned)party::rankOf(v, order[i]),
		                       s.me ? "you" : party::avatarName(s.avatar), (unsigned)s.score);
		if (w < 0 || (size_t)w >= n - used) {
			break;
		}
		used += (size_t)w;
	}
}

void drawQuestion(const RoomView &v)
{
	M5GFX &g = ui::gfx();
	drawClock(v);
	drawCard(v, 0);
	drawCard(v, 1);
	g.setFont(&fonts::Font2);
	ui::clip("vs", ui::W / 2, CARD_Y + CARD_H / 2 - 7, 14, ui::DIM, ui::BG, textdatum_t::top_center);

	char line[48];
	uint16_t colour = ui::DIM;
	const SeatView *me = v.me >= 0 ? &v.seats[v.me] : nullptr;
	if (v.phase == Phase::Question) {
		if (v.myChoice == party::NO_CHOICE) {
			snprintf(line, sizeof(line), "[a] A    or    B [b]");
			colour = ui::CORAL;
		} else {
			snprintf(line, sizeof(line), "locked in: %s", v.myChoice == 0 ? "A" : "B");
			colour = ui::FG;
		}
	} else if (me != nullptr && me->correct) {
		snprintf(line, sizeof(line), "Right!  +%u", (unsigned)me->gained);
		colour = ui::GOOD;
	} else if (v.myChoice != party::NO_CHOICE) {
		snprintf(line, sizeof(line), "Nope, %s was bigger", v.answer == 0 ? "A" : "B");
		colour = ui::BAD;
	} else {
		snprintf(line, sizeof(line), "Too slow: %s was bigger", v.answer == 0 ? "A" : "B");
	}
	g.setFont(&fonts::Font2);
	ui::clip(line, ui::W / 2, LINE1_Y, ui::W - 8, colour, ui::BG, textdatum_t::top_center);

	char left[64];
	if (v.phase == Phase::Question) {
		snprintf(left, sizeof(left), "%u of %u answered", (unsigned)v.answeredCount, (unsigned)v.connectedCount);
	} else {
		topThree(v, left, sizeof(left));
	}
	g.setFont(&fonts::Font0);
	if (v.phase == Phase::Question) {
		ui::clip(left, 4, LINE2_Y, 170, ui::DIM, ui::BG, textdatum_t::top_left);
		ui::clip(party::DATASET_DATE, ui::W - 4, LINE2_Y, 62, ui::DIM, ui::BG, textdatum_t::top_right);
	} else {
		// The standings need the whole line; the deck's date is back with the next question.
		ui::clip(left, ui::W / 2, LINE2_Y, ui::W - 8, ui::DIM, ui::BG, textdatum_t::top_center);
	}
}

void confetti()
{
	M5GFX &g = ui::gfx();
	const uint32_t t = now() - finalAt;
	g.fillRect(0, 18, ui::W, 4, ui::BG);
	g.fillRect(0, 44, ui::W, 4, ui::BG);
	for (uint32_t i = 0; i < 26; i++) {
		const uint32_t seed = i * 2654435761u;
		const int x = (int)(seed % ui::W);
		const int y = 18 + (int)((seed / ui::W + t / 18 * (1 + i % 3)) % 30);
		const uint16_t c = toneColour((uint8_t)(i % 5));
		// Only in the bands above and below the headline, so the words stay readable.
		if (y < 22 || y >= 44) {
			g.fillRect(x, y, 3, 3, c);
		}
	}
}

void drawFinal(const RoomView &v)
{
	M5GFX &g = ui::gfx();
	header("Final scores", party::DATASET_DATE);
	uint8_t top[party::MAX_SEATS];
	const uint8_t n = party::winners(v, top);
	char line[40];
	uint16_t colour = ui::GOOD;
	bool iWon = false;
	for (uint8_t i = 0; i < n; i++) {
		iWon = iWon || v.seats[top[i]].me;
	}
	if (n == 0) {
		snprintf(line, sizeof(line), "No winner this time");
		colour = ui::DIM;
	} else if (n == 1) {
		snprintf(line, sizeof(line), iWon ? "You win!" : "%s wins!", party::avatarName(v.seats[top[0]].avatar));
	} else if (n == 2) {
		snprintf(line, sizeof(line), "Tie! %s + %s", party::avatarName(v.seats[top[0]].avatar),
		         party::avatarName(v.seats[top[1]].avatar));
		colour = ui::WARN;
	} else {
		snprintf(line, sizeof(line), "%u-way tie!", (unsigned)n);
		colour = ui::WARN;
	}
	g.fillRect(0, 18, ui::W, 30, ui::BG);
	bigCentre(line, 22, colour, &fonts::DejaVu18);
	if (now() - finalAt < CONFETTI_MS && n > 0) {
		confetti();
	}
	uint8_t order[party::MAX_SEATS];
	party::standings(v, order);
	for (uint8_t i = 0; i < v.seatCount && i < 6; i++) {
		const SeatView &s = v.seats[order[i]];
		const int x = 4 + (i / 3) * 118;
		const int y = 50 + (i % 3) * 15;
		char row[32];
		snprintf(row, sizeof(row), "%u %s", (unsigned)party::rankOf(v, order[i]), party::avatarName(s.avatar));
		g.setFont(&fonts::Font2);
		ui::clip(row, x, y, 76, s.me ? ui::CORAL : ui::FG, ui::BG, textdatum_t::top_left);
		char score[8];
		snprintf(score, sizeof(score), "%u", (unsigned)s.score);
		ui::clip(score, x + 112, y, 36, ui::DIM, ui::BG, textdatum_t::top_right);
	}
	g.setFont(&fonts::Font2);
	if (v.hosting) {
		ui::clip("[ok] play again", ui::W / 2, 98, ui::W - 8, ui::CORAL, ui::BG, textdatum_t::top_center);
	} else if (v.me >= 0) {
		snprintf(line, sizeof(line), "you came %u of %u", (unsigned)party::rankOf(v, (uint8_t)v.me),
		         (unsigned)v.seatCount);
		ui::clip(line, ui::W / 2, 98, ui::W - 8, ui::DIM, ui::BG, textdatum_t::top_center);
	}
}

void drawGone(const RoomView &v)
{
	header("Party", party::DATASET_DATE);
	const char *head = "Host left";
	char detail[48] = "";
	if (player.stage() == Player::Stage::Refused) {
		const bool full = player.refusal() == party::WelcomeStatus::Full;
		head = full ? "Room full" : "Different deck";
		snprintf(detail, sizeof(detail), full ? "eight is the most a room holds" : "that room plays other cards");
	} else if (player.hostClosed()) {
		snprintf(detail, sizeof(detail), "%s ended the room", hostName(v));
	} else {
		snprintf(detail, sizeof(detail), "%s's room went quiet", hostName(v));
	}
	bigCentre(head, 26, ui::WARN, &fonts::DejaVu24);
	bigCentre(detail, 58, ui::FG, &fonts::Font2);
	if (v.me >= 0) {
		char score[32];
		snprintf(score, sizeof(score), "you had %u points", (unsigned)v.seats[v.me].score);
		bigCentre(score, 76, ui::DIM, &fonts::Font2);
	}
	bigCentre("[ok] back to Party", 98, ui::CORAL, &fonts::Font2);
}

void drawJoining()
{
	header("Party", party::DATASET_DATE);
	bigCentre("Joining...", 40, ui::CORAL, &fonts::DejaVu24);
	bigCentre("asking the host for a seat", 72, ui::DIM, &fonts::Font2);
}

void draw()
{
	const RoomView v = room();
	if (!whole && (v.phase == Phase::Question || v.phase == Phase::Countdown || v.phase == Phase::Final) &&
	    (mode == Mode::Hosting || player.stage() == Player::Stage::Playing)) {
		// Only the clock moved.
		if (v.phase == Phase::Question) {
			drawClock(v);
		} else if (v.phase == Phase::Countdown) {
			drawCountdown(v);
		} else {
			drawFinal(v);
		}
		return;
	}
	whole = false;
	ui::clearBody();
	if (mode == Mode::Menu) {
		drawMenu();
		return;
	}
	if (mode == Mode::Joined) {
		switch (player.stage()) {
			case Player::Stage::Joining: drawJoining(); return;
			case Player::Stage::HostLost:
			case Player::Stage::Refused: drawGone(v); return;
			case Player::Stage::Browsing: drawMenu(); return;
			default: break;
		}
	}
	switch (v.phase) {
		case Phase::Lobby: drawLobby(v); break;
		case Phase::Countdown: drawCountdown(v); break;
		case Phase::Question:
		case Phase::Reveal: drawQuestion(v); break;
		case Phase::Final: drawFinal(v); break;
		default: break;
	}
}

// ------------------------------------------------------------------------------- lifecycle

void sounds(const RoomView &v)
{
	const bool inRoom = mode == Mode::Hosting || player.stage() == Player::Stage::Playing;
	if (mode == Mode::Joined && player.stage() != lastStage) {
		if (player.stage() == Player::Stage::HostLost || player.stage() == Player::Stage::Refused) {
			play({{392.0f, 120}, {311.1f, 120}, {233.1f, 240}});
		} else if (player.stage() == Player::Stage::Playing) {
			play({{1046.5f, 60}, {1568.0f, 90}});
		}
	}
	lastStage = player.stage();
	if (!inRoom) {
		lastPhase = Phase::Lobby;
		lastSeats = 0;
		return;
	}
	if (v.phase == Phase::Lobby && v.seatCount > lastSeats && lastSeats != 0) {
		play({{1318.5f, 50}});
	}
	lastSeats = v.seatCount;
	const uint32_t second = (v.remainingMs + 999) / 1000;
	if (v.phase == Phase::Countdown && second != lastSecond && second > 0) {
		play({{880.0f, 70}});
	}
	if (v.phase == Phase::Question && second <= 3 && second > 0 && second != lastSecond &&
	    v.myChoice == party::NO_CHOICE) {
		play({{660.0f, 30}});
	}
	lastSecond = second;
	if (v.phase != lastPhase || v.round != lastRound) {
		const SeatView *me = v.me >= 0 ? &v.seats[v.me] : nullptr;
		if (v.phase == Phase::Question) {
			play({{1318.5f, 110}});
		} else if (v.phase == Phase::Reveal && me != nullptr && me->correct) {
			play({{1046.5f, 70}, {1568.0f, 120}});
		} else if (v.phase == Phase::Reveal && v.myChoice != party::NO_CHOICE) {
			play({{233.1f, 90}, {174.6f, 200}});
		} else if (v.phase == Phase::Final) {
			finalAt = now();
			uint8_t top[party::MAX_SEATS];
			const uint8_t n = party::winners(v, top);
			bool iWon = false;
			for (uint8_t i = 0; i < n; i++) {
				iWon = iWon || v.seats[top[i]].me;
			}
			if (iWon) {
				play({{1046.5f, 110}, {1318.5f, 110}, {1568.0f, 110}, {2093.0f, 320}});
			} else {
				play({{784.0f, 100}, {1046.5f, 220}});
			}
		}
	}
	lastPhase = v.phase;
	lastRound = v.round;
}

void enter()
{
	M5Cardputer.Speaker.begin();
	M5Cardputer.Speaker.setVolume(80);
	party_radio::setPractice(false);
	radioUp = party_radio::begin();
	uid = radioUp ? party_radio::selfId() : 0;
	avatar = (uint8_t)(store::getInt(AVATAR_KEY, party::defaultAvatar(uid)) % party::AVATAR_COUNT);
	player.begin(uid, avatar, party::Device::Cardputer, now());
	mode = Mode::Menu;
	whole = true;
	drawnWhole = drawnClock = 0;
	lastPhase = Phase::Lobby;
	lastStage = Player::Stage::Browsing;
	tuneLen = tuneAt = 0;
}

void leave()
{
	backToMenu();
	// Send the goodbyes backToMenu queued before the radio goes.
	party::Packet p;
	while (host.pop(p)) {
		party_radio::send(p.data, p.len);
	}
	while (player.pop(p)) {
		party_radio::send(p.data, p.len);
	}
	party_radio::end();
	party_radio::setPractice(false);
	radioUp = false;
	M5Cardputer.Speaker.stop();
}

void tick()
{
	party_radio::tick(now());
	if (radioUp) {
		pump();
	}
	const RoomView v = room();
	sounds(v);
	tickSound();
	const uint32_t w = wholeKey(v);
	const uint32_t c = clockKey(v);
	if (w != drawnWhole) {
		drawnWhole = w;
		drawnClock = c;
		whole = true;
		view::repaint();
	} else if (c != drawnClock) {
		drawnClock = c;
		view::repaint();
	}
}

bool key(const view::Key &k)
{
	const char ch = k.ch >= 'A' && k.ch <= 'Z' ? (char)(k.ch - 'A' + 'a') : k.ch;
	const bool ok = k.enter || k.space;
	if (mode == Mode::Menu) {
		if (ch == 'h' && !k.fn) {
			startHosting();
			return true;
		}
		if (ch == 'p' && !k.fn) {
			startPractice();
			return true;
		}
		if (k.left || k.right) {
			avatar = (uint8_t)((avatar + (k.right ? 1 : party::AVATAR_COUNT - 1)) % party::AVATAR_COUNT);
			player.setAvatar(avatar);
			store::setInt(AVATAR_KEY, avatar);
			whole = true;
			view::repaint();
			return true;
		}
		if (ch >= '1' && ch <= '3') {
			party::RoomInfo rooms[Player::MAX_ROOMS];
			const uint8_t n = player.rooms(rooms, now());
			const uint8_t i = (uint8_t)(ch - '1');
			if (i < n && player.join(rooms[i].room, now())) {
				mode = Mode::Joined;
				whole = true;
				view::repaint();
			}
			return true;
		}
		return false;
	}
	if (party_radio::practicing() && k.del) {
		leavePractice();
		view::repaint();
		return true;
	}
	const RoomView v = room();
	if (mode == Mode::Joined &&
	    (player.stage() == Player::Stage::HostLost || player.stage() == Player::Stage::Refused)) {
		if (ok) {
			backToMenu();
			view::repaint();
		}
		return true;
	}
	if (v.phase == Phase::Question) {
		const bool a = ch == 'a' || k.left || ch == '1';
		const bool b = ch == 'b' || k.right || ch == '2';
		if (a || b) {
			const uint8_t choice = a ? 0 : 1;
			const bool took = mode == Mode::Hosting ? host.answer(choice, now()) : player.answer(choice, now());
			if (took) {
				play({{988.0f, 40}});
			}
			return true;
		}
	}
	if (mode == Mode::Hosting && ok && (v.phase == Phase::Lobby || v.phase == Phase::Final)) {
		host.start(now());
		return true;
	}
	return false;
}

const view::View kParty = {
    .name = "Party",
    .source = "PARTY",
    // Right after Floor Guess: the same cards, for everyone at the table at once.
    .order = 7,
    // Radio waves: the one app here that talks to the other units rather than to the internet.
    .icon = icons::WAVES,
    .enter = enter,
    .leave = leave,
    .draw = draw,
    .tick = tick,
    .key = key,
};

}  // namespace

VIEW_REGISTER(kParty);
