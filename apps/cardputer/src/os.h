#pragma once

#include <stdint.h>

#include <initializer_list>

#include "../../shell/places.h"
#include "../../shell/player_stats.h"

// What the four places share on a Cardputer: the player (name and scores), the settings every
// screen reads (sound, brightness), the chirps, and the one menu row Play and Settings both draw.
// The places themselves are in places.cpp; the spec is docs/os.md.
namespace os {

// ---------------------------------------------------------------------------------- settings

bool soundOn();
void setSound(bool on);

constexpr uint8_t BRIGHTNESS_LEVELS = 3;
uint8_t brightness();  // 0 low, 1 medium, 2 high
void setBrightness(uint8_t level);
const char *brightnessName(uint8_t level);

// Puts the saved brightness on the panel. Called once at boot.
void applySettings();

// ------------------------------------------------------------------------------------ player

// Your name: one of party::avatarName's sixteen. Me changes it and Party plays under it, both from
// the same stored value (`party.avatar`, the key Party has always used).
uint8_t avatar();
void setAvatar(uint8_t a);
const char *name();
// The colour your name wears, the same one Party draws your seat in.
uint16_t avatarColour(uint8_t a);

// Scores across the offsite, kept in NVS under shell::STATS_KEY.
const shell::PlayerStats &stats();
void recordPartyGame(uint32_t points, bool won);
// Returns true when the answer set a new best streak.
bool recordFloorAnswer(bool right, uint16_t streak);

// ------------------------------------------------------------------------------------ sound
//
// The same chirps everywhere: a tap confirm, a right answer, a wrong answer, and the win tune. A
// view may queue its own short tune too; everything goes through play(), which stays silent when
// sound is off in Settings. tone() replaces whatever is playing, so the queue waits in tickSound()
// for each note to end, and every view that plays calls tickSound() from its tick.

struct Note {
	float hz;
	uint16_t ms;
};

void play(std::initializer_list<Note> notes);
void tickSound();
void stopSound();
void tap();
void right();
void wrong();
void win();

// ------------------------------------------------------------------------------------ drawing

// A numbered menu row, ROW_H tall at y: the number (which is also its key), the label, and a short
// reading at the right end. The selected row sits on the panel colour with the accent bar at its
// left, the same cursor Market's list draws.
constexpr int ROW_H = 21;
constexpr int ROW_PITCH = 23;
constexpr int ROWS_TOP = 19;
void menuRow(int index, const char *label, const char *detail, bool selected, uint16_t detailColour);

}  // namespace os
