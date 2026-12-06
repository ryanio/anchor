#pragma once

#include <stdint.h>

// The four places of the Anchor OS, in the order both handhelds show them.
//
// The Cardputer's launcher and the ESP32's home grid both read this table, so a place has one name,
// one key and one position on every unit. Key `1` opens Play on a Cardputer; the top left tile
// opens Play on an ESP32. See docs/os.md.
namespace shell {

enum class Place : uint8_t { Play, Market, Me, Settings, COUNT };
constexpr uint8_t PLACE_COUNT = (uint8_t)Place::COUNT;

struct PlaceInfo {
	Place place;
	const char *name;  // the tile and header title: one short word
	const char *hint;  // the line under it: what you do there
	char key;          // the Cardputer key that jumps to it
};

constexpr PlaceInfo PLACES[PLACE_COUNT] = {
    {Place::Play, "Play", "Party, Floor Guess, games", '1'},
    {Place::Market, "Market", "What is trending", '2'},
    {Place::Me, "Me", "Your name, face and scores", '3'},
    {Place::Settings, "Settings", "Wi-Fi, sound, about", '4'},
};

inline const PlaceInfo &placeInfo(Place p)
{
	return PLACES[(uint8_t)p < PLACE_COUNT ? (uint8_t)p : 0];
}

// The place a Cardputer key opens, or COUNT when the key is not one of them.
inline Place placeForKey(char key)
{
	for (const PlaceInfo &info : PLACES) {
		if (info.key == key) {
			return info.place;
		}
	}
	return Place::COUNT;
}

// The words every screen uses for the same thing, so the two devices say it the same way.
namespace words {
constexpr const char *OS_NAME = "Anchor";
constexpr const char *BACK = "Back";
constexpr const char *PRACTICE = "Practice";
constexpr const char *HOST = "Host a room";
constexpr const char *JOIN = "Join";
constexpr const char *PLAY_AGAIN = "Play again";
constexpr const char *OFFLINE = "Offline";
}  // namespace words

}  // namespace shell
