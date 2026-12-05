#include "net.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include "ca_roots.h"
#include "net_lifecycle.h"
#include "net_profiles.h"
#include "store.h"
#include "version.h"

// A dev unit can compile its network in. Nothing else should: credentials
// typed on the device win over these, and a unit meant to be given away
// carries none of them. A fresh clone has to build without the file at all.
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif

namespace net {

namespace {

constexpr uint32_t JOIN_TIMEOUT_MS = 20000;
constexpr uint32_t CANDIDATE_FAILURE_MS = 5000;
constexpr uint32_t CONNECT_TIMEOUT_MS = 8000;
constexpr uint32_t READ_TIMEOUT_MS = 12000;
constexpr int HANDSHAKE_TIMEOUT_S = 12;

// The Coral round turns over on the ET day, so the device keeps ET rather than
// UTC and localtime_r gives the boundary for free.
constexpr const char *TZ_ET = "EST5EDT,M3.2.0,M11.1.0/2";

constexpr const char *USER_AGENT = "cardputer-flint/" FW_VERSION;

// Any time after this is a clock that SNTP has actually set.
constexpr time_t CLOCK_SANE = 1735689600;  // 2025 01 01

Wifi st = Wifi::Off;
uint32_t joinStarted = 0;
uint32_t candidateFailedAt = 0;
bool clockOk = false;
net_lifecycle::Backoff retry;
net_lifecycle::Revision connectionRevision;
net_profiles::Profiles profiles;

String netSsid;
String netPass;
bool fromStore = false;
bool candidate = false;

// A scan and a join cannot share the radio. The IDF refuses to start a scan while the station is
// connecting, and a connect started mid scan aborts the scan, which Arduino then reports as a scan
// that finished with nothing. Out of range of the saved network the retry loop is connecting for
// most of every cycle, so a rescan in Setup came back empty until one happened to land between
// attempts. So a scan request stops a join in progress, the retry loop waits while a scan is wanted
// or running, and the join resumes as soon as the scan is over.
constexpr uint32_t SCAN_START_WINDOW_MS = 3000;
bool scanWanted = false;
uint32_t scanWantedAt = 0;
bool holding = false;  // hold(): the radio is lent out
bool scanGaveUp = false;
bool rejoinAfterScan = false;

bool scanBusy()
{
	return scanWanted || WiFi.scanComplete() == WIFI_SCAN_RUNNING;
}

void tryStartScan()
{
	WiFi.scanDelete();
	if (WiFi.scanNetworks(true, true) == WIFI_SCAN_RUNNING) {
		scanWanted = false;
	} else if (millis() - scanWantedAt >= SCAN_START_WINDOW_MS) {
		scanWanted = false;
		scanGaveUp = true;
		Serial.println("net: scan would not start");
	}
}
String previousSsid;
String previousPass;
bool previousFromStore = false;

void loadPreferred()
{
	const net_profiles::Entry *preferred = profiles.at(0);
	if (preferred != nullptr) {
		netSsid = preferred->ssid;
		netPass = preferred->password;
		fromStore = true;
	} else {
		netSsid = WIFI_SSID;
		netPass = WIFI_PASSWORD;
		fromStore = false;
	}
}

// Counts what the parser or the sink actually pulled, so a Result reports real
// bytes rather than an advertised content length.
class CountingStream : public Stream {
public:
	explicit CountingStream(Stream &source) : _source(source)
	{
		setTimeout(source.getTimeout());
	}

	int available() override
	{
		return _source.available();
	}

	int read() override
	{
		int c = _source.read();
		if (c >= 0) {
			_count++;
		}
		return c;
	}

	int peek() override
	{
		return _source.peek();
	}

	size_t readBytes(char *buffer, size_t length) override
	{
		size_t n = _source.readBytes(buffer, length);
		_count += n;
		return n;
	}

	size_t write(uint8_t b) override
	{
		return _source.write(b);
	}

	size_t write(const uint8_t *buffer, size_t size) override
	{
		return _source.write(buffer, size);
	}

	void flush() override
	{
		_source.flush();
	}

