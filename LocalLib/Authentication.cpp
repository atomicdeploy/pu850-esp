#include "Authentication.h"
#include "AccessHeaders.h"

SessionStore sessions(closeSessionClients);

namespace {
LoginHandler loginHandler;
AuthenticationMiddleware authMiddleware;
AuthorizationMiddleware authzMiddleware;
LoginThrottle loginThrottle;

struct SocketBinding {
	uint32_t id;
	uint32_t lease;
};
SocketBinding socketBindings[MAX_WS_CLIENTS]{};

enum class Permission { Public, Session, Execute, Manage };

Permission requiredPermission(AsyncWebServerRequest *request) {
	const String &path = request->url();
	const bool read = request->method() == HTTP_GET;
	if (loginHandler.canHandle(request) ||
	    (read && (path == "/" || path == "/console" || path == "/info" || path == "/pu" ||
	              path == "/lang" || path == "/" FW_UPNP_SCHEMA_PATH)) ||
	    // The upload callback runs before server middleware. Transfer routes
	    // validate the same manager session themselves on every chunk.
	    path == "/update" || path == "/update/info" || path == "/firmware/download")
		return Permission::Public;

	if (path == "/auth" || path == "/logout" || path == "/username" ||
	    path == "/ws" || path == "/power" || path == "/weight/get" ||
	    path == "/datetime/get" || path == "/datetime/active" || path == "/ntp/get" ||
	    path == "/wifi/signal" || path == "/wifi/country" || path == "/wifi/status" ||
	    path == "/page_id" || path == "/is_exec" || path == "/file/cancel" ||
	    (path == "/weight/display" && read && !request->hasArg("value")))
		return Permission::Session;

	if (path == "/action/tare" || path == "/weight/display" || path == "/receipt" ||
	    path == "/report" || path == "/beep" || path == "/message/send" ||
	    path == "/file/download" || path == "/page_goto")
		return Permission::Execute;

	// Administrative routes and newly introduced handlers fail closed.
	return Permission::Manage;
}

void authError(AsyncWebServerRequest *request, int status, const char *reason) {
	auto *response = request->beginResponse(status, "text/plain", reason);
	if (status == 401 && (!loginHandler.canHandle(request) || request->hasHeader("Authorization"))) {
		response->addHeader("WWW-Authenticate", loginHandler.canHandle(request) ?
			"Basic realm=\"PU850 login\"" : "Bearer realm=\"PU850\"");
	}
	if (status == 429) response->addHeader("Retry-After", "60");
	request->send(response);
}

bool validField(const char *text, size_t length) {
	if (length > FCSTS_) return false;
	for (size_t i = 0; i < length; ++i) {
		const uint8_t c = static_cast<uint8_t>(text[i]);
		if (c < 32 || c == 127) return false; // includes UART delimiters and NUL
	}
	return true;
}

struct Credentials {
	char username[FCSTS_ + 1]{};
	char password[FCSTS_ + 1]{};

	bool basic(const String &header) {
		// At most two PU strings plus the separating colon.
		constexpr size_t maxEncoded = 4 * ((2 * FCSTS_ + 3) / 3);
		if (!header.startsWith("Basic ") || header.length() <= 6 ||
		    header.length() > 6 + maxEncoded || (header.length() - 6) % 4) return false;
		const char *encoded = header.c_str() + 6;
		const size_t length = header.length() - 6;
		size_t padding = 0;
		for (size_t i = 0; i < length; ++i) {
			const char c = encoded[i];
			if (c == '=') {
				if (++padding > 2) return false;
			} else if (padding || !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			                        (c >= '0' && c <= '9') || c == '+' || c == '/')) return false;
		}
		char decoded[maxEncoded + 1]{};
		base64_decodestate state;
		base64_init_decodestate(&state);
		const int count = base64_decode_block(encoded, length, decoded, &state);
		if (count <= 0 || static_cast<size_t>(count) != length / 4 * 3 - padding) return false;
		const char *separator = static_cast<const char *>(memchr(decoded, ':', count));
		if (!separator) return false;
		const size_t userLength = separator - decoded;
		const size_t passLength = count - userLength - 1;
		if (!passLength || !validField(decoded, userLength) ||
		    !validField(separator + 1, passLength)) return false;
		memcpy(username, decoded, userLength);
		memcpy(password, separator + 1, passLength);
		return true;
	}

