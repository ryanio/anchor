// Coral on the Cardputer ADV: four views over gwei, glyphbots, coral and
// voxels. See docs/ROADMAP.md for what lands when.

#include <M5Cardputer.h>
#include <WiFi.h>

#ifndef FLINT_BOOT_PROBE
#define FLINT_BOOT_PROBE 0
#endif

#if FLINT_BOOT_PROBE
#include <ArduinoJson.h>
#endif

#include "motion.h"
#include "net.h"
#include "profile.h"
#include "rest.h"
#include "store.h"
#include "ui.h"
#include "version.h"
#include "view.h"

namespace {

#if FLINT_BOOT_PROBE
// An explicit diagnostic build can make one request after association to
// measure TLS memory. Normal operation leaves this off so joining WiFi never
// blocks the interface on an unrelated HTTPS request.
constexpr const char *PROBE_URL = "https://gwei.ryanio.com/api/gas";

bool probed = false;
#endif

void bootReport()
{
	Serial.printf("\nflint %s, built %s %s\n", FW_VERSION, __DATE__, __TIME__);
	Serial.printf("chip %s rev %d, %d cores at %u MHz\n", ESP.getChipModel(),
	              (int)ESP.getChipRevision(), (int)ESP.getChipCores(),
	              (unsigned)getCpuFrequencyMhz());
	Serial.printf("flash %u KB, sketch %u KB of %u KB\n", (unsigned)(ESP.getFlashChipSize() / 1024),
	              (unsigned)(ESP.getSketchSize() / 1024),
	              (unsigned)((ESP.getSketchSize() + ESP.getFreeSketchSpace()) / 1024));
	Serial.printf("mac %s\n", WiFi.macAddress().c_str());

	// The two lines the Stage 1 gate exists for. PSRAM support is compiled in,
	// so psramFound is a real probe of the hardware and not a build setting:
	// none here means the womp decode has to stream.
	if (psramFound()) {
		Serial.printf("psram yes, %u KB total, %u KB free\n", (unsigned)(ESP.getPsramSize() / 1024),
		              (unsigned)(ESP.getFreePsram() / 1024));
	} else {
		Serial.println("psram none");
	}
	// Which way up the BMI270 is glued is the one thing the axis constants in
	// motion.cpp cannot be reasoned out, so the raw sample is printed here.
	// Face up on a desk it should read near 0, 0, +1. Whichever number is not
	// where this says it should be names the sign to flip.
	if (motion::available()) {
		float ax = 0.0f;
		float ay = 0.0f;
		float az = 0.0f;
		M5.Imu.getAccel(&ax, &ay, &az);
		Serial.printf("imu yes, accel %.2f %.2f %.2f g\n", ax, ay, az);
	} else {
		Serial.println("imu none");
	}

	Serial.printf("heap %u KB free of %u KB, largest block %u KB\n",
	              (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(ESP.getHeapSize() / 1024),
	              (unsigned)(ESP.getMaxAllocHeap() / 1024));
}

void bootCard()
{
	char text[40];
	ui::clearBody();
	// The system's own name, which an app pack sets from appBegin. The build number is on the serial
	// line above and on the app's about screen, not here.
	ui::header(view::home(), "starting");

	snprintf(text, sizeof(text), "heap  %u KB free", (unsigned)(ESP.getFreeHeap() / 1024));
	ui::line(0, text);
	snprintf(text, sizeof(text), "psram %s", psramFound() ? "yes" : "none");
	ui::line(1, text, psramFound() ? ui::GOOD : ui::WARN);
	snprintf(text, sizeof(text), "flash %u KB", (unsigned)(ESP.getFlashChipSize() / 1024));
	ui::line(2, text);
	snprintf(text, sizeof(text), "imu   %s", motion::available() ? "yes" : "none");
	ui::line(3, text, motion::available() ? ui::GOOD : ui::DIM);
	if (profile::network()) {
		ui::line(4, net::haveCredentials() ? "joining wifi" : "no wifi saved yet", ui::DIM);
	} else {
		ui::line(4, "profile: no radio", ui::DIM);
	}
	ui::statusBar(view::home());
}

#if FLINT_BOOT_PROBE
void probe()
{
	// Only one field is read, so the filter keeps the rest of the payload out
	// of RAM entirely. Every view fetches this way.
	JsonDocument filter;
	filter["baseFeeGwei"] = true;

	JsonDocument doc;
	const uint32_t before = ESP.getFreeHeap();
	const net::Result r = net::getJson(PROBE_URL, doc, &filter);
	const uint32_t after = ESP.getFreeHeap();

	Serial.printf("probe: tls %s, heap %u KB before, %u KB after, %u KB low water\n",
	              net::statusText(r.status), (unsigned)(before / 1024), (unsigned)(after / 1024),
	              (unsigned)(ESP.getMinFreeHeap() / 1024));
	if (r.ok()) {
		Serial.printf("probe: base fee %.4f gwei\n", doc["baseFeeGwei"].as<float>());
	}

	char text[32];
	snprintf(text, sizeof(text), "net %s", net::statusText(r.status));
	view::note(text);
}
#endif

}  // namespace

void setup()
{
	auto cfg = M5.config();
	M5Cardputer.begin(cfg, true);
	Serial.begin(115200);

	ui::begin();
	store::begin();
	bootReport();
	// A profile whose apps read no network brings no radio up. The Anchor
	// panel is the case: its data comes down the USB cable from a desktop,
	// because the service behind it binds loopback and never the LAN, so a
	// radio here would be attack surface with nothing to gain by it.
	if (profile::network()) {
		net::begin();
	}
	view::begin();

	// Long enough to read the heap and PSRAM lines without a serial cable.
	bootCard();
	delay(2000);
	view::repaint();
}

void loop()
{
	M5Cardputer.update();

	motion::update();
	// isPressed rather than isChange: isChange is consuming. It compares the
	// key count against the last time anybody asked and updates that count as
	// it answers, so the first caller in a pass is the only one who hears
	// about a keypress. view::loop is the one that has to hear it, so nothing
	// else on the way there is allowed to ask. A key being held is all this
	// needs to know anyway.
	rest::loop(M5Cardputer.Keyboard.isPressed() != 0);

	if (profile::network()) {
		net::loop();
	}

#if FLINT_BOOT_PROBE
	if (profile::network() && !probed && net::online()) {
		probed = true;
		probe();
	}
#endif

	view::loop();
	delay(5);
}