	size_t count() const
	{
		return _count;
	}

private:
	Stream &_source;
	size_t _count = 0;
};

void join()
{
	connectionRevision.advance();
	st = Wifi::Joining;
	joinStarted = millis();
	WiFi.begin(netSsid.c_str(), netPass.c_str());
	Serial.printf("net: joining %s network\n", candidate   ? "candidate"
	                                           : fromStore ? "saved"
	                                                       : "built in");
}

void onOnline()
{
	retry.reset();
	if (candidate) {
		fromStore = profiles.remember(netSsid, netPass);
		candidate = false;
	} else if (fromStore) {
		profiles.remember(netSsid, netPass);
	}
	Serial.printf("net: online as %s, rssi %d dBm, heap %u free\n",
	              WiFi.localIP().toString().c_str(), (int)WiFi.RSSI(), (unsigned)ESP.getFreeHeap());
	configTzTime(TZ_ET, "pool.ntp.org", "time.nist.gov", "time.google.com");
}

// HTTPClient reports its own transport failures as small negatives. Fold them
// into the two cases a view can do anything about.
int mapClientError(int code)
{
	switch (code) {
		case HTTPC_ERROR_CONNECTION_REFUSED:
		case HTTPC_ERROR_NOT_CONNECTED:
		case HTTPC_ERROR_NO_HTTP_SERVER:
			return ERR_CONNECT;
		default:
			return ERR_TRANSPORT;
	}
}

bool prepare(HTTPClient &http, WiFiClientSecure &client, const char *url, const char *accept)
{
	client.setCACert(CA_ROOTS);
	client.setHandshakeTimeout(HANDSHAKE_TIMEOUT_S);
	client.setTimeout(READ_TIMEOUT_MS / 1000);

	if (!http.begin(client, url)) {
		return false;
	}
	http.setConnectTimeout(CONNECT_TIMEOUT_MS);
	http.setTimeout(READ_TIMEOUT_MS);
	http.setUserAgent(USER_AGENT);
	http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
	http.setRedirectLimit(3);
	// HTTP/1.0 so the server answers with a plain body. Over 1.1 it is free to
	// chunk, and getStream() hands back the chunk framing along with the bytes,
	// which the JSON parser and a JPEG decoder both choke on.
	http.useHTTP10(true);
	if (accept != nullptr) {
		http.addHeader("Accept", accept);
	}
	return true;
}

bool ready(Result &r)
{
	if (netSsid.isEmpty()) {
		r.status = ERR_NO_CREDENTIALS;
		return false;
	}
	if (st != Wifi::Online) {
		r.status = ERR_NO_WIFI;
		return false;
	}
	return true;
}

void report(const char *url, const Result &r)
{
	Serial.printf("net: %s %s %u B in %u ms, heap %u free, %u low\n", statusText(r.status), url,
	              (unsigned)r.bytes, (unsigned)r.ms, (unsigned)ESP.getFreeHeap(),
	              (unsigned)ESP.getMinFreeHeap());
}

}  // namespace

void begin()
{
	profiles.load();
	loadPreferred();

	// The radio comes up either way. Scanning has to work on a device that has
	// never been told a network, because that is the one that needs Setup.
	WiFi.persistent(false);
	WiFi.mode(WIFI_STA);
	WiFi.setAutoReconnect(false);
	WiFi.setSleep(true);

	if (netSsid.isEmpty()) {
		st = Wifi::Off;
		Serial.println("net: no network set, waiting for one from Setup");
		return;
	}
	join();
}

void loop()
{
	if (holding) {
		return;
	}
	if (scanWanted) {
		tryStartScan();
	}
	if (st == Wifi::Off) {
		return;
	}

	const bool linked = WiFi.status() == WL_CONNECTED;
	switch (st) {
		case Wifi::Joining:
			if (linked) {
				st = Wifi::Online;
				onOnline();
			} else if (millis() - joinStarted > JOIN_TIMEOUT_MS) {
				st = Wifi::Failed;
				WiFi.disconnect();
				connectionRevision.advance();
				if (candidate) {
					candidateFailedAt = millis();
					Serial.println("net: candidate join failed, saved profiles unchanged");
				} else {
					const uint32_t wait = retry.fail(millis());
					Serial.printf("net: join failed, retrying in %u ms\n", (unsigned)wait);
				}
			}
			break;
		case Wifi::Failed:
			if (candidate && millis() - candidateFailedAt >= CANDIDATE_FAILURE_MS) {
				cancelCandidate();
			} else if (!candidate && !scanBusy() && (rejoinAfterScan || retry.ready(millis()))) {
				rejoinAfterScan = false;
				join();
			}
			break;
		case Wifi::Online:
			if (!linked) {
				WiFi.disconnect();
				connectionRevision.advance();
				st = Wifi::Failed;
				const uint32_t wait = retry.fail(millis());
				Serial.printf("net: link dropped, retrying in %u ms\n", (unsigned)wait);
			}
			break;
		default:
			break;
	}

	if (!clockOk && st == Wifi::Online && time(nullptr) > CLOCK_SANE) {
		clockOk = true;
		time_t now = time(nullptr);
		struct tm tm;
		localtime_r(&now, &tm);
		Serial.printf("net: clock set, %04d %02d %02d %02d:%02d ET\n", tm.tm_year + 1900,
		              tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
	}
}

void reconnect()
{
	if (netSsid.isEmpty()) {
		return;
	}
	WiFi.disconnect();
	connectionRevision.advance();
	retry.reset();
	join();
}

void hold(bool on)
{
	if (on == holding) {
		return;
	}
	holding = on;
	if (on) {
		scanWanted = false;
		rejoinAfterScan = false;
		WiFi.scanDelete();
		WiFi.disconnect();
		connectionRevision.advance();
		st = Wifi::Off;
		Serial.println("net: radio lent out, not joining");
		return;
	}
	Serial.println("net: radio back");
	if (!netSsid.isEmpty()) {
		retry.reset();
		join();
	}
}

bool held()
{
	return holding;
}

Wifi state()
{
	return st;
}

bool online()
{
	return st == Wifi::Online;
}

uint32_t revision()
{
	return connectionRevision.get();
}

const char *ssid()
{
	return netSsid.c_str();
}

bool haveCredentials()
{
	return !netSsid.isEmpty();
}

bool credentialsAreStored()
{
	return fromStore;
}

bool candidatePending()
{
	return candidate;
}

bool saveCredentials(const char *ssid, const char *password)
{
	if (ssid == nullptr || strlen(ssid) == 0) {
		return false;
	}
	if (!candidate) {
		previousSsid = netSsid;
		previousPass = netPass;
		previousFromStore = fromStore;
	}
	netSsid = ssid;
	netPass = password == nullptr ? "" : password;
	fromStore = false;
	candidate = true;
	WiFi.disconnect();
	connectionRevision.advance();
	retry.reset();
	join();
	return true;
}

void cancelCandidate()
{
	if (!candidate) {
		return;
	}
	WiFi.disconnect();
	connectionRevision.advance();
	candidate = false;
	netSsid = previousSsid;
	netPass = previousPass;
	fromStore = previousFromStore;
	retry.reset();
	if (netSsid.isEmpty()) {
		st = Wifi::Off;
		return;
	}
	join();
}

int profileCount()
{
	return profiles.count();
}

String profileSsid(int index)
{
	const net_profiles::Entry *entry = profiles.at(index);
	return entry == nullptr ? String("") : entry->ssid;
}

int profileIndex(const char *ssid)
{
	return profiles.find(ssid);
}

bool selectProfile(int index)
{
	const net_profiles::Entry *entry = profiles.at(index);
	if (entry == nullptr) {
		return false;
	}
	if (candidate) {
		candidate = false;
	}
	netSsid = entry->ssid;
	netPass = entry->password;
	fromStore = true;
	WiFi.disconnect();
	connectionRevision.advance();
	retry.reset();
	join();
	return true;
}

void forgetCredentials()
{
	if (candidate) {
		cancelCandidate();
	}
	if (!fromStore || !profiles.forget(netSsid.c_str())) {
		return;
	}
	loadPreferred();
	WiFi.disconnect(true);
	connectionRevision.advance();
	retry.reset();
	if (netSsid.isEmpty()) {
		st = Wifi::Off;
		Serial.println("net: network forgotten");
	} else {
		Serial.println("net: network forgotten, joining another profile");
		join();
	}
}

bool scanStart()
{
	if (scanBusy()) {
		return true;
	}
	if (st == Wifi::Joining && !candidate) {
		WiFi.disconnect();
		connectionRevision.advance();
		st = Wifi::Failed;
		rejoinAfterScan = true;
		Serial.println("net: join paused for a scan");
	}
	scanWanted = true;
	scanWantedAt = millis();
	scanGaveUp = false;
	tryStartScan();
	return true;
}

int scanCount()
{
	if (scanWanted) {
		return WIFI_SCAN_RUNNING;
	}
	if (scanGaveUp) {
		return WIFI_SCAN_FAILED;
	}
	return WiFi.scanComplete();
}

String scanSsid(int index)
{
	return WiFi.SSID(index);
}

int32_t scanRssi(int index)
{
	return WiFi.RSSI(index);
}

bool scanOpen(int index)
{
	return WiFi.encryptionType(index) == WIFI_AUTH_OPEN;
}

void scanClear()
{
	WiFi.scanDelete();
}

int8_t rssi()
{
	return st == Wifi::Online ? (int8_t)WiFi.RSSI() : 0;
}

IPAddress ip()
{
	return WiFi.localIP();
}

bool clockSet()
{
	return clockOk;
}

Result getJson(const char *url, JsonDocument &doc, JsonDocument *filter)
{
	Result r;
	const uint32_t t0 = millis();
	if (!ready(r)) {
		r.ms = millis() - t0;
		return r;
	}

	WiFiClientSecure client;
	HTTPClient http;
	if (!prepare(http, client, url, "application/json")) {
		r.status = ERR_URL;
		r.ms = millis() - t0;
		return r;
	}

	const int code = http.GET();
	if (code <= 0) {
		r.status = mapClientError(code);
		r.ms = millis() - t0;
		http.end();
		report(url, r);
		return r;
	}
	if (code != HTTP_CODE_OK) {
		r.status = code;
		r.ms = millis() - t0;
		http.end();
		report(url, r);
		return r;
	}

	CountingStream body(http.getStream());
	DeserializationError err =
	    filter == nullptr ? deserializeJson(doc, body)
	                      : deserializeJson(doc, body, DeserializationOption::Filter(*filter));
	r.bytes = body.count();
	r.status = err ? ERR_PARSE : 200;
	r.ms = millis() - t0;
	if (err) {
		Serial.printf("net: parse failed, %s\n", err.c_str());
	}
	http.end();
	report(url, r);
	return r;
}

Result get(const char *url, std::function<bool(Stream &, int)> sink)
{
	Result r;
	const uint32_t t0 = millis();
	if (!ready(r)) {
		r.ms = millis() - t0;
		return r;
	}

	WiFiClientSecure client;
	HTTPClient http;
	if (!prepare(http, client, url, nullptr)) {
		r.status = ERR_URL;
		r.ms = millis() - t0;
		return r;
	}

	const int code = http.GET();
	if (code <= 0 || code != HTTP_CODE_OK) {
		r.status = code <= 0 ? mapClientError(code) : code;
		r.ms = millis() - t0;
		http.end();
		report(url, r);
		return r;
	}

	CountingStream body(http.getStream());
	const bool done = sink ? sink(body, http.getSize()) : false;
	r.bytes = body.count();
	r.status = done ? 200 : ERR_ABORTED;
	r.ms = millis() - t0;
	http.end();
	report(url, r);
	return r;
}

const char *caBundle()
{
	return CA_ROOTS;
}

const char *statusText(int status)
{
	switch (status) {
		case 200:
			return "ok";
		case ERR_NO_WIFI:
			return "no wifi";
		case ERR_NO_CREDENTIALS:
			return "no network set";
		case ERR_URL:
			return "bad url";
		case ERR_CONNECT:
			return "no connection";
		case ERR_TRANSPORT:
			return "transport failed";
		case ERR_PARSE:
			return "bad json";
		case ERR_ABORTED:
			return "aborted";
		case 304:
			return "unchanged";
		case 404:
			return "not found";
		// A player who hears "wait a minute" will. One who hears "rate
		// limited" presses again and makes it worse.
		case 429:
			return "asked too often, wait a minute";
		case 500:
		case 502:
		case 503:
		case 504:
			return "server down";
		default:
			break;
	}
	static char other[16];
	snprintf(other, sizeof(other), "http %d", status);
	return other;
}

}  // namespace net