	bool parse(AsyncWebServerRequest *request) {
		if (request->hasHeader("Authorization")) {
			return request->params() == 0 && request->contentLength() == 0 &&
			       basic(request->header("Authorization"));
		}
		if (request->contentType() != "application/x-www-form-urlencoded" ||
		    request->contentLength() > 128 || request->params() > 2) return false;
		bool seenUser = false;
		for (size_t i = 0; i < request->params(); ++i) {
			const auto *param = request->getParam(i);
			if (!param || !param->isPost() || param->isFile()) return false;
			const String &value = param->value();
			if (!validField(value.c_str(), value.length())) return false;
			if (param->name() == "username" && !seenUser) {
				seenUser = true;
				memcpy(username, value.c_str(), value.length());
			} else if (param->name() == (request->url() == "/pass" ? "pass" : "password") &&
			           !password[0] && value.length()) {
				memcpy(password, value.c_str(), value.length());
			} else return false;
		}
		return password[0] != 0;
	}
};

// Use the first valid transport. A stale browser cookie or expired token
// must not discard an independently valid credential on the same request.
int resolveSession(AsyncWebServerRequest *request) {
	auto lookup=[&](const String& value){
		char bytes[TOKEN_LENGTH / 2];
		if(value.length()!=TOKEN_LENGTH || !parseHexString(value,bytes))return -1;
		return int(sessions.validateSession(bytes,request->client()->remoteIP(),millis()));
	};
	const String& auth=request->header("Authorization");
	if(auth.startsWith("Bearer ")){
		const int match=lookup(auth.substring(7));
		if(match>=0)return match;
	}
	for(const char* alias:{"X-Session-Key","X-Access-Key","X-Auth-Token"}){
		if(!request->hasHeader(alias))continue;
		const int match=lookup(request->header(alias));
		if(match>=0)return match;
	}
	const String& cookies=request->header("Cookie");
	for(const char* name:{"BoardSession=","TOKEN="}){
		const size_t n=strlen(name);
		size_t start=0;
		while(start<cookies.length()){
			const int sep=cookies.indexOf(';',start);
			const size_t end=sep<0?cookies.length():size_t(sep);
			while(start<end && (cookies[start]==' ' || cookies[start]=='\t'))++start;
			if(end-start==n+TOKEN_LENGTH && cookies.startsWith(name,start)){
				const int match=lookup(cookies.substring(start+n,end));
				if(match>=0)return match;
			}
			start=end+1;
		}
	}
	return -1;
}

bool refreshOperator() {
	return eMasterStatus == Ready_ && ReadEPfromPU_Str(ESP_Suffix_UserName) &&
	       ReadEPfromPU_Num(ESP_Suffix_AccessLevel) &&
	       ReadEPfromPU_Num(ESP_Suffix_IsExecutable) && eMasterStatus == Ready_;
}

String sessionJson(const String &token = String()) {
	String body = "{\"accessLevel\":";
	body += String(E_AccessLevel);
	body += ",\"executable\":";
	body += IsExecutable ? "true" : "false";
	if (token.length()) body += String(",\"token\":\"") + token + "\"";
	return body + "}";
}

void sendSession(AsyncWebServerRequest *request) {
	request->send(200, "application/json", sessionJson());
}

void logout(AsyncWebServerRequest *request) {
	sessions.destroySession(request->getAttribute("session_id", -1L));
	auto *response = request->beginResponse(204);
	response->addHeader("Set-Cookie", "BoardSession=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
	request->send(response);
}
} // namespace

void LoginHandler::handleRequest(AsyncWebServerRequest *request) {
	Credentials credentials;
	if (!credentials.parse(request)) return authError(request, 400, "Invalid login format");
	if (eMasterStatus != Ready_ || !sessions.limit()) return authError(request, 503, "PU unavailable");
	if (!loginThrottle.allow(millis())) return authError(request, 429, "Retry later");

	const uint16_t result = CheckAccessPass_PU(credentials.password);
	if (result == result_Unauthorised || result == result_Not_Found || result == result_Reject)
		return authError(request, 401, "Invalid credentials");
	if (result != result_Success) return authError(request, 503, "PU verification unavailable");
	if (!refreshOperator()) {
		// The PU may have switched users before the readback failed.
		SessionCommand(2, 0xff);
		return authError(request, 503, "PU verification unavailable");
	}
	if (!hasAccess(E_AccessLevel) || !*E_UserName || !strcmp(E_UserName, "--"))
		return authError(request, 403, "No access");
	if (credentials.username[0] && strcmp(credentials.username, E_UserName))
		return authError(request, 401, "Invalid credentials");

	char bytes[TOKEN_LENGTH / 2];
	ESP.random(reinterpret_cast<uint8_t *>(bytes), sizeof(bytes));
	const String token = convertToHexString(bytes, sizeof(bytes));
	if (token.length() != TOKEN_LENGTH ||
	    sessions.addSession(bytes, request->client()->remoteIP(), E_UserName,
	                        E_AccessLevel, millis()) < 0)
		return authError(request, 503, "Cannot create session");
	loginThrottle.success();
	const bool cookieOnly = request->header("X-PU-Session") == "cookie";
	auto *response = request->beginResponse(200, "application/json", cookieOnly ? sessionJson() : sessionJson(token));
	response->addHeader("Set-Cookie", String("BoardSession=") + token + "; Path=/; HttpOnly; SameSite=Strict");
	request->send(response);
}

