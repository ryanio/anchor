#include "../net.h"
#include "../ui.h"
#include "../version.h"
#include "../view.h"

// WiFi typed on the device, so a unit works for whoever holds it. A candidate
// reaches NVS only after association and then wins over the compiled fallback.
namespace {

enum class Screen : uint8_t { Status, Picking, Typing, Joining };

constexpr int SCAN_RUNNING = -1;
constexpr int SCAN_FAILED = -2;
constexpr int MAX_LISTED = 24;
constexpr int ROWS = 5;  // list rows on screen at once
constexpr size_t SSID_MAX = 32;
constexpr size_t PASSPHRASE_MAX = 63;
constexpr uint32_t SPIN_MS = 120;
constexpr int SPIN_X = ui::W / 2;
constexpr int SPIN_PICKING_Y = 76;
constexpr int SPIN_JOINING_Y = 84;

constexpr const char *ACTIONS[] = {
    "change network",
    "type another network",
    "forget this network",
};
constexpr int ACTION_COUNT = sizeof(ACTIONS) / sizeof(ACTIONS[0]);

Screen screen = Screen::Status;
int action = 0;
int pick = 0;
int pickTop = 0;
int listed = 0;
int order[MAX_LISTED];
struct Choice {
	int profile = -1;
	int scan = -1;
};
Choice choices[MAX_LISTED];
bool scanning = false;
bool scanFailed = false;
bool typingSsid = false;
bool reveal = false;  // a passphrase is drawn as dots until tab peeks at it
String targetSsid;
String entry;
uint32_t lastSpin = 0;
net::Wifi seenState = net::Wifi::Off;

const char *stateText()
{
	switch (net::state()) {
		case net::Wifi::Online:
			return "wifi connected";
		case net::Wifi::Joining:
			return "joining";
		case net::Wifi::Failed:
			return "join failed";
		default:
			return "idle";
	}
}

uint16_t stateColor()
{
	switch (net::state()) {
		case net::Wifi::Online:
			return ui::GOOD;
		case net::Wifi::Joining:
			return ui::WARN;
		case net::Wifi::Failed:
			return ui::BAD;
		default:
			return ui::DIM;
	}
}

void toStatus()
{
	screen = Screen::Status;
	entry = "";
	view::repaint();
}

void startScan()
{
	listed = 0;
	pick = 0;
	pickTop = 0;
	scanning = net::scanStart();
	screen = Screen::Picking;
	view::repaint();
}

// Strongest first, and a hidden network has no name to show.
void collectScan()
{
	const int n = net::scanCount();
	if (n == SCAN_RUNNING) {
		return;
	}
	scanning = false;
	scanFailed = n == SCAN_FAILED;
	listed = 0;
	for (int i = 0; i < net::profileCount() && listed < MAX_LISTED; i++) {
		choices[listed++].profile = i;
	}
	if (n > 0) {
		int ordered = 0;
		for (int i = 0; i < n && ordered < MAX_LISTED; i++) {
			if (net::scanSsid(i).isEmpty()) {
				continue;
			}
			int slot = ordered++;
			while (slot > 0 && net::scanRssi(order[slot - 1]) < net::scanRssi(i)) {
				order[slot] = order[slot - 1];
				slot--;
			}
			order[slot] = i;
		}
		// Strongest first, so the first access point with a name is the one kept. A mesh or a dual
		// band router answers once per radio and used to list the same name two or three times.
		for (int i = 0; i < ordered && listed < MAX_LISTED; i++) {
			const int scan = order[i];
			const String ssid = net::scanSsid(scan);
			if (net::profileIndex(ssid.c_str()) >= 0) {
				continue;
			}
			bool seen = false;
			for (int j = 0; j < i && !seen; j++) {
				seen = net::scanSsid(order[j]) == ssid;
			}
			if (!seen) {
				choices[listed++] = {.profile = -1, .scan = scan};
			}
		}
	}
	view::repaint();
}

String choiceSsid(const Choice &choice)
{
	return choice.profile >= 0 ? net::profileSsid(choice.profile) : net::scanSsid(choice.scan);
}

void beginTyping(const String &ssid, bool forSsid)
{
	targetSsid = ssid;
	typingSsid = forSsid;
	entry = "";
	reveal = false;
	screen = Screen::Typing;
	view::repaint();
}

void joinWith(const String &ssid, const String &pass)
{
	net::scanClear();
	net::saveCredentials(ssid.c_str(), pass.c_str());
	seenState = net::state();
	screen = Screen::Joining;
	view::repaint();
}

void drawStatus()
{
	char text[48];
	ui::clearBody();
	ui::header("Wi-Fi", stateText(), stateColor());

	// The saved name is only "wifi" while the unit is actually on it. Out of range of it, this line
	// read "wifi  <name>" in white above "joining", which looked like being connected to it.
	const char *name = net::ssid();
	snprintf(text, sizeof(text), "%s  %s", net::online() ? "wifi" : "saved",
	         name[0] == '\0' ? "none set" : name);
	ui::line(0, text);

	if (net::online()) {
		snprintf(text, sizeof(text), "%s  %s", stateText(), net::ip().toString().c_str());
	} else {
		const char *where = !net::haveCredentials()       ? "no network saved yet"
		                    : net::credentialsAreStored() ? "saved on this unit"
		                                                  : "built into this build";
		snprintf(text, sizeof(text), "%s  %s", stateText(), where);
	}
	ui::line(1, text, stateColor());

	constexpr uint8_t ACTION_ICONS[] = {icons::WIFI, icons::KEYBOARD, icons::TRASH};
	for (int i = 0; i < ACTION_COUNT; i++) {
		const bool on = i == action;
		const bool dim = i == 2 && !net::credentialsAreStored();
		const uint16_t color = dim ? ui::RULE : (on ? ui::CORAL : ui::FG);
		ui::line(3 + i, ACTIONS[i], color, 24);
		ui::icon(ACTION_ICONS[i], 5, ui::TITLE_H + (3 + i) * ui::LINE_H + 2, color);
	}
	ui::hint("[ok] picks", "[esc] back");
}

void drawPicking()
{
	char text[48];
	ui::clearBody();

	if (scanning) {
		ui::header("Networks", "looking");
		ui::line(1, "  looking around", ui::DIM);
		ui::spinner(SPIN_X, SPIN_PICKING_Y);
		ui::hint(nullptr, "[esc] back");
		return;
	}

	if (scanFailed) {
		ui::header("Networks");
		ui::line(1, "  the scan did not run", ui::WARN);
		ui::hint("[ok] scans again", "[esc] back");
		return;
	}

	if (listed == 0) {
		ui::header("Networks");
		ui::line(1, "  nothing found", ui::DIM);
		ui::hint("[ok] scans again", "[esc] back");
		return;
	}

	snprintf(text, sizeof(text), "%d found", listed);
	ui::header("Networks", text);

	if (pick < pickTop) {
		pickTop = pick;
	} else if (pick >= pickTop + ROWS) {
		pickTop = pick - ROWS + 1;
	}

	for (int row = 0; row < ROWS; row++) {
		const int i = pickTop + row;
		if (i >= listed) {
			break;
		}
		const bool on = i == pick;
		const bool saved = choices[i].profile >= 0;
		const int scan = choices[i].scan;
		snprintf(text, sizeof(text), "%s%s%s", on ? "> " : "  ",
		         saved                 ? "+ "
		         : net::scanOpen(scan) ? ""
		                               : "* ",
		         choiceSsid(choices[i]).c_str());
		ui::line(row, text, on ? ui::CORAL : ui::FG);
		if (saved) {
			snprintf(text, sizeof(text), "saved");
		} else {
			snprintf(text, sizeof(text), "%d", (int)net::scanRssi(scan));
		}
		ui::lineAt(ui::TITLE_H + row * ui::LINE_H, text, ui::DIM, textdatum_t::top_right);
	}
	ui::hint("[ok] joins", "[esc] back");
}

void drawTyping()
{
	char text[PASSPHRASE_MAX + 20];
	ui::clearBody();

	if (typingSsid) {
		ui::header("Network name");
	} else {
		ui::header("Passphrase", targetSsid.c_str());
	}

	// A passphrase is dots until it is asked for. The unit is held in front of
	// whoever is nearby and the screen is the only place it exists in the
	// clear, so anything secret typed here is drawn this way. A network name
	// is not secret and is drawn as it is typed.
	const char *shown = entry.c_str();
	char dots[PASSPHRASE_MAX + 1];
	if (!typingSsid && !reveal) {
		const size_t n = entry.length();
		memset(dots, '*', n);
		dots[n] = '\0';
		shown = dots;
	}
	snprintf(text, sizeof(text), "%s_", shown);
	ui::line(1, text);

	ui::line(3, "[del] erases a character", ui::DIM);
	if (!typingSsid) {
		ui::line(
		    4, reveal ? "[tab] hides it  [fn][esc] backtick" : "[tab] shows it  [fn][esc] backtick",
		    ui::DIM);
	}
	ui::hint("[ok] joins", "[esc] cancels");
}

void drawJoining()
{
	char text[48];
	ui::clearBody();
	ui::header("Joining", stateText(), stateColor());
	snprintf(text, sizeof(text), "%s", net::ssid());
	ui::line(0, text);
	ui::line(1, stateText(), stateColor());

	ui::hint(nullptr, "[esc] back");
	if (net::state() == net::Wifi::Joining) {
		ui::spinner(SPIN_X, SPIN_JOINING_Y);
		return;
	}
	if (net::online()) {
		snprintf(text, sizeof(text), "%s", net::ip().toString().c_str());
		ui::line(2, text, ui::GOOD);
		ui::line(
		    4, net::credentialsAreStored() ? "associated and saved" : "associated for this session",
		    ui::DIM);
	} else {
		ui::line(2, "check the passphrase", ui::DIM);
	}
}

void draw()
{
	switch (screen) {
		case Screen::Picking:
			drawPicking();
			break;
		case Screen::Typing:
			drawTyping();
			break;
		case Screen::Joining:
			drawJoining();
			break;
		default:
			drawStatus();
			break;
	}
}

void enter()
{
	screen = Screen::Status;
	seenState = net::state();
	action = 0;
	entry = "";
	reveal = false;
}

void leave()
{
	if (net::candidatePending()) {
		net::cancelCandidate();
	}
	net::scanClear();
	scanning = false;
	entry = "";
	reveal = false;
}

void tick()
{
	// The spinner is stepped where it stands, the way Calm draws its ring. A
	// full repaint clears the body first, and eight of those a second is the
	// whole screen strobing while it waits.
	if (screen == Screen::Picking && scanning) {
		collectScan();
		if (scanning && millis() - lastSpin > SPIN_MS) {
			lastSpin = millis();
			ui::spinner(SPIN_X, SPIN_PICKING_Y);
		}
		return;
	}
	if (screen == Screen::Status && net::state() != seenState) {
		seenState = net::state();
		view::repaint();
		return;
	}
	if (screen == Screen::Joining) {
		if (net::state() != seenState) {
			seenState = net::state();
			view::repaint();
		} else if (net::state() == net::Wifi::Joining && millis() - lastSpin > SPIN_MS) {
			lastSpin = millis();
			ui::spinner(SPIN_X, SPIN_JOINING_Y);
		}
	}
}

bool statusKey(const view::Key &k)
{
	if (k.up) {
		action = (action + ACTION_COUNT - 1) % ACTION_COUNT;
	} else if (k.down) {
		action = (action + 1) % ACTION_COUNT;
	} else if (k.enter || k.right) {
		switch (action) {
			case 0:
				startScan();
				return true;
			case 1:
				beginTyping("", true);
				return true;
			default:
				net::forgetCredentials();
				view::note("network forgotten");
				break;
		}
	} else {
		return false;
	}
	view::repaint();
	return true;
}

bool pickingKey(const view::Key &k)
{
	if (k.del || k.left) {
		net::scanClear();
		toStatus();
	} else if (scanning) {
		return true;  // a scan is running, so there is nothing to pick yet
	} else if (listed == 0 && k.enter) {
		startScan();
	} else if (k.up && listed > 0) {
		pick = (pick + listed - 1) % listed;
	} else if (k.down && listed > 0) {
		pick = (pick + 1) % listed;
	} else if ((k.enter || k.right) && listed > 0) {
		const Choice &choice = choices[pick];
		if (choice.profile >= 0) {
			net::scanClear();
			net::selectProfile(choice.profile);
			seenState = net::state();
			screen = Screen::Joining;
			view::repaint();
		} else if (net::scanOpen(choice.scan)) {
			const String name = net::scanSsid(choice.scan);
			joinWith(name, "");
		} else {
			const String name = net::scanSsid(choice.scan);
			beginTyping(name, false);
		}
		return true;
	} else {
		return false;
	}
	view::repaint();
	return true;
}

bool typingKey(const view::Key &k)
{
	const size_t limit = typingSsid ? SSID_MAX : PASSPHRASE_MAX;

	if (k.enter) {
		if (typingSsid) {
			if (entry.isEmpty()) {
				return true;
			}
			beginTyping(entry, false);
		} else {
			joinWith(targetSsid, entry);
		}
		return true;
	}
	if (k.del) {
		if (entry.isEmpty()) {
			toStatus();
		} else {
			entry.remove(entry.length() - 1);
			view::repaint();
		}
		return true;
	}
	// Tab peeks at what has been typed. It cannot be part of a passphrase, so
	// nothing is given up by spending it here.
	if (k.tab && !typingSsid) {
		reveal = !reveal;
		view::repaint();
		return true;
	}
	if (k.space && entry.length() < limit) {
		entry += ' ';
		view::repaint();
		return true;
	}
	// The arrow keys print their own characters, and a passphrase is as likely
	// to hold one as any other symbol, so nothing here treats them as cursors.
	if (k.ch >= ' ' && k.ch <= '~' && entry.length() < limit) {
		entry += k.ch;
		view::repaint();
		return true;
	}
	return false;
}

bool key(const view::Key &k)
{
	switch (screen) {
		case Screen::Picking:
			return pickingKey(k);
		case Screen::Typing:
			return typingKey(k);
		case Screen::Joining:
			if (k.del || k.enter || k.left) {
				if (net::candidatePending()) {
					net::cancelCandidate();
				}
				toStatus();
				return true;
			}
			return false;
		default:
			return statusKey(k);
	}
}

// Escape steps back to the status screen from a list, a passphrase or a join, and only from the
// status screen out of Setup, so a half typed passphrase is one press from where it started.
bool back()
{
	if (screen == Screen::Status) {
		return false;
	}
	if (net::candidatePending()) {
		net::cancelCandidate();
	}
	net::scanClear();
	scanning = false;
	toStatus();
	return true;
}

const view::View kSetup = {
    .name = "Setup",
    .source = "SETUP",
    .order = view::ORDER_LAST,
    .icon = icons::SETTINGS,
    .enter = enter,
    .leave = leave,
    .draw = draw,
    .tick = tick,
    .key = key,
    .back = back,
};

}  // namespace

VIEW_REGISTER(kSetup);
