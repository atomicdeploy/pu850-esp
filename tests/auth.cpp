#include "support/AuthFixture.h"
#include "../LocalLib/ReportRange.h"

using Request = AsyncWebServerRequest;

static Request authorized(const String &path, const String &token, int verb = HTTP_GET) {
	Request r(path, verb);
	r.headers.push_back({"Authorization", "Bearer " + token});
	return r;
}

static String login(bool basic = false) {
	Request r("/login", HTTP_POST);
	if (basic) r.headers.push_back({"Authorization", "Basic dGVzdDpzYW1wbGU="});
	else r.fields.push_back({"password", "sample"});
	assert(server->dispatch(r) == 200);
	const auto cookie = r.response.headers.at("Set-Cookie");
	const String token = cookie.substr(13, TOKEN_LENGTH);
	assert(token.size() == TOKEN_LENGTH && token.find_first_not_of("0123456789abcdef") == String::npos);
	assert(cookie == "BoardSession=" + token + "; Path=/; HttpOnly; SameSite=Strict");
	assert(r.response.body.find("\"token\":\"" + token + "\"") != String::npos);
	assert(r.response.body.find("sample") == String::npos);
	assert(r.attributes.empty());
	return token;
}

static void testLogin() {
	assert(CheckAccessPass_PU("123456789012345") == result_Unauthorised);
	assert(serial.size() == 4 + FCSTS_ && serial[FCSTS_ + 2] == '5');
	assert(CheckAccessPass_PU("1234567890123456") == result_Fail);
	answer = result_Processing;
	assert(CheckAccessPass_PU("sample") == result_Processing);
	answer = result_Success;
	const unsigned before = checks;
	for (const String &value : std::vector<String>{"", "0123456789abcdef", "a\r", "a\004", String("a\0b", 3)}) {
		Request r("/login", HTTP_POST);
		r.fields.push_back({"password", value});
		assert(server->dispatch(r) == 400);
	}
	for (const char *invalid : {"Basic %%%%", "Basic dGVzdA==", "Basic Zg==Zg==", "Bearer x"}) {
		Request r("/login", HTTP_POST);
		r.headers.push_back({"Authorization", invalid});
		assert(server->dispatch(r) == 400);
	}
	Request query("/login", HTTP_POST);
	query.fields.push_back({"password", "sample", false});
	assert(server->dispatch(query) == 400);
	Request duplicate("/login", HTTP_POST);
	duplicate.fields = {{"password", "sample"}, {"password", "sample"}};
	assert(server->dispatch(duplicate) == 400);
	Request origin("/login", HTTP_POST);
	origin.headers.push_back({"Origin", "http://other.local"});
	origin.fields.push_back({"password", "sample"});
	assert(server->dispatch(origin) == 403);
	assert(checks == before);
	for (int i = 0; i < 6; ++i) {
		Request attempt("/login", HTTP_POST);
		attempt.address += i;
		attempt.fields.push_back({"password", "bad"});
		assert(server->dispatch(attempt) == (i == 5 ? 429 : 401));
		assert(!attempt.response.headers.count("Set-Cookie"));
	}
	assert(checks == before + 5);
	nowMs += 60000;
	Request alias("/pass", HTTP_POST);
	alias.fields.push_back({"pass", "sample"});
	assert(server->dispatch(alias) == 200);
	Request browser("/login", HTTP_POST);
	browser.headers = {{"X-PU-Session", "cookie"}, {"Origin", "http://test.local"}};
	browser.fields.push_back({"password", "sample"});
	assert(server->dispatch(browser) == 200);
	assert(browser.response.body.find("token") == String::npos && browser.response.headers.count("Set-Cookie"));
	Request wrongName("/login", HTTP_POST);
	wrongName.fields = {{"username", "other"}, {"password", "sample"}};
	assert(server->dispatch(wrongName) == 401);
	answer = 0x100;
	Request badStatus("/login", HTTP_POST);
	badStatus.fields = {{"password", "sample"}};
	assert(server->dispatch(badStatus) == 503);
	answer = result_Success;
	E_AccessLevel = NotAccessLevel_;
	Request denied("/login", HTTP_POST);
	denied.fields = {{"password", "sample"}};
	assert(server->dispatch(denied) == 403);
	E_AccessLevel = OperatorLevel_;
	readOK = false;
	Request offline("/login", HTTP_POST);
	offline.fields = {{"password", "sample"}};
	assert(server->dispatch(offline) == 503);
	readOK = true;
}

