#include "../ASA0002E.h"

#include "AsyncWebServer.h"

inline void handleWebSocketMessage(AsyncWebSocket *server, AsyncWebSocketClient *client, void *arg, uint8_t *data, size_t len)
{
	if (!validWebSocketSession(client->id())) {
		client->close(1008, "Session ended");
		return;
	}
	const auto *info = static_cast<const AwsFrameInfo *>(arg);
	// Commands are short text frames. Never append a terminator to the
	// library-owned payload, or treat a fragment as a complete command.
	char command[64];
	if (!info || !info->final || info->index || info->len != len ||
	    info->opcode != WS_TEXT || !len || len >= sizeof(command) || memchr(data, 0, len)) {
		client->close(1003, "Expected a short text command");
		return;
	}
	memcpy(command, data, len);
	command[len] = 0;
	onWsReceivedCommand(client, command);
}

inline void onWebSocketEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data, size_t len)
{
	switch (type)
	{
		case WS_EVT_CONNECT:
			if (!bindWebSocketSession(client->id(), static_cast<AsyncWebServerRequest *>(arg))) {
				client->close(1008, "Login required");
				return;
			}
			os_printf("WebSocket client #%u connected from IP: %s\n", client->id(), client->remoteIP().toString().c_str());
			client->ping();
			break;

		case WS_EVT_DISCONNECT:
			releaseWebSocketSession(client->id());
			os_printf("WebSocket client #%u disconnected\n", client->id());
			break;

		case WS_EVT_DATA:
			handleWebSocketMessage(server, client, arg, data, len);
			break;

		case WS_EVT_PING:
		case WS_EVT_PONG:
		case WS_EVT_ERROR:
			break;
	}
}

AsyncMiddlewareFunction wsMiddleware([](AsyncWebServerRequest* request, ArMiddlewareNext next) {
	if (ws.count() >= MAX_WS_CLIENTS) {
		// too many clients - answer back immediately and stop processing next middlewares and handler
		request->send(503, "text/plain", "device is busy");
	} else {
		// process next middleware and at the end the handler
		next();
	}
});

void initWebSocket()
{
	ws.onEvent(onWebSocketEvent);
	server->addHandler(&ws).addMiddleware(&wsMiddleware);
}

/*
String processor(const String& var)
{
	if (var == "HELLO_FROM_TEMPLATE")
	{
		return F("Hello world!");
	}

	return String();
}
*/
