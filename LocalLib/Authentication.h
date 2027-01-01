#pragma once

#include "Sessions.h"

class LoginHandler : public AsyncWebHandler {
public:
	bool canHandle(AsyncWebServerRequest *request) const override {
		return request->isHTTP() && request->method() == HTTP_POST &&
		       (request->url() == "/login" || request->url() == "/pass");
	}

	void handleRequest(AsyncWebServerRequest *request) override;
	bool isRequestHandlerTrivial() const override final { return false; }
};

class AuthenticationMiddleware : public AsyncMiddleware {
public:
	void run(AsyncWebServerRequest *request, ArMiddlewareNext next) override;
};

class AuthorizationMiddleware : public AsyncMiddleware {
public:
	void run(AsyncWebServerRequest *request, ArMiddlewareNext next) override;
};

void initAuthentication();
bool allowsFirmwareTransfer(AsyncWebServerRequest* request);
void closeSessionClients(uint32_t lease);
void closeTelnetSession(uint32_t lease);
bool authorizeTelnetSession(uint32_t lease, bool refresh);
bool bindWebSocketSession(uint32_t id, AsyncWebServerRequest *request);
bool validWebSocketSession(uint32_t id);
void releaseWebSocketSession(uint32_t id);