static void testRoutes() {
	for (const char *path : {"/", "/info", "/lang", "/pu", "/description.xml"}) {
		Request r(path);
		assert(server->dispatch(r) == 200);
	}
	for (const char *path : {"/username", "/ws", "/auth", "/weight/get", "/beep", "/config/st",
	                         "/power", "/file/download", "/file/cancel", "/pu_reset", "/debug/info"}) {
		Request r(path);
		assert(server->dispatch(r) == 401);
	}

	const String token = login(true);
	auto info = authorized("/auth", token);
	assert(server->dispatch(info) == 200);
	assert(info.response.body == "{\"accessLevel\":20,\"executable\":true}");
	assert(info.getAttribute("session_id", -1L) == 0);
	assert(!authorizeTelnetSession(sessions[0].lease, true));

	Request cookie("/auth");
	cookie.headers = {{"Origin", "http://test.local"}, {"Cookie", "a=0; TOKEN=" + token + "; b=1"}};
	assert(server->dispatch(cookie) == 200);
	for (const String &bad : std::vector<String>{"XTOKEN=" + token, "TOKEN=" + token + "f",
	                                        "BoardSession=" + token + "f"}) {
		Request r("/auth");
		r.headers.push_back({"Cookie", bad});
		assert(server->dispatch(r) == 401);
	}
	auto invalid = authorized("/beep", String(32, 'z'));
	invalid.headers.push_back({"Cookie", "TOKEN=" + token});
	assert(server->dispatch(invalid) == 200);
    for(const char* name:{"X-Session-Key","X-Access-Key","X-Auth-Token"}){
        Request client("/auth");client.headers.push_back({name,token});
        assert(server->dispatch(client)==200);
    }
	auto query = authorized("/auth", token);
	query.fields.push_back({"token", token, false});
	assert(server->dispatch(query) == 400);
	auto moved = authorized("/power", token);
	++moved.address;
	assert(server->dispatch(moved) == 401);

	IsExecutable = false;
	auto power = authorized("/power", token);
	assert(server->dispatch(power) == 200);
	auto hidden = authorized("/weight/display", token);
	hidden.fields.push_back({"value", "show", false});
	assert(server->dispatch(hidden) == 403);
	for (const char *path : {"/action/tare", "/beep", "/file/download", "/report", "/receipt", "/weight/display"}) {
		auto r = authorized(path, token, HTTP_POST);
		assert(server->dispatch(r) == 403);
	}
	IsExecutable = true;
	auto tare = authorized("/action/tare", token, HTTP_POST);
	assert(server->dispatch(tare) == 200);
	for (const char *path : {"/pu_reset", "/lang", "/config/ap", "/debug/data", "/other"}) {
		auto r = authorized(path, token, HTTP_POST);
		assert(server->dispatch(r) == 403);
	}
	readOK = false;
	auto busy = authorized("/beep", token);
	assert(server->dispatch(busy) == 503);
	readOK = true;

	auto socket = authorized("/ws", token);
	assert(server->dispatch(socket) == 200 && bindWebSocketSession(11, &socket));
	assert(validWebSocketSession(11));
	E_AccessLevel = AdministerLevel_;
	auto stale = authorized("/pu_reset", token);
	assert(server->dispatch(stale) == 401);
	assert(!validWebSocketSession(11) && ws.closed.back() == 11);
	const auto admin = login();
	auto management = authorized("/pu_reset", admin, HTTP_POST);
	assert(server->dispatch(management) == 200);
	assert(authorizeTelnetSession(sessions[0].lease, true));
	IsExecutable = false;
	assert(!authorizeTelnetSession(sessions[0].lease, true));
	IsExecutable = true;
	assert(!bindWebSocketSession(12, &socket)); // handshake completed after slot reuse
	eMasterStatus = Busy_;
	auto logoutRequest = authorized("/logout", admin, HTTP_POST);
	assert(server->dispatch(logoutRequest) == 204);
	assert(logoutRequest.response.headers.at("Set-Cookie").find("Max-Age=0") != String::npos);
	auto loggedOut = authorized("/ws", admin);
	assert(server->dispatch(loggedOut) == 401);
	eMasterStatus = Ready_;
}