void AuthenticationMiddleware::run(AsyncWebServerRequest *request, ArMiddlewareNext next) {
	if (request->url() == "/console" && request->method() == HTTP_GET) return next();
	if (!trustedOrigin(request)) return authError(request, 403, "Origin or headers rejected");
	if (requiredPermission(request) == Permission::Public) return next();
	if (request->hasArg("token")) return authError(request, 400, "Use a bearer header or session cookie");
	const int id = resolveSession(request);
	if (id < 0) return authError(request, 401, "Login required");
	request->setAttribute("session_id", static_cast<long>(id));
	request->setAttribute("session_lease", static_cast<long>(sessions[id].lease));
	next();
}

void AuthorizationMiddleware::run(AsyncWebServerRequest *request, ArMiddlewareNext next) {
	const Permission permission = requiredPermission(request);
	if (permission == Permission::Public) return next();

	// Logout works even while the PU is offline. A file cancellation must
	// also work during a bulk transfer that holds the serial channel.
	const bool execute = permission == Permission::Execute || permission == Permission::Manage;
	if ((execute || request->url() == "/auth" || request->url() == "/username") &&
	    !refreshOperator()) return authError(request, 503, "PU unavailable");

	const auto lease = static_cast<uint32_t>(request->getAttribute("session_lease", 0L));
	const PuSession *session = sessions.find(lease, millis());
	if (!session) return authError(request, 401, "Login required");
	if ((execute && !IsExecutable) || (permission == Permission::Manage && !isManager(session->accessLevel)))
		return authError(request, 403, "Forbidden");
	next();
}

void initAuthentication() {
	server->addHandler(&loginHandler);
	server->on(AsyncURIMatcher::exact("/auth"), HTTP_GET, sendSession);
	server->on(AsyncURIMatcher::exact("/logout"), HTTP_POST, logout);
	server->addMiddlewares({&authMiddleware, &authzMiddleware});
}

// Upload callbacks precede the normal middleware. Bind the first validated
// manager lease to the request, then check session validity on each chunk.
bool allowsFirmwareTransfer(AsyncWebServerRequest* request) {
	if (!request || !request->client() || !trustedOrigin(request)) return false;
	if(request->method()==HTTP_GET && request->url()=="/update/info")return true;
	const auto prior=static_cast<uint32_t>(request->getAttribute("transfer_lease",0L));
	const int id=resolveSession(request);
	if(id<0)return false;
	const uint32_t lease=sessions[id].lease;
	if(!lease || (prior && prior!=lease) || (!prior && !refreshOperator()))return false;
	const auto* session=sessions.find(lease,millis());
	if(!session || !isManager(session->accessLevel) || !IsExecutable)return false;
	if(!prior)request->setAttribute("transfer_lease",static_cast<long>(lease));
	return true;
}

bool authorizeTelnetSession(uint32_t lease, bool refresh) {
	if (refresh && !refreshOperator()) return false;
	const auto *session = sessions.find(lease, millis());
	return session && isManager(session->accessLevel) && IsExecutable;
}

bool bindWebSocketSession(uint32_t id, AsyncWebServerRequest *request) {
	if (!request || !id) return false;
	const auto lease = static_cast<uint32_t>(request->getAttribute("session_lease", 0L));
	if (!sessions.find(lease, millis())) return false;
	for (auto &binding : socketBindings) {
		if (!binding.id) {
			binding = {id, lease};
			return true;
		}
	}
	return false;
}

bool validWebSocketSession(uint32_t id) {
	for (const auto &binding : socketBindings) {
		if (binding.id == id) return sessions.find(binding.lease, millis()) != nullptr;
	}
	return false;
}

void releaseWebSocketSession(uint32_t id) {
	for (auto &binding : socketBindings)
		if (binding.id == id) binding = {};
}

void closeSessionClients(uint32_t lease) {
	for (auto &binding : socketBindings) {
		if (binding.lease == lease) {
			const uint32_t id = binding.id;
			binding = {};
			ws.close(id, 1008, "Session ended");
		}
	}
	closeTelnetSession(lease);
}
