#include "AsyncOTA.h"
#include "AsyncWebServer.h"
#include "FirmwareTransfer.h"

AsyncOtaClass AsyncOTA;

namespace {

constexpr const char *OTA_AUTH_REJECTED = "ota_auth_rejected";
constexpr const char *OTA_BEGUN = "ota_begun";
constexpr const char *OTA_COMPLETE = "ota_complete";
constexpr const char *OTA_FAILED = "ota_failed";
constexpr const char *OTA_RESPONSE_SENT = "ota_response_sent";

AsyncWebServerRequest *activeOTARequest = nullptr;

void releaseOTARequest(
	AsyncWebServerRequest *request,
	bool abortRunningUpdate
) {
	if (activeOTARequest != request) return;

	// Clear ownership before ending the updater because Update.end() invokes
	// callbacks synchronously.
	activeOTARequest = nullptr;
	if (abortRunningUpdate && Update.isRunning()) {
		Update.end(false);
	}
}

void sendOTAError(
	AsyncWebServerRequest *request,
	uint16_t status,
	const String &message
) {
	request->setAttribute(OTA_FAILED, 1L);
	// Only the request that successfully began the updater may reset it.
	// Invalid or concurrent requests must never abort another upload.
	releaseOTARequest(request, true);

	if (!request->getAttribute(OTA_RESPONSE_SENT, 0L)) {
		request->setAttribute(OTA_RESPONSE_SENT, 1L);
		AsyncWebServerResponse *response =
			request->beginResponse(status, "text/plain", message);
		response->addHeader("Connection", "close");
		request->send(response);
	}
}

bool parseContentLength(const String &value, size_t maximum, size_t &result) {
	if (value.length() == 0) return false;

	uint64_t parsed = 0;
	for (size_t index = 0; index < value.length(); ++index) {
		const char digit = value[index];
		if (digit < '0' || digit > '9') return false;
		parsed = parsed * 10U + static_cast<uint8_t>(digit - '0');
		if (parsed > maximum) return false;
	}

	if (parsed == 0) return false;
	result = static_cast<size_t>(parsed);
	return true;
}

bool isValidMD5(const String &value) {
	if (value.length() != 32) return false;
	for (size_t index = 0; index < value.length(); ++index) {
		const char character = value[index];
		if (
			(character < '0' || character > '9') &&
			(character < 'a' || character > 'f') &&
			(character < 'A' || character > 'F')
		) {
			return false;
		}
	}
	return true;
}

} // namespace

