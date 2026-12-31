#pragma once

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>
#include <libb64/cdecode.h>
#include "../../Temp/ChartIndex.h"
#include "../../Temp/ESP_Master_Common.h"
#include "../../Temp/CommonDefine.h"

using C8 = char;
using U16 = uint16_t;
constexpr int MAX_WS_CLIENTS = 10;
constexpr int HTTP_GET = 1, HTTP_POST = 2;
constexpr int HEX = 16;
constexpr char Null_ = 0;
#define FW_UPNP_SCHEMA_PATH "description.xml"
#define is_between(x, lo, hi) ((x) >= (lo) && (x) <= (hi))

struct String : std::string {
	using std::string::string;
	String(const std::string &text) : std::string(text) {}
	explicit String(uint8_t value) : std::string(std::to_string(value)) {}
	String(uint8_t value, int base) {
		assert(base == HEX);
		char text[3]{};
		std::snprintf(text, sizeof(text), "%x", static_cast<unsigned>(value));
		assign(text);
	}
	bool equalsIgnoreCase(const String &other) const {
		if (size() != other.size()) return false;
		for (size_t i = 0; i < size(); ++i)
			if (tolower(at(i)) != tolower(other[i])) return false;
		return true;
	}
	bool isEmpty() const { return empty(); }
	bool startsWith(const char *prefix, size_t start = 0) const {
		return compare(start, strlen(prefix), prefix) == 0;
	}
	String substring(size_t start, size_t end = npos) const { return substr(start, end - start); }
	int indexOf(char c, size_t start) const {
		const auto pos = find(c, start);
		return pos == npos ? -1 : static_cast<int>(pos);
	}
};

#include "../../LocalLib/Sessions.cpp"
#include "../../LocalLib/Token.h"

struct Parameter {
	String key, data;
	bool post = true;
	const String &name() const { return key; }
	const String &value() const { return data; }
	bool isPost() const { return post; }
	bool isFile() const { return false; }
};

struct Response {
	int status = 0;
	String body;
	std::map<String, String> headers;
	void addHeader(const String &key, const String &value) { headers[key] = value; }
};

struct AsyncWebServerRequest {
	String path;
	int verb;
	uint32_t address = 7;
	std::vector<Parameter> headers, fields;
	std::map<String, long> attributes;
	Response response;
	bool sent = false;
	AsyncWebServerRequest(const String &path, int verb = HTTP_GET) : path(path), verb(verb) {}
	bool isHTTP() const { return path != "/ws"; }
	int method() const { return verb; }
	const String &url() const { return path; }
	String host() const { return "test.local"; }
	String contentType() const { return "application/x-www-form-urlencoded"; }
	size_t contentLength() const { return fields.empty() ? 0 : 25; }
	const auto &getHeaders() const { return headers; }
	bool hasHeader(const char *key) const {
		for (const auto &h : headers) if (h.name().equalsIgnoreCase(key)) return true;
		return false;
	}
	const String &header(const char *key) const {
		for (const auto &h : headers) if (h.name().equalsIgnoreCase(key)) return h.value();
		static const String empty;
		return empty;
	}
	size_t params() const { return fields.size(); }
	const Parameter *getParam(size_t i) const { return &fields.at(i); }
	bool hasArg(const char *key) const {
		for (const auto &p : fields) if (p.name() == key) return true;
		return false;
	}
	auto *client() { return this; }
	uint32_t remoteIP() const { return address; }
	void setAttribute(const char *key, long value) { attributes[key] = value; }
	long getAttribute(const char *key, long fallback) const {
		auto it = attributes.find(key);
		return it == attributes.end() ? fallback : it->second;
	}
	Response *beginResponse(int status, const String & = "", const String &body = "") {
		response = {status, body, {}};
		return &response;
	}
	void send(Response *reply) { assert(!sent && reply == &response); sent = true; }
	void send(int status, const String &type = "", const String &body = "") {
		send(beginResponse(status, type, body));
	}
};

