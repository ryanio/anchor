#include "pulse_party.h"

#include <Arduino.h>
#include <lvgl.h>
#include <stdio.h>
#include <string.h>

#include "../../party/party_game.h"
#include "../../party/party_radio.h"
#include "pulse_audio.h"
#include "pulse_charm.h"
#include "pulse_design.h"
#include "pulse_me.h"

/*
 * The Party screen. See `pulse_party.h` for what it is; this is how it is drawn.
 *
 * Every pass, `tick()` drains the radio into the room, steps it, and sends what it produced. Then it
 * asks one question about the screen: has anything changed that needs different objects (a new
 * phase, a new round, a seat joining, a pick)? If so the children are rebuilt for the new state, which
 * is a few dozen objects and a few milliseconds. Otherwise only the things that move on their own are
 * written, through `setTextIfChanged`: the seconds, the timer bar, the answered count.
 *
 * Taps never rebuild or close anything inside their own event. They change the room, or set a
 * pending action, and the next `tick()` draws the result, so no object is deleted while LVGL is
 * still delivering an event to it.
 *
 * Every screen has the one layout: Back (or Leave) and a title in the header, the content, and at
 * most one full-width action at the bottom. The menu is three targets: Join and Practice as tiles,
 * Host a room as the action. Join opens the list of rooms in range, one 96 px row each.
 *
 * The name is Me's (`pulse_me`), shown on the menu and never changed here. A finished game, practice
 * included, goes to `pulse_me::recordPartyGame` once, on the move into the final standings.
 */
