#include "../ASA0002E.h"
#include "AsyncWebServer.h"

namespace {

constexpr size_t WS_COMMAND_LIMIT = 64;
constexpr size_t WS_INPUT_SLOT_COUNT = 8;

struct WebSocketInputState {
	bool used = false;
	bool rejected = false;
	uint32_t clientId = 0;
	String text;
};

WebSocketInputState inputStates[WS_INPUT_SLOT_COUNT];

WebSocketInputState *findInputState(uint32_t clientId, bool create) {
	WebSocketInputState *available = nullptr;

	for (WebSocketInputState &state : inputStates) {
		if (state.used && state.clientId == clientId) return &state;
		if (!state.used && available == nullptr) available = &state;
	}

	if (!create || available == nullptr) return nullptr;

	available->used = true;
	available->rejected = false;
	available->clientId = clientId;
	available->text = "";
	available->text.reserve(WS_COMMAND_LIMIT);
	return available;
}

void releaseInputState(uint32_t clientId) {
	WebSocketInputState *state = findInputState(clientId, false);
	if (state == nullptr) return;

	state->used = false;
	state->rejected = false;
	state->clientId = 0;
	state->text = "";
}

void handleWebSocketMessage(
	AsyncWebSocketClient *client,
	const AwsFrameInfo *info,
	const uint8_t *data,
	size_t length
) {
	if (client == nullptr || info == nullptr || data == nullptr) return;

	if (info->message_opcode != WS_TEXT) {
		client->text("error:text-commands-only");
		return;
	}

	WebSocketInputState *state = findInputState(client->id(), true);
	if (state == nullptr) {
		client->text("error:input-capacity");
		return;
	}

	if (info->num == 0 && info->index == 0) {
		state->text = "";
		state->rejected = false;
	}

	if (!state->rejected) {
		if (state->text.length() + length > WS_COMMAND_LIMIT) {
			state->rejected = true;
			state->text = "";
		} else {
			for (size_t index = 0; index < length; ++index) {
				state->text += static_cast<char>(data[index]);
			}
		}
	}

	const bool frameComplete = info->index + length == info->len;
	if (!info->final || !frameComplete) return;

	if (state->rejected) {
		client->text("error:command-too-long");
	} else {
		onWsReceivedCommand(
			client,
			reinterpret_cast<const uint8_t *>(state->text.c_str()),
			state->text.length()
		);
	}

	state->text = "";
	state->rejected = false;
}

void onEvent(
	AsyncWebSocket *server,
	AsyncWebSocketClient *client,
	AwsEventType type,
	void *arg,
	uint8_t *data,
	size_t length
) {
	switch (type) {
		case WS_EVT_CONNECT:
			findInputState(client->id(), true);
			client->text("server:" FW_WEBSOCKET_SERVER_ID "_OK");
			client->text(relayState == HIGH ? "ON" : "OFF");
			client->ping();
			break;

		case WS_EVT_DISCONNECT:
			releaseInputState(client->id());
			break;

		case WS_EVT_DATA:
			handleWebSocketMessage(
				client,
				static_cast<const AwsFrameInfo *>(arg),
				data,
				length
			);
			break;

		case WS_EVT_PONG:
		case WS_EVT_PING:
		case WS_EVT_ERROR:
			break;
	}

	(void)server;
}

} // namespace

void initWebSocket() {
	ws.onEvent(onEvent);
	server->addHandler(&ws);
}