using ArMiddlewareNext = std::function<void()>;
struct AsyncMiddleware {
	virtual void run(AsyncWebServerRequest *, ArMiddlewareNext) = 0;
};
struct AsyncWebHandler {
	virtual bool canHandle(AsyncWebServerRequest *) const = 0;
	virtual void handleRequest(AsyncWebServerRequest *) = 0;
	virtual bool isRequestHandlerTrivial() const = 0;
};
struct AsyncURIMatcher {
	static String exact(const char *path) { return path; }
};

struct FakeServer {
	AsyncWebHandler *login = nullptr;
	std::vector<AsyncMiddleware *> middleware;
	std::map<std::pair<String, int>, void (*)(AsyncWebServerRequest *)> routes;
	void addHandler(AsyncWebHandler *handler) { login = handler; }
	void on(const String &path, int verb, void (*handler)(AsyncWebServerRequest *)) {
		routes[{path, verb}] = handler;
	}
	void addMiddlewares(std::initializer_list<AsyncMiddleware *> chain) { middleware = chain; }
	int dispatch(AsyncWebServerRequest &r) {
		assert(middleware.size() == 2 && !r.sent);
		middleware[0]->run(&r, [&]() {
			middleware[1]->run(&r, [&]() {
				if (login->canHandle(&r)) return login->handleRequest(&r);
				const auto it = routes.find({r.path, r.verb});
				if (it != routes.end()) return it->second(&r);
				r.send(200); // a protected PU handler was reached
			});
		});
		assert(r.sent);
		return r.response.status;
	}
} fakeServer;
auto *server = &fakeServer;

uint32_t nowMs = 0;
uint32_t millis() { return nowMs; }
struct {
	uint8_t seed = 0x80;
	void random(uint8_t *bytes, size_t size) {
		for (size_t i = 0; i < size; ++i) bytes[i] = ++seed;
	}
} ESP;

struct {
	std::vector<uint32_t> closed;
	void close(uint32_t id, int code, const char *) {
		assert(code == 1008);
		closed.push_back(id);
	}
} ws;
void closeTelnetSession(uint32_t) {}

unsigned checks = 0;
uint16_t answer = result_Success;
bool IsExecutable = true, readOK = true;
uint8_t E_AccessLevel = OperatorLevel_, eMasterStatus = Ready_;
char E_UserName[FCSTS_ + 1] = "test";
using U32 = uint32_t;
constexpr U32 validTimeOut_ = 1000;
std::vector<uint8_t> serial;
uint16_t eResponseCode, eResponsePrefix, eResponseSuffix;
bool WaitForSerialProcessing() { serial.clear(); return true; }
void Serial_Write(char value) { serial.push_back(static_cast<uint8_t>(value)); }
void SerialPortReceiveProcess() {
	assert(eResponsePrefix == ESP_Prefix_GetStr && eResponseSuffix == ESP_Suffix_AccessPass);
	assert(serial.size() >= 6 && serial.at(0) == SOH && serial.at(1) == ESP_Prefix_GetStr);
	assert(serial.at(2) == ESP_Suffix_AccessPass && serial.back() == EOT);
	if (eResponseCode == result_Undefined) {
		++checks;
		eResponseCode = result_Processing;
		return;
	}
	const std::vector<uint8_t> valid{SOH, ESP_Prefix_GetStr, ESP_Suffix_AccessPass,
	                                 's', 'a', 'm', 'p', 'l', 'e', 0, EOT};
	eResponseCode = serial == valid ? answer : result_Unauthorised;
	if (eResponseCode == result_Processing) nowMs += validTimeOut_;
}
#include "../../LocalLib/AccessPass.h"

bool ReadEPfromPU_Str(uint8_t endpoint) {
	assert(endpoint == ESP_Suffix_UserName);
	if (readOK) sessions.reconcile(E_UserName, E_AccessLevel);
	return readOK;
}
bool ReadEPfromPU_Num(uint8_t endpoint) {
	assert(endpoint == ESP_Suffix_AccessLevel || endpoint == ESP_Suffix_IsExecutable);
	return readOK;
}

#include "../../LocalLib/Authentication.cpp"