namespace pulse_party {
namespace {

using namespace pulse_design;
using party::Phase;
using party::Player;
using party::RoomView;
using party::SeatView;

enum class Mode : uint8_t { Menu, Hosting, Joined };
enum class Pending : uint8_t { None, Close, Menu, Practice };


lv_obj_t *screen = nullptr;
lv_obj_t *previous = nullptr;
bool populated = false;
bool opened = false;
bool radioUp = false;
/* In a practice room: computer players from `party_bots.h`, no ESP-NOW, Wi-Fi left alone. */
bool practice = false;
Pending pending = Pending::None;
/* On the menu, the list of rooms in range rather than the menu itself. */
bool browsing = false;

Mode mode = Mode::Menu;
party::Host host;
party::Player player;
uint32_t uid = 0;
uint8_t avatar = 0;
uint32_t now_ms = 0;

/* What the current children were built for, and the ones that move on their own. */
uint32_t builtKey = 0;
lv_obj_t *clockLabel = nullptr;
lv_obj_t *barFill = nullptr;
lv_obj_t *digit = nullptr;
lv_obj_t *countLabel = nullptr;

/* For sounds and keeping the panel awake. */
Phase lastPhase = Phase::Lobby;
uint8_t lastRound = 0;
uint32_t lastSecond = 0;
Player::Stage lastStage = Player::Stage::Browsing;
uint32_t lastAwake = 0;

/* ----------------------------------------------------------------------------------- the room -- */

RoomView room()
{
	return mode == Mode::Hosting ? host.view(now_ms) : player.view(now_ms);
}

bool inRoom()
{
	return mode == Mode::Hosting || (mode == Mode::Joined && player.stage() == Player::Stage::Playing);
}

uint32_t toneFor(uint8_t a)
{
	static const Tone TONES[5] = {Tone::Accent, Tone::Good, Tone::Warn, Tone::Ink, Tone::Bad};
	return toneColour(TONES[party::avatarTone(a)]);
}

const char *hostName(const RoomView &v)
{
	const SeatView *h = party::hostSeat(v);
	return h != nullptr ? party::avatarName(h->avatar) : "the host";
}

void sendAll()
{
	party::Packet p;
	while (host.pop(p)) party_radio::send(p.data, p.len);
	while (player.pop(p)) party_radio::send(p.data, p.len);
}

void pump()
{
	uint8_t data[party::MAX_PACKET];
	size_t len = 0;
	for (int i = 0; i < 24 && party_radio::receive(data, sizeof(data), len); i++) {
		if (mode == Mode::Hosting) {
			host.receive(data, len, now_ms);
		} else {
			player.receive(data, len, now_ms);
		}
	}
	if (mode == Mode::Hosting) host.tick(now_ms);
	player.tick(now_ms);
	sendAll();
}

void startHosting()
{
	if (!radioUp || mode != Mode::Menu) return;
	const uint16_t code = (uint16_t)(((uid >> 16) ^ uid ^ now_ms) | 1u);
	host.begin(uid, avatar, party::Device::Amoled, code, uid ^ now_ms, now_ms);
	mode = Mode::Hosting;
}

void backToMenu()
{
	if (mode == Mode::Hosting) {
		host.close();
	} else if (mode == Mode::Joined) {
		player.leave(now_ms);
	}
	sendAll();
	mode = Mode::Menu;
	browsing = false;
}

/* Bring up the room's radio: the bots for practice, ESP-NOW otherwise. */
void startRadio(bool bots)
{
	party_radio::end();
	party_radio::setPractice(bots);
	practice = bots;
	radioUp = party_radio::begin();
	uid = radioUp ? party_radio::selfId() : 0;
	player.begin(uid, avatar, party::Device::Amoled, now_ms);
}

/* Practice: this unit hosts, three computer players join, and nothing goes over the air. */
void startPractice()
{
	if (mode != Mode::Menu) return;
	startRadio(true);
	startHosting();
}

/* --------------------------------------------------------------------------------- the events -- */

void onBack(lv_event_t *)
{
	if (mode == Mode::Menu && browsing) {
		browsing = false;
		return;
	}
	if (mode != Mode::Menu) {
		pending = Pending::Menu;
		return;
	}
	pending = Pending::Close;
}

void onJoinList(lv_event_t *)
{
	if (mode != Mode::Menu) return;
	browsing = true;
	pulse_audio::play(pulse_audio::Chirp::Tap);
}

void onToMenu(lv_event_t *)
{
	pending = Pending::Menu;
}

void onHost(lv_event_t *)
{
	startHosting();
	pulse_audio::play(pulse_audio::Chirp::Tap);
}

void onPractice(lv_event_t *)
{
	pending = Pending::Practice;
	pulse_audio::play(pulse_audio::Chirp::Tap);
}

void onRoom(lv_event_t *event)
{
	const uint16_t code = (uint16_t)(uintptr_t)lv_event_get_user_data(event);
	if (mode == Mode::Menu && player.join(code, now_ms)) {
		mode = Mode::Joined;
		browsing = false;
		pulse_audio::play(pulse_audio::Chirp::Tap);
	}
}

void onStart(lv_event_t *)
{
	if (mode == Mode::Hosting) host.start(now_ms);
}

void onCard(lv_event_t *event)
{
	const uint8_t choice = (uint8_t)(uintptr_t)lv_event_get_user_data(event);
	const bool took = mode == Mode::Hosting ? host.answer(choice, now_ms) : player.answer(choice, now_ms);
	if (took) pulse_audio::play(pulse_audio::Chirp::Tap);
}

/* --------------------------------------------------------------------------------- the pieces -- */

constexpr int32_t FOOT_Y = 404;
constexpr int32_t BAR_Y = 98;
constexpr int32_t ASK_Y = 112;
constexpr int32_t CARD_Y = 152;
constexpr int32_t CARD_H = 188;
constexpr int32_t CARD_W = HALF_W; /* 158 */
constexpr int32_t LINE1_Y = 346;
constexpr int32_t LINE2_Y = 380;

/* LVGL only cuts a label short with dots when it has a height; without one it wraps instead. */
void oneLine(lv_obj_t *l, const lv_font_t *font)
{
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	lv_obj_set_height(l, lv_font_get_line_height(font));
}

lv_obj_t *label(const lv_font_t *font, uint32_t colour, int32_t x, int32_t y, int32_t w,
                lv_text_align_t align, const char *text)
{
	lv_obj_t *l = makeLabel(screen, font, colour, x, y, w, align);
	oneLine(l, font);
	lv_label_set_text(l, text);
	return l;
}

lv_obj_t *centred(const lv_font_t *font, uint32_t colour, int32_t y, const char *text)
{
	return label(font, colour, INSET, y, SAFE_W, LV_TEXT_ALIGN_CENTER, text);
}

lv_obj_t *button(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, const char *text,
                 const lv_font_t *font, lv_event_cb_t cb, void *data = nullptr, bool loud = false)
{
	lv_obj_t *label_out = nullptr;
	lv_obj_t *b = makeButton(parent, x, y, w, h, text, font, &label_out);
	if (loud) makeLoud(b, label_out);
	lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
	return b;
}

/* A coloured disc with the name's first letter: a player's face, in this game. */
void dot(lv_obj_t *parent, int32_t x, int32_t y, int32_t size, uint8_t a, bool lit)
{
	lv_obj_t *d = lv_obj_create(parent);
	lv_obj_remove_flag(d, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_pos(d, x, y);
	lv_obj_set_size(d, size, size);
	lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
	lv_obj_set_style_border_width(d, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(d, 0, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(d, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_bg_color(d, hex(lit ? toneFor(a) : colour::edge), LV_PART_MAIN);
	lv_obj_t *l = lv_label_create(d);
	char initial[2] = {party::avatarName(a)[0], 0};
	lv_label_set_text(l, initial);
	lv_obj_set_style_text_font(l, size >= 32 ? type::heading() : type::caption(), LV_PART_MAIN);
	lv_obj_set_style_text_color(l, hex(colour::ground), LV_PART_MAIN);
	lv_obj_center(l);
}

void deckLine(int32_t y)
{
	char deck[48];
	if (practice) {
		/* A practice room says so on every screen, so nobody mistakes the bots for people nearby. */
		snprintf(deck, sizeof(deck), "Practice with bots, deck %s", party::DATASET_DATE);
		centred(type::caption(), colour::warn, y, deck);
		return;
	}
	snprintf(deck, sizeof(deck), "Deck: %s", party::DATASET_LABEL);
	centred(type::caption(), colour::ink_faint, y, deck);
}

/* ----------------------------------------------------------------------------------- the menu -- */

void buildMenu()
{
	const HeaderView header = buildHeader(screen, "Back", "Party", onBack);
	char you[40];
	snprintf(you, sizeof(you), "You are %s", party::avatarName(avatar));
	setHeader(header, "Party", you);

	party::RoomInfo rooms[Player::MAX_ROOMS];
	const uint8_t n = player.rooms(rooms, now_ms);
	char nearby[32];
	if (!radioUp) {
		snprintf(nearby, sizeof(nearby), "Radio did not start");
	} else if (n == 0) {
		snprintf(nearby, sizeof(nearby), "Listening for rooms");
	} else {
		snprintf(nearby, sizeof(nearby), n == 1 ? "1 room nearby" : "%u rooms nearby", (unsigned)n);
	}
	/* Join and Practice side by side, Host as the one action under them. Practice is a whole game
	 * against computer players, with no other unit and no network, which is what a table with one
	 * unit (or a hotel with no Wi-Fi) has. */
	constexpr int32_t TILE_H = FOOT_Y - CONTENT_Y - 2 * TOUCH_GAP - 76; /* 180 */
	const TileView join = makeTile(screen, INSET, CONTENT_Y, HALF_W, TILE_H, Icon::None, LV_SYMBOL_WIFI, "Join",
	                               nearby, radioUp ? onJoinList : nullptr);
	if (!radioUp) lv_obj_add_state(join.button, LV_STATE_DISABLED);
	makeTile(screen, INSET + HALF_W + TOUCH_GAP, CONTENT_Y, HALF_W, TILE_H, Icon::None, LV_SYMBOL_SHUFFLE,
	         "Practice", "Three bots", onPractice);
	deckLine(CONTENT_Y + TILE_H + space::sm);
	if (radioUp) {
		lv_obj_t *label_out = nullptr;
		lv_obj_t *b = makeButton(screen, INSET, PRIMARY_Y, SAFE_W, PRIMARY_H, "Host a room", type::heading(),
		                         &label_out);
		makeLoud(b, label_out);
		lv_obj_add_event_cb(b, onHost, LV_EVENT_CLICKED, nullptr);
	} else {
		label(type::body(), colour::bad, INSET, PRIMARY_Y + 34, SAFE_W, LV_TEXT_ALIGN_CENTER,
		      "No radio, so practice only");
	}
}

/* The rooms in range, three at most, each a full-width row. */
void buildRooms()
{
	const HeaderView header = buildHeader(screen, "Back", "Rooms nearby", onBack);
	setHeader(header, "Rooms nearby", party_radio::describe());
	party::RoomInfo rooms[Player::MAX_ROOMS];
	const uint8_t n = player.rooms(rooms, now_ms);
	if (n == 0) {
		centred(type::heading(), colour::ink_dim, 200, player.otherVersions() > 0 ? "A room on another version"
		                                                                          : "Listening for rooms...");
		centred(type::body(), colour::ink_dim, 240, "Ask someone to host one");
	}
	for (uint8_t i = 0; i < n && i < 3; i++) {
		char name[32];
		snprintf(name, sizeof(name), "%s's room", party::avatarName(rooms[i].hostAvatar));
		char detail[40];
		if (rooms[i].sameDeck) {
			snprintf(detail, sizeof(detail), "%u %s, %s", (unsigned)rooms[i].seats,
			         rooms[i].seats == 1 ? "player" : "players",
			         rooms[i].phase == Phase::Lobby ? "waiting" : "playing");
		} else {
			snprintf(detail, sizeof(detail), "Plays another deck");
		}
		makeTile(screen, INSET, CONTENT_Y + i * (TOUCH_MIN + TOUCH_GAP), SAFE_W, TOUCH_MIN, Icon::None, nullptr,
		         name, detail, onRoom, (void *)(uintptr_t)rooms[i].room);
	}
	if (n > 3) deckLine(FOOT_Y);
}

/* ---------------------------------------------------------------------------------- the lobby -- */

void buildLobby(const RoomView &v)
{
	char code[16];
	snprintf(code, sizeof(code), "Room %04X", (unsigned)v.room);
	char title[32];
	snprintf(title, sizeof(title), "%s's room", hostName(v));
	const HeaderView header = buildHeader(screen, "Leave", title, onToMenu);
	setHeader(header, title, code);
	deckLine(CONTENT_Y);
	for (uint8_t i = 0; i < v.seatCount; i++) {
		const SeatView &s = v.seats[i];
		const int32_t x = INSET + (i % 2) * (CARD_W + TOUCH_GAP);
		const int32_t y = 136 + (i / 2) * 48;
		lv_obj_t *chip = makeSurface(screen, x, y, CARD_W, 40);
		lv_obj_set_style_radius(chip, radius::md, LV_PART_MAIN);
		if (s.me) lv_obj_set_style_border_color(chip, hex(colour::accent), LV_PART_MAIN);
		dot(chip, space::sm, 5, 28, s.avatar, s.connected);
		lv_obj_t *name = makeLabel(chip, type::body(), s.connected ? colour::ink : colour::ink_faint, 44, 8, 70,
		                           LV_TEXT_ALIGN_LEFT);
		oneLine(name, type::body());
		lv_label_set_text(name, party::avatarName(s.avatar));
		const char *tag = s.me ? "you" : (s.host ? "host" : (s.connected ? "" : "away"));
		lv_obj_t *t = makeLabel(chip, type::caption(), s.me ? colour::accent : colour::ink_faint, 104, 11, 46,
		                        LV_TEXT_ALIGN_RIGHT);
		lv_label_set_text(t, tag);
	}
	if (v.hosting) {
		char start[32];
		snprintf(start, sizeof(start), "Start  (%u playing)", (unsigned)v.connectedCount);
		button(screen, INSET, PRIMARY_Y, SAFE_W, PRIMARY_H, start, type::heading(), onStart, nullptr, true);
	} else {
		char wait[40];
		snprintf(wait, sizeof(wait), "Waiting for %s to start", hostName(v));
		centred(type::body(), colour::ink_dim, PRIMARY_Y + 34, wait);
	}
}

/* ------------------------------------------------------------------------------ the countdown -- */

void buildCountdown(const RoomView &v)
{
	centred(type::title(), colour::ink, 56, "Get ready");
	lv_obj_t *ring = lv_obj_create(screen);
	lv_obj_remove_flag(ring, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_size(ring, 140, 140);
	lv_obj_set_pos(ring, (PANEL_W - 140) / 2, 112);
	lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, LV_PART_MAIN);
	lv_obj_set_style_bg_color(ring, hex(colour::surface), LV_PART_MAIN);
	lv_obj_set_style_border_color(ring, hex(colour::accent), LV_PART_MAIN);
	lv_obj_set_style_border_width(ring, 4, LV_PART_MAIN);
	digit = lv_label_create(ring);
	lv_obj_set_style_text_font(digit, type::display(), LV_PART_MAIN);
	lv_obj_set_style_text_color(digit, hex(colour::accent), LV_PART_MAIN);
	lv_label_set_text(digit, "");
	lv_obj_center(digit);
	char rounds[48];
	snprintf(rounds, sizeof(rounds), "%u rounds, %u seconds each", (unsigned)v.rounds,
	         (unsigned)(party::Timing().questionMs / 1000));
	centred(type::body(), colour::ink, 284, rounds);
	centred(type::caption(), colour::ink_dim, 320, "Tap the card with the bigger number");
	deckLine(FOOT_Y);
}

/* ------------------------------------------------------------------------------- the question -- */

void buildCard(const RoomView &v, uint8_t which)
{
	const uint8_t index = which == 0 ? v.question.a : v.question.b;
	const party::Card &c = party::CARDS[index];
	const bool revealed = v.answer != party::NO_CHOICE;
	const bool right = revealed && v.answer == which;
	const bool picked = v.myChoice == which;
	const int32_t x = INSET + which * (CARD_W + TOUCH_GAP);

	lv_obj_t *card = makeSurface(screen, x, CARD_Y, CARD_W, CARD_H);
	uint32_t edge = colour::edge;
	if (revealed) {
		edge = right ? colour::good : colour::edge;
	} else if (picked) {
		edge = colour::accent;
	}
	lv_obj_set_style_border_color(card, hex(edge), LV_PART_MAIN);
	lv_obj_set_style_border_width(card, picked || right ? 4 : 1, LV_PART_MAIN);
	if (v.phase == Phase::Question && v.myChoice == party::NO_CHOICE) {
		lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_set_style_bg_color(card, hex(colour::raised), LV_PART_MAIN | LV_STATE_PRESSED);
		lv_obj_add_event_cb(card, onCard, LV_EVENT_PRESSED, (void *)(uintptr_t)which);
	}

	lv_obj_t *letter = lv_obj_create(card);
	lv_obj_remove_flag(letter, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_remove_flag(letter, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_pos(letter, space::md, space::md);
	lv_obj_set_size(letter, 40, 40);
	lv_obj_set_style_radius(letter, LV_RADIUS_CIRCLE, LV_PART_MAIN);
	lv_obj_set_style_border_width(letter, 0, LV_PART_MAIN);
	lv_obj_set_style_bg_color(letter, hex(picked ? colour::accent : colour::raised), LV_PART_MAIN);
	lv_obj_t *l = lv_label_create(letter);
	lv_label_set_text(l, which == 0 ? "A" : "B");
	lv_obj_set_style_text_font(l, type::heading(), LV_PART_MAIN);
	lv_obj_set_style_text_color(l, hex(picked ? colour::ground : colour::ink), LV_PART_MAIN);
	lv_obj_center(l);

	const int32_t inner = CARD_W - 2 * space::md;
	lv_obj_t *symbol = makeLabel(card, type::heading(), colour::ink, space::md, 62, inner, LV_TEXT_ALIGN_CENTER);
	oneLine(symbol, type::heading());
	lv_label_set_text(symbol, c.symbol);
	lv_obj_t *name = makeLabel(card, type::caption(), colour::ink_dim, space::md, 94, inner, LV_TEXT_ALIGN_CENTER);
	oneLine(name, type::caption());
	lv_label_set_text(name, c.name);
	lv_obj_t *chain = makeLabel(card, type::caption(), colour::ink_faint, space::md, 116, inner, LV_TEXT_ALIGN_CENTER);
	lv_label_set_text(chain, c.chain);

	char reading[24] = "?";
	if (revealed) party::formatReading(c, v.question.metric, reading, sizeof(reading));
	const uint32_t tone = revealed ? (right ? colour::good : colour::bad) : colour::ink_faint;
	lv_obj_t *value = makeLabel(card, revealed ? type::subhead() : type::title(), tone, space::sm, 146,
	                            CARD_W - 2 * space::sm, LV_TEXT_ALIGN_CENTER);
	oneLine(value, revealed ? type::subhead() : type::title());
	lv_label_set_text(value, reading);
}

void topThree(const RoomView &v, char *out, size_t n)
{
	uint8_t order[party::MAX_SEATS];
	party::standings(v, order);
	out[0] = '\0';
	size_t used = 0;
	for (uint8_t i = 0; i < v.seatCount && i < 3; i++) {
		const SeatView &s = v.seats[order[i]];
		const int w = snprintf(out + used, n - used, "%s%u. %s %u", i == 0 ? "" : "   ",
		                       (unsigned)party::rankOf(v, order[i]), s.me ? "You" : party::avatarName(s.avatar),
		                       (unsigned)s.score);
		if (w < 0 || (size_t)w >= n - used) break;
		used += (size_t)w;
	}
}

void buildQuestion(const RoomView &v)
{
	makeBackButton(screen, "Leave", onToMenu);
	char round[24];
	snprintf(round, sizeof(round), "Round %u of %u", (unsigned)v.round, (unsigned)v.rounds);
	label(type::heading(), colour::ink, HEADER_TITLE_X, HEADER_Y + 20, 150, LV_TEXT_ALIGN_LEFT, round);
	clockLabel = label(type::title(), colour::ink, PANEL_W - INSET - 72, HEADER_Y + 16, 72, LV_TEXT_ALIGN_RIGHT, "");

	lv_obj_t *bar = lv_obj_create(screen);
	lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_pos(bar, INSET, BAR_Y);
	lv_obj_set_size(bar, SAFE_W, 8);
	lv_obj_set_style_radius(bar, 4, LV_PART_MAIN);
	lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
	lv_obj_set_style_bg_color(bar, hex(colour::edge), LV_PART_MAIN);
	barFill = lv_obj_create(bar);
	lv_obj_remove_flag(barFill, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_remove_flag(barFill, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_pos(barFill, 0, 0);
	lv_obj_set_size(barFill, v.phase == Phase::Question ? SAFE_W : 0, 8);
	lv_obj_set_style_radius(barFill, 4, LV_PART_MAIN);
	lv_obj_set_style_border_width(barFill, 0, LV_PART_MAIN);
	lv_obj_set_style_bg_color(barFill, hex(colour::accent), LV_PART_MAIN);

	centred(type::heading(), colour::ink, ASK_Y, party::metricQuestion(v.question.metric));
	buildCard(v, 0);
	buildCard(v, 1);

	char line[48];
	uint32_t tone = colour::ink_dim;
	const SeatView *me = v.me >= 0 ? &v.seats[v.me] : nullptr;
	if (v.phase == Phase::Question) {
		if (v.myChoice == party::NO_CHOICE) {
			snprintf(line, sizeof(line), "Tap the bigger one");
			tone = colour::accent;
		} else {
			snprintf(line, sizeof(line), "Locked in: %s", v.myChoice == 0 ? "A" : "B");
			tone = colour::ink;
		}
	} else if (me != nullptr && me->correct) {
		snprintf(line, sizeof(line), "Right!  +%u", (unsigned)me->gained);
		tone = colour::good;
	} else if (v.myChoice != party::NO_CHOICE) {
		snprintf(line, sizeof(line), "Nope, %s was bigger", v.answer == 0 ? "A" : "B");
		tone = colour::bad;
	} else {
		snprintf(line, sizeof(line), "Too slow: %s was bigger", v.answer == 0 ? "A" : "B");
	}
	centred(type::heading(), tone, LINE1_Y, line);
	char second[64] = "";
	if (v.phase == Phase::Reveal) topThree(v, second, sizeof(second));
	countLabel = centred(type::caption(), colour::ink_dim, LINE2_Y, second);
	deckLine(FOOT_Y);
}

/* ---------------------------------------------------------------------------------- the final -- */

void setY(void *obj, int32_t y)
{
	lv_obj_set_y((lv_obj_t *)obj, y);
}

void hide(lv_anim_t *a)
{
	lv_obj_add_flag((lv_obj_t *)a->var, LV_OBJ_FLAG_HIDDEN);
}

/* Confetti, falling twice and then gone. Kept between x 64 and 296, where no column reaches into a
 * rounded corner however far down it falls. */
void confetti()
{
	for (uint32_t i = 0; i < 18; i++) {
		const uint32_t seed = (i + 1) * 2654435761u;
		lv_obj_t *bit = lv_obj_create(screen);
		lv_obj_remove_flag(bit, LV_OBJ_FLAG_SCROLLABLE);
		lv_obj_remove_flag(bit, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_set_size(bit, 8, 8);
		lv_obj_set_pos(bit, (int32_t)(64 + (seed >> 8) % 224), 24);
		lv_obj_set_style_radius(bit, 2, LV_PART_MAIN);
		lv_obj_set_style_border_width(bit, 0, LV_PART_MAIN);
		lv_obj_set_style_bg_color(bit, hex(toneFor((uint8_t)i)), LV_PART_MAIN);
		lv_anim_t a;
		lv_anim_init(&a);
		lv_anim_set_var(&a, bit);
		lv_anim_set_exec_cb(&a, setY);
		lv_anim_set_values(&a, 24, 400);
		lv_anim_set_duration(&a, 1400 + (seed >> 16) % 1200);
		lv_anim_set_delay(&a, (seed >> 4) % 700);
		lv_anim_set_repeat_count(&a, 2);
		lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
		lv_anim_set_completed_cb(&a, hide);
		lv_anim_start(&a);
	}
}

void buildFinal(const RoomView &v)
{
	uint8_t top[party::MAX_SEATS];
	const uint8_t n = party::winners(v, top);
	bool iWon = false;
	for (uint8_t i = 0; i < n; i++) iWon = iWon || v.seats[top[i]].me;
	char head[40];
	uint32_t tone = colour::good;
	if (n == 0) {
		snprintf(head, sizeof(head), "No winner");
		tone = colour::ink_dim;
	} else if (n == 1) {
		snprintf(head, sizeof(head), iWon ? "You win!" : "%s wins!", party::avatarName(v.seats[top[0]].avatar));
	} else {
		snprintf(head, sizeof(head), "It's a tie!");
		tone = colour::warn;
	}
	makeBackButton(screen, "Back", onToMenu);
	label(type::title(), tone, HEADER_TITLE_X, HEADER_Y, HEADER_TITLE_W, LV_TEXT_ALIGN_LEFT, head);
	char sub[48];
	if (n == 0) {
		snprintf(sub, sizeof(sub), "Nobody scored. Again?");
	} else if (n == 2) {
		snprintf(sub, sizeof(sub), "%s and %s, %u each", party::avatarName(v.seats[top[0]].avatar),
		         party::avatarName(v.seats[top[1]].avatar), (unsigned)v.seats[top[0]].score);
	} else if (n > 2) {
		snprintf(sub, sizeof(sub), "%u players on %u", (unsigned)n, (unsigned)v.seats[top[0]].score);
	} else {
		snprintf(sub, sizeof(sub), "%u points", (unsigned)v.seats[top[0]].score);
	}
	label(type::caption(), colour::ink_dim, HEADER_TITLE_X, HEADER_Y + 42, HEADER_TITLE_W, LV_TEXT_ALIGN_LEFT, sub);

	uint8_t order[party::MAX_SEATS];
	party::standings(v, order);
	for (uint8_t i = 0; i < v.seatCount && i < 6; i++) {
		const SeatView &s = v.seats[order[i]];
		const int32_t y = CONTENT_Y + 4 + i * 36;
		char rank[4];
		snprintf(rank, sizeof(rank), "%u", (unsigned)party::rankOf(v, order[i]));
		label(type::body(), colour::ink_faint, INSET + space::md, y + 4, 24, LV_TEXT_ALIGN_LEFT, rank);
		dot(screen, INSET + 40, y, 28, s.avatar, s.connected);
		label(type::body(), s.me ? colour::accent : colour::ink, INSET + 78, y + 4, 160, LV_TEXT_ALIGN_LEFT,
		      party::avatarName(s.avatar));
		char score[8];
		snprintf(score, sizeof(score), "%u", (unsigned)s.score);
		label(type::body(), colour::ink, PANEL_W - INSET - 90, y + 4, 78, LV_TEXT_ALIGN_RIGHT, score);
	}
	if (v.hosting) {
		button(screen, INSET, PRIMARY_Y, SAFE_W, PRIMARY_H, "Play again", type::heading(), onStart, nullptr, true);
	} else if (v.me >= 0) {
		char rank[40];
		snprintf(rank, sizeof(rank), "You came %u of %u", (unsigned)party::rankOf(v, (uint8_t)v.me),
		         (unsigned)v.seatCount);
		centred(type::body(), colour::ink_dim, PRIMARY_Y + 34, rank);
	}
	if (n > 0) confetti();
}

/* ---------------------------------------------------------------------------- the status ones -- */

void buildStatusScreen(const char *headline, Tone tone, const char *detail, const char *support, bool action)
{
	StatusView view = buildStatus(screen, action);
	StatusCopy copy;
	copy.eyebrow = "PARTY";
	copy.headline = headline;
	copy.tone = tone;
	copy.detail = detail;
	copy.support = support;
	applyStatus(view, copy);
	if (action) {
		lv_obj_t *back = makeButton(view.actions, 0, 0, SAFE_W, STATUS_ACTION_H, "Back to Party", type::label());
		lv_obj_add_event_cb(back, onToMenu, LV_EVENT_CLICKED, nullptr);
	}
}

void buildGone(const RoomView &v)
{
	char detail[48];
	char support[40] = "";
	if (v.me >= 0) snprintf(support, sizeof(support), "You had %u points.", (unsigned)v.seats[v.me].score);
	if (player.stage() == Player::Stage::Refused) {
		const bool full = player.refusal() == party::WelcomeStatus::Full;
		snprintf(detail, sizeof(detail), full ? "Eight is the most a room holds." : "That room plays other cards.");
		buildStatusScreen(full ? "Room full" : "Other deck", Tone::Warn, detail, "", true);
		return;
	}
	if (player.hostClosed()) {
		snprintf(detail, sizeof(detail), "%s ended the room.", hostName(v));
	} else {
		snprintf(detail, sizeof(detail), "%s's room went quiet.", hostName(v));
	}
	buildStatusScreen("Host left", Tone::Warn, detail, support, true);
}

/* ------------------------------------------------------------------------------- what to draw -- */

uint32_t mix(uint32_t h, uint32_t v)
{
	return (h ^ v) * 16777619u;
}

uint32_t key(const RoomView &v)
{
	uint32_t h = 2166136261u;
	h = mix(h, (uint32_t)mode);
	h = mix(h, (uint32_t)player.stage());
	h = mix(h, radioUp);
	h = mix(h, practice);
	if (mode == Mode::Menu) {
		h = mix(h, avatar);
		h = mix(h, browsing);
		party::RoomInfo rooms[Player::MAX_ROOMS];
		const uint8_t n = player.rooms(rooms, now_ms);
		h = mix(h, n);
		for (uint8_t i = 0; i < n; i++) {
			h = mix(h, rooms[i].room);
			h = mix(h, rooms[i].seats);
			h = mix(h, (uint32_t)rooms[i].phase);
		}
		return mix(h, player.otherVersions() > 0);
	}
	h = mix(h, (uint32_t)v.phase);
	h = mix(h, v.round);
	h = mix(h, v.myChoice);
	h = mix(h, v.answer);
	h = mix(h, v.seatCount);
	/* Mid-question, a seat answering only moves the count, which is written in place. */
	if (v.phase != Phase::Question) {
		for (uint8_t i = 0; i < v.seatCount; i++) {
			h = mix(h, v.seats[i].uid);
			h = mix(h, v.seats[i].avatar);
			h = mix(h, v.seats[i].score);
			h = mix(h, v.seats[i].connected);
		}
	}
	return h;
}

void rebuild(const RoomView &v)
{
	lv_obj_clean(screen);
	clockLabel = barFill = digit = countLabel = nullptr;
	if (mode == Mode::Menu) {
		if (browsing) {
			buildRooms();
		} else {
			buildMenu();
		}
		return;
	}
	if (mode == Mode::Joined) {
		switch (player.stage()) {
			case Player::Stage::Joining: {
				char detail[40];
				snprintf(detail, sizeof(detail), "Asking for a seat.");
				buildStatusScreen("Joining", Tone::Accent, detail, "", false);
				return;
			}
			case Player::Stage::HostLost:
			case Player::Stage::Refused: buildGone(v); return;
			case Player::Stage::Browsing:
				if (browsing) {
					buildRooms();
				} else {
					buildMenu();
				}
				return;
			default: break;
		}
	}
	switch (v.phase) {
		case Phase::Lobby: buildLobby(v); break;
		case Phase::Countdown: buildCountdown(v); break;
		case Phase::Question:
		case Phase::Reveal: buildQuestion(v); break;
		case Phase::Final: buildFinal(v); break;
		default: break;
	}
}

void updateLive(const RoomView &v)
{
	const uint32_t secs = (v.remainingMs + 999) / 1000;
	char text[32];
	if (digit != nullptr) {
		snprintf(text, sizeof(text), "%u", (unsigned)(secs > 0 ? secs : 1));
		setTextIfChanged(digit, text);
	}
	if (clockLabel != nullptr && v.phase == Phase::Question) {
		snprintf(text, sizeof(text), "%us", (unsigned)secs);
		setTextIfChanged(clockLabel, text);
		setTextColourIfChanged(clockLabel, secs <= 3 ? colour::warn : colour::ink);
	}
	if (barFill != nullptr && v.phase == Phase::Question) {
		const party::Timing t;
		/* Even widths: the panel wants every flushed rectangle on an even column (docs/devices-esp32.md). */
		const int32_t w = (int32_t)((uint64_t)SAFE_W * v.remainingMs / t.questionMs) & ~1;
		if (lv_obj_get_width(barFill) != w) lv_obj_set_width(barFill, w);
		const uint32_t fill = secs <= 3 ? colour::warn : colour::accent;
		if (lv_color_to_u32(lv_obj_get_style_bg_color(barFill, LV_PART_MAIN)) != (0xFF000000u | fill)) {
			lv_obj_set_style_bg_color(barFill, hex(fill), LV_PART_MAIN);
		}
	}
	if (countLabel != nullptr && v.phase == Phase::Question) {
		snprintf(text, sizeof(text), "%u of %u answered", (unsigned)v.answeredCount, (unsigned)v.connectedCount);
		setTextIfChanged(countLabel, text);
	}
}

/* Chirps from `pulse_audio`, on the moments a person at the table should hear. */
void sounds(const RoomView &v)
{
	if (mode == Mode::Joined && player.stage() != lastStage &&
	    (player.stage() == Player::Stage::HostLost || player.stage() == Player::Stage::Refused)) {
		pulse_audio::play(pulse_audio::Chirp::Tumble);
	}
	lastStage = player.stage();
	if (!inRoom()) {
		lastPhase = Phase::Lobby;
		return;
	}
	const uint32_t second = (v.remainingMs + 999) / 1000;
	if (v.phase == Phase::Countdown && second != lastSecond && second > 0) {
		pulse_audio::play(pulse_audio::Chirp::Tick);
	}
	lastSecond = second;
	if (v.phase != lastPhase || v.round != lastRound) {
		const SeatView *me = v.me >= 0 ? &v.seats[v.me] : nullptr;
		if (v.phase == Phase::Question) {
			pulse_audio::play(pulse_audio::Chirp::Tap);
		} else if (v.phase == Phase::Reveal && me != nullptr && me->correct) {
			pulse_audio::play(pulse_audio::Chirp::Hop);
		} else if (v.phase == Phase::Reveal && v.myChoice != party::NO_CHOICE) {
			pulse_audio::play(pulse_audio::Chirp::Tumble);
		} else if (v.phase == Phase::Final && v.phase != lastPhase) {
			uint8_t top[party::MAX_SEATS];
			const uint8_t n = party::winners(v, top);
			bool iWon = false;
			for (uint8_t i = 0; i < n; i++) iWon = iWon || v.seats[top[i]].me;
			pulse_audio::play(iWon ? pulse_audio::Chirp::Win : pulse_audio::Chirp::Charge);
			/* Once per game, on the move into the standings; practice counts too. */
			if (me != nullptr) pulse_me::recordPartyGame(me->score, iWon);
		}
	}
	lastPhase = v.phase;
	lastRound = v.round;
}

/* ------------------------------------------------------------------------------ the lifecycle -- */

void populate()
{
	if (populated) return;
	populated = true;
	builtKey = 0;
}

void depopulate()
{
	if (!populated) return;
	lv_obj_clean(screen);
	clockLabel = barFill = digit = countLabel = nullptr;
	populated = false;
}

void onScreen(lv_event_t *event)
{
	if (lv_event_get_code(event) == LV_EVENT_SCREEN_LOAD_START) populate();
	if (lv_event_get_code(event) == LV_EVENT_SCREEN_UNLOADED) depopulate();
}

void closeParty()
{
	backToMenu();
	party_radio::end();
	party_radio::setPractice(false);
	practice = false;
	radioUp = false;
	opened = false;
	if (lv_screen_active() == screen && previous != nullptr) lv_screen_load(previous);
}

}  // namespace

void begin()
{
	if (screen != nullptr) return;
	screen = lv_obj_create(nullptr);
	paintGround(screen);
	lv_obj_add_event_cb(screen, onScreen, LV_EVENT_SCREEN_LOAD_START, nullptr);
	lv_obj_add_event_cb(screen, onScreen, LV_EVENT_SCREEN_UNLOADED, nullptr);
}

void open()
{
	if (screen == nullptr || active()) return;
	now_ms = millis();
	party_radio::setPractice(false);
	practice = false;
	radioUp = party_radio::begin();
	uid = radioUp ? party_radio::selfId() : 0;
	avatar = pulse_me::avatar();
	browsing = false;
	player.begin(uid, avatar, party::Device::Amoled, now_ms);
	mode = Mode::Menu;
	pending = Pending::None;
	opened = true;
	lastStage = Player::Stage::Browsing;
	lastPhase = Phase::Lobby;
	previous = lv_screen_active();
	lv_screen_load(screen);
	tick(now_ms);
}

bool active()
{
	return opened;
}

bool holdsRadio()
{
	return opened && !practice;
}

void tick(uint32_t now)
{
	if (!opened) return;
	now_ms = now;
	if (pending == Pending::Close) {
		pending = Pending::None;
		closeParty();
		return;
	}
	if (pending == Pending::Menu) {
		pending = Pending::None;
		backToMenu();
		/* Out of practice and back to the room list, which is the real radio's. */
		if (practice) startRadio(false);
	}
	if (pending == Pending::Practice) {
		pending = Pending::None;
		startPractice();
	}
	party_radio::tick(now);
	if (radioUp) pump();
	const RoomView v = room();
	sounds(v);
	if (now - lastAwake >= 1000) {
		/* A room is people watching a screen nobody is touching; the idle dimmer must not win. */
		lastAwake = now;
		pulse_charm::noteActivity();
	}
	if (!populated) return;
	const uint32_t k = key(v);
	if (k != builtKey) {
		builtKey = k;
		rebuild(v);
	}
	updateLive(v);
}

}  // namespace pulse_party
