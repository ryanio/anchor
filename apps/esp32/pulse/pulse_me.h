#ifndef ANCHOR_PULSE_ME_H
#define ANCHOR_PULSE_ME_H

#include <stdint.h>

#include "../../shell/player_stats.h"

/*
 * Me: the player this unit is at the offsite. Its name, its face, and its scores.
 *
 * The name is the party name (`party::avatarName`), one of sixteen, kept under `party/avatar` where
 * Party has always kept it, so a unit that already had a name keeps it. Party reads it from here and
 * no longer changes it; Me is where it is changed.
 *
 * The scores are `shell::PlayerStats`, stored as hex under `me/stats` (Preferences namespace `me`,
 * key `stats`), the key both handhelds use. Party adds a finished game, practice included; Floor
 * Guess adds each answer. Floor Guess used to keep only its best streak, under `floor/best`; the
 * first load folds that number into the stats, so nobody's record goes back to zero.
 */
namespace pulse_me {

void begin();

/* The party name and its index into `party::avatarName`. */
uint8_t avatar();
const char *name();
void setAvatar(uint8_t avatar);

const shell::PlayerStats &stats();

/* A finished party game: this player's final points and whether they came first (ties count). */
void recordPartyGame(uint32_t points, bool won);

/* One Floor Guess answer, with the streak after it (zero after a wrong one). True on a new best. */
bool recordFloorAnswer(bool right, uint16_t streak);

/* Open the Me place, remembering the screen to go back to. */
void open();

}  // namespace pulse_me

#endif /* ANCHOR_PULSE_ME_H */