static void testTransfer() {
    Request metadata("/update/info");
    Request upload("/update",HTTP_POST);
    assert(allowsFirmwareTransfer(&metadata));
    assert(!allowsFirmwareTransfer(&upload));
    assert(sessions.setLimit(3));
    E_AccessLevel=OperatorLevel_;
    const auto reader=login();
    auto denied=authorized("/firmware/download",reader);
    assert(!allowsFirmwareTransfer(&denied));
    E_AccessLevel=AdministerLevel_;
    const auto manager=login();
    upload.headers.push_back({"Cookie","BoardSession="+manager});
    assert(allowsFirmwareTransfer(&upload));
    auto download=authorized("/firmware/download",manager);
    assert(allowsFirmwareTransfer(&download));
    IsExecutable=false;assert(!allowsFirmwareTransfer(&upload));IsExecutable=true;
    download.headers.push_back({"Origin","http://other.local"});
    assert(!allowsFirmwareTransfer(&download));
    auto logoutRequest=authorized("/logout",manager,HTTP_POST);
    assert(server->dispatch(logoutRequest)==204);
    assert(!allowsFirmwareTransfer(&upload));
}

static void testSessions() {
	assert(!hasAccess(UnknownLevel_) && !hasAccess(NotAccessLevel_) && !hasAccess(255));
	assert(hasAccess(1) && hasAccess(DesignerLevel_) && !isManager(RemoteUserLevel_));
	assert(isManager(RemoteManagerLevel_) && isManager(AdministerLevel_) && isManager(DesignerLevel_));
	assert(sessions.setLimit(2) && !sessions.setLimit(-1) && !sessions.setLimit(MAX_SESSIONS + 1));
	char a[16]{1}, b[16]{2}, c[16]{3};
	const uint32_t start = UINT32_MAX - 1000;
	assert(sessions.addSession(a, 7, "test", 20, start) == 0);
	assert(sessions.addSession(b, 7, "test", 20, start) == 1);
	assert(sessions.addSession(c, 7, "test", 20, start) == -1);
	SessionCommand(1, 0xff);
	SessionCommand(2, 99);
	assert(sessions.validateSession(a, 7, start + 3000) == 0);
	sessions.expire(start + SESSION_IDLE_MS);
	assert(sessions[0].lease && !sessions[1].lease);
	assert(sessions.addSession(c, 7, "test", 20, start + SESSION_IDLE_MS) == 1);
	SessionCommand(2, 0);
	assert(!sessions[0].lease && sessions[1].lease);
	assert(sessions.setLimit(1) && !sessions[1].lease);
	assert(sessions.addSession(c, 7, "test", 20, start) == 0);
	for (uint32_t t = 0; t < SESSION_LIFETIME_MS; t += SESSION_IDLE_MS / 2)
		assert(sessions.validateSession(c, 7, start + t) == 0);
	assert(sessions.validateSession(c, 7, start + SESSION_LIFETIME_MS) == -1);
	assert(sessions.addSession(a, 7, "test", 20, start) == 0);
	sessions.reconcile("new", 20);
	assert(!sessions[0].lease);
	assert(sessions.addSession(c, 7, "test", 20, start) == 0);
	SessionCommand(2, 0xff);
	assert(!sessions[0].lease && sessions.setLimit(0));
	assert(sessions.addSession(a, 7, "test", 20, start) < 0);
}

static void testReports() {
	Request request("/report", HTTP_POST);
	ReportRange range;
	request.fields = {{"toDay", "30"}, {"fromMonth", "1"}, {"fromYear", "1380"},
	                  {"toMonth", "12"}, {"toYear", "1507"}, {"fromDay", "1"}};
	assert(range.read(&request));
	assert(range.from == 33 && range.to == ((127 << 9) | (12 << 5) | 30));

	auto original = request.fields;
	for (const char *invalid : {"1379", "1508", "000", "-1", "1400x", "4294967296", ""}) {
		request.fields[2].data = invalid;
		assert(!range.read(&request));
	}
	request.fields = original;
	request.fields[0].data = "31";
	assert(!range.read(&request));
	request.fields = original;
	request.fields[3].data = "13";
	assert(!range.read(&request));
	request.fields = original;
	request.fields[2].key = "toYear";
	assert(!range.read(&request));
	request.fields = original;
	request.fields.push_back({"parm", "2162721"});
	assert(!range.read(&request));
	request.fields = {{"parm", std::to_string((0xff9eu << 16) | 33), false}};
	assert(range.read(&request) && range.from == 33 && range.to == 0xff9e);
	request.fields = {{"parm", std::to_string((33u << 16) | 34)}};
	assert(!range.read(&request));
	request.fields = {{"parm", std::to_string((33u << 16) | 33)}};
	assert(range.read(&request) && range.from == range.to);
	request.fields = {{"parm", "0"}};
	assert(!range.read(&request));
}

int main() {
	testReports();
	initAuthentication();
	testLogin();
	testRoutes();
	testSessions();
	testTransfer();
	std::puts("PASS PU850 login, authorization, report dates, socket revocation and session lifecycle");
}