void AsyncOtaClass::begin(AsyncWebServer *server) {
	_server = server;

	/*
	// on GET request
	_server->on(AsyncURIMatcher::exact("/update"), HTTP_GET, [&](AsyncWebServerRequest *request){
		AsyncWebServerResponse *response = request->beginResponse_P(200, "text/html", UPDATE_HTML, UPDATE_HTML_SIZE);
		response->addHeader("Content-Encoding", "gzip");
		request->send(response);
	});
	*/

	_server->on(AsyncURIMatcher::exact("/update"), HTTP_POST,

	// on POST request
	[&](AsyncWebServerRequest *request) {
		if (!FirmwareTransferHasAuthorization(request)) {
			if (
				!request->getAttribute(OTA_AUTH_REJECTED, 0L)
			) {
				FirmwareTransferAuthorize(request);
			}
			return;
		}

		if (request->getAttribute(OTA_RESPONSE_SENT, 0L)) return;

		// The request handler runs even for an empty POST and after upload
		// callback failures. Only a request that reached Update.end(true)
		// successfully may stage a reboot.
		if (!request->getAttribute(OTA_COMPLETE, 0L)) {
			sendOTAError(
				request,
				request->getAttribute(OTA_FAILED, 0L) ? 500 : 400,
				request->getAttribute(OTA_FAILED, 0L)
					? "OTA upload failed"
					: "incomplete OTA upload"
			);
			return;
		}

		request->setAttribute(OTA_RESPONSE_SENT, 1L);
		AsyncWebServerResponse *response =
			request->beginResponse(200, "text/plain", "ok!");
		response->addHeader("Connection", "close");
		request->send(response);

		_rebootRequired = true;
		ws.textAll("update:end");
	},

	// on file upload
	[&](AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len, bool final) {
		if (!FirmwareTransferHasAuthorization(request)) {
			releaseOTARequest(request, true);
			if (!index) {
				request->setAttribute(OTA_AUTH_REJECTED, 1L);
				request->setAttribute(OTA_RESPONSE_SENT, 1L);
				FirmwareTransferAuthorize(request);
			}
			return;
		}

		if (request->getAttribute(OTA_FAILED, 0L)) return;

		// Upload handler chunks in data

		// Start of the request
		if (!index) {
			if (request->getAttribute(OTA_COMPLETE, 0L) || _rebootRequired) {
				sendOTAError(request, 409, "upload already finalized");
				return;
			}
			request->setAttribute(OTA_BEGUN, 0L);
			request->setAttribute(OTA_COMPLETE, 0L);
			request->setAttribute(OTA_FAILED, 0L);
			request->setAttribute(OTA_RESPONSE_SENT, 0L);

			if (!request->hasHeader("Content-Length")) {
				sendOTAError(
					request,
					400,
					"missing `Content-Length` header"
				);
				return;
			}

			if (!request->hasParam("MD5", true)) {
				sendOTAError(request, 400, "missing `MD5` arg");
				return;
			}
			const String expectedMD5 =
				request->getParam("MD5", true)->value();
			if (!isValidMD5(expectedMD5)) {
				sendOTAError(request, 400, "invalid `MD5` arg");
				return;
			}

			const bool filesystem=filename == "filesystem";
			const size_t capacity = reinterpret_cast<uintptr_t>(&_FS_end) - reinterpret_cast<uintptr_t>(&_FS_start);
			if (filesystem && !capacity) {
				sendOTAError(request, 400, "No filesystem partition");
				return;
			}

			if (Update.isRunning() || _rebootRequired || activeOTARequest || request->getAttribute(OTA_COMPLETE, 0L)) {
				sendOTAError(
					request,
					409,
					"another OTA upload is already running"
				);
				return;
			}

			const uint32_t freeSpace = ESP.getFreeSketchSpace();
			const uint32_t maxSketchSpace = filesystem ? capacity :
				(freeSpace > 4096 ? (freeSpace - 4096) & 0xFFFFF000 : 0);
			size_t contentLength = 0;
			if (
				!parseContentLength(
					request->getHeader("Content-Length")->value(),
					maxSketchSpace,
					contentLength
				)
			) {
				sendOTAError(
					request,
					400,
					"invalid or too large `Content-Length` header"
				);
				return;
			}

			const size_t updateSize =
				(contentLength + 0xFFFU) & ~static_cast<size_t>(0xFFFU);
			if (updateSize > maxSketchSpace) {
				sendOTAError(request, 400, "too large");
				return;
			}

			Update.runAsync(true);
			if (!Update.begin(updateSize, filesystem ? U_FS : U_FLASH)) {
				sendOTAError(
					request,
					500,
					"OTA could not begin, error: " + Update.getErrorString()
				);
				return;
			}
			activeOTARequest = request;

			// Updater::begin() resets its target digest. The expected MD5 must
			// be installed only after begin or verification is silently lost.
			if (
				!Update.setMD5(expectedMD5.c_str())
			) {
				sendOTAError(request, 400, "invalid `MD5` arg");
				return;
			}

			request->setAttribute(OTA_BEGUN, 1L);
			request->onDisconnect([request]() {
				if (activeOTARequest == request) {
					// A dropped owner never reaches the request handler that
					// normally finalizes or rejects its upload.
					releaseOTARequest(request, true);
					updateProgress = 0xff;
				}
			});
		} else if (!request->getAttribute(OTA_BEGUN, 0L)) {
			sendOTAError(request, 400, "OTA upload was not initialized");
			return;
		}

		// Write chunked data to the free sketch space
		if (len) {
			if (Update.write(data, len) != len) {
				sendOTAError(
					request,
					500,
					"OTA could not write, error: " + Update.getErrorString()
				);
				return;
			}
		}

		// if the final flag is set then this is the last frame of data
		if (final) {
			if (!Update.end(true)) { // true to set the size to the current progress
				sendOTAError(
					request,
					500,
					"Could not end OTA, error: " + Update.getErrorString()
				);
				return;
			}

			request->setAttribute(OTA_COMPLETE, 1L);
			releaseOTARequest(request, false);
		}

		updateProgress =
			Update.isRunning() && Update.size() != 0
				? (100 * Update.progress()) / Update.size()
				: 0xff;

		ESP.wdtFeed();
	});

	Update.onStart([&]() {
		ESP.wdtDisable();
		os_printf("Start updating...\n");
		ws.textAll("update:start");
		updateProgress = 0;
	});

	Update.onProgress([&](size_t progress, size_t total) {
		// os_printf("Progress: %d%%\n", 100 * (progress / total));
		// updateProgress = (100 * progress) / total;
	});

	Update.onError([&](uint8_t error) {
		os_printf("Update error[%u]: %s\n", error, Update.getErrorString().c_str());
		ws.printfAll("update:error,%u", error);
		updateProgress = 0xff;
	});

	Update.onEnd([&]() {
		ESP.wdtEnable(0);
		updateProgress = 0xff;
	});
}
