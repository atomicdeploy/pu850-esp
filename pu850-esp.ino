/************************************************************
 * Project                 : Rayan Lamp firmware
 * Module                  : Generic ESP8266
 * Upstream lineage        : ASA0002E / PU850
 * Device role             : UPnP BinaryLight and local lamp
 ************************************************************/

#include "ASA0002E.h"

#include "Arduino.h"
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <ESP8266NetBIOS.h>
#include <ESP8266LLMNR.h>
#include <ESP_EEPROM.h>
#include <flash_hal.h>

#include "lwip/dns.h"
#include "lwip/opt.h"
#include "user_interface.h"

#include <ESPAsyncTCP.h>
#include <ESPAsyncWebServer.h>

#include "LocalLib/AsyncWebServer.h"
#include "LocalLib/AsyncOTA.h"
#include "LocalLib/FirmwareTransfer.h"
#include "LocalLib/SSDP.h"
#include "LocalLib/UPnPBinaryLight.h"
#include "LocalLib/MNDP.h"
#include "LocalLib/Shell.h"
#include "LocalLib/Telnet.h"

// The original sketch keeps local sources outside Arduino's src directory.
#include "LocalLib/Shell.cpp"
#include "LocalLib/Telnet.cpp"
#include "LocalLib/AsyncWebServer.cpp"
#include "LocalLib/SSDP.cpp"
#include "LocalLib/UPnPBinaryLight.cpp"
#include "LocalLib/MNDP.cpp"
#include "LocalLib/FirmwareTransfer.cpp"
#include "LocalLib/AsyncOTA.cpp"

namespace {

LegacyLampSettings legacySettings = {};
bool legacySettingsAvailable = false;
bool legacySettingsInvalid = false;

constexpr size_t alignedEEPROMSize(size_t size) {
	return size < EEPROM_MIN_SIZE
		? EEPROM_MIN_SIZE
		: (size + 3U) & ~static_cast<size_t>(3U);
}

void Settings_Clear() {
	memset(&flashSettings, 0, sizeof(flashSettings));
	flashSettings.crc32 = ErrorNum_;
	flashSettings.magic = LAMP_SETTINGS_MAGIC;
	flashSettings.version = LAMP_SETTINGS_VERSION;
	flashSettings.struct_size = sizeof(flashSettings);
	copyFixedText(
		flashSettings.hostname,
		sizeof(flashSettings.hostname),
		reinterpret_cast<const U8 *>(FW_PRODUCT_ID),
		strlen(FW_PRODUCT_ID)
	);
}

bool settingsCRCIsValid(const LampSettings &settings) {
	if (
		settings.magic != LAMP_SETTINGS_MAGIC ||
		settings.version != LAMP_SETTINGS_VERSION ||
		settings.struct_size != sizeof(settings)
	) {
		return false;
	}

	const U32 expected = calculateCRC32(
		reinterpret_cast<const U8 *>(&settings) + sizeof(settings.crc32),
		sizeof(settings) - sizeof(settings.crc32)
	);
	return expected == settings.crc32;
}

bool legacySettingsCRCIsValid(const LegacyLampSettings &settings) {
	const U32 expected = calculateCRC32(
		reinterpret_cast<const U8 *>(&settings) + sizeof(settings.crc32),
		sizeof(settings) - sizeof(settings.crc32)
	);
	return expected == settings.crc32 && settings.crc32 != ErrorNum_;
}

bool legacyTextMatchesCurrent(
	const C8 *legacy,
	size_t legacyCapacity,
	const U8 *current,
	size_t currentLength
) {
	const size_t legacyLength = fixedTextLength(legacy, legacyCapacity);
	if (legacyLength > currentLength) return false;
	if (
		legacyLength != 0 &&
		memcmp(legacy, current, legacyLength) != 0
	) {
		return false;
	}

	// Short legacy values must match exactly. A value filling the old usable
	// 15-byte field may be a prefix because old releases forcibly terminated
	// that field and discarded the remaining SDK bytes.
	return
		legacyLength == currentLength ||
		legacyLength >= legacyCapacity - 1;
}

void migrateLegacySettings() {
	Settings_Clear();
	flashSettings.net_flags = legacySettings.net_flags;
	copyFixedText(
		flashSettings.hostname,
		sizeof(flashSettings.hostname),
		reinterpret_cast<const U8 *>(legacySettings.hostname),
		sizeof(legacySettings.hostname)
	);
	copyFixedText(
		flashSettings.ap_ssid,
		sizeof(flashSettings.ap_ssid),
		reinterpret_cast<const U8 *>(legacySettings.ap_ssid),
		sizeof(legacySettings.ap_ssid)
	);
	copyFixedText(
		flashSettings.ap_password,
		sizeof(flashSettings.ap_password),
		reinterpret_cast<const U8 *>(legacySettings.ap_password),
		sizeof(legacySettings.ap_password)
	);
	copyFixedText(
		flashSettings.sta_ssid,
		sizeof(flashSettings.sta_ssid),
		reinterpret_cast<const U8 *>(legacySettings.sta_ssid),
		sizeof(legacySettings.sta_ssid)
	);
	copyFixedText(
		flashSettings.sta_password,
		sizeof(flashSettings.sta_password),
		reinterpret_cast<const U8 *>(legacySettings.sta_password),
		sizeof(legacySettings.sta_password)
	);

	// Old releases shadowed SDK Wi-Fi buffers in 16-byte fields. When the SDK
	// still contains the same value (or a longer value with the stored
	// 15-byte prefix), recover the complete 32-byte SSID/64-byte PSK instead
	// of permanently carrying forward historical truncation.
	struct station_config station = {};
	if (wifi_station_get_config(&station)) {
		const size_t ssidLength =
			fixedTextLength(station.ssid, sizeof(station.ssid));
		if (
			legacyTextMatchesCurrent(
				legacySettings.sta_ssid,
				sizeof(legacySettings.sta_ssid),
				station.ssid,
				ssidLength
			)
		) {
			copyFixedText(
				flashSettings.sta_ssid,
				sizeof(flashSettings.sta_ssid),
				station.ssid,
				sizeof(station.ssid),
				ssidLength
			);
			copyFixedText(
				flashSettings.sta_password,
				sizeof(flashSettings.sta_password),
				station.password,
				sizeof(station.password)
			);
		}
	}

	struct softap_config accessPoint = {};
	if (wifi_softap_get_config(&accessPoint)) {
		const size_t ssidLength =
			accessPoint.ssid_len <= sizeof(accessPoint.ssid)
				? accessPoint.ssid_len
				: sizeof(accessPoint.ssid);
		if (
			legacyTextMatchesCurrent(
				legacySettings.ap_ssid,
				sizeof(legacySettings.ap_ssid),
				accessPoint.ssid,
				ssidLength
			)
		) {
			copyFixedText(
				flashSettings.ap_ssid,
				sizeof(flashSettings.ap_ssid),
				accessPoint.ssid,
				sizeof(accessPoint.ssid),
				ssidLength
			);
			copyFixedText(
				flashSettings.ap_password,
				sizeof(flashSettings.ap_password),
				accessPoint.password,
				sizeof(accessPoint.password)
			);
		}
	}

	const String currentHostname = WiFi.hostname();
	if (
		isValidHostName(currentHostname.c_str()) &&
		legacyTextMatchesCurrent(
			legacySettings.hostname,
			sizeof(legacySettings.hostname),
			reinterpret_cast<const U8 *>(currentHostname.c_str()),
			currentHostname.length()
		)
	) {
		copyFixedText(
			flashSettings.hostname,
			sizeof(flashSettings.hostname),
			reinterpret_cast<const U8 *>(currentHostname.c_str()),
			currentHostname.length()
		);
	}
}

} // namespace

void Settings_Begin() {
	legacySettingsAvailable = false;
	legacySettingsInvalid = false;

	U32 storedSize = 0;
	const uint32_t eepromAddress =
		static_cast<uint32_t>(EEPROM_start) - 0x40200000U;
	const bool headerRead =
		flash_hal_read(
			eepromAddress,
			sizeof(storedSize),
			reinterpret_cast<U8 *>(&storedSize)
		) == FLASH_HAL_OK;

	if (
		headerRead &&
		storedSize == alignedEEPROMSize(sizeof(LegacyLampSettings))
	) {
		// Read the old-sized buffer only when the on-flash size says it is
		// legacy. Calling begin() again below releases it without commit, so a
		// corrupt legacy bitmap can never be overwritten accidentally.
		EEPROM.begin(sizeof(LegacyLampSettings));
		if (EEPROM.percentUsed() >= 0) {
			EEPROM.get(0, legacySettings);
			legacySettingsAvailable =
				legacySettingsCRCIsValid(legacySettings);
			legacySettingsInvalid = !legacySettingsAvailable;
		} else {
			legacySettingsInvalid = true;
		}
	}

	EEPROM.begin(sizeof(LampSettings));
}

bool Settings_Read() {
	settingsError = 0xff;
	Settings_Clear();

	if (EEPROM.percentUsed() >= 0) {
		LampSettings storedSettings = {};
		EEPROM.get(0, storedSettings);
		if (settingsCRCIsValid(storedSettings)) {
			flashSettings = storedSettings;
			flashSettings.hostname[sizeof(flashSettings.hostname) - 1] = Null_;
			flashSettings.ap_ssid[sizeof(flashSettings.ap_ssid) - 1] = Null_;
			flashSettings.ap_password[
				sizeof(flashSettings.ap_password) - 1
			] = Null_;
			flashSettings.sta_ssid[sizeof(flashSettings.sta_ssid) - 1] = Null_;
			flashSettings.sta_password[
				sizeof(flashSettings.sta_password) - 1
			] = Null_;
			settingsError = 0;
			return OK_;
		}
	}

	if (legacySettingsAvailable) {
		migrateLegacySettings();
		legacySettingsAvailable = false;
		const bool saved = Settings_Write();
		if (!saved) settingsError = 3;
		return OK_;
	}

	settingsError =
		EEPROM.percentUsed() < 0 && !legacySettingsInvalid
			? 1
			: 2;
	Settings_Clear();
	flashSettings.net_flags = static_cast<U8>(getNetFlags());

	const String currentHostname = WiFi.hostname();
	if (isValidHostName(currentHostname.c_str())) {
		copyFixedText(
			flashSettings.hostname,
			sizeof(flashSettings.hostname),
			reinterpret_cast<const U8 *>(currentHostname.c_str()),
			currentHostname.length()
		);
	}

	struct station_config station = {};
	if (wifi_station_get_config(&station)) {
		copyFixedText(
			flashSettings.sta_ssid,
			sizeof(flashSettings.sta_ssid),
			station.ssid,
			sizeof(station.ssid)
		);
		copyFixedText(
			flashSettings.sta_password,
			sizeof(flashSettings.sta_password),
			station.password,
			sizeof(station.password)
		);
	}

	struct softap_config accessPoint = {};
	if (wifi_softap_get_config(&accessPoint)) {
		copyFixedText(
			flashSettings.ap_ssid,
			sizeof(flashSettings.ap_ssid),
			accessPoint.ssid,
			sizeof(accessPoint.ssid),
			accessPoint.ssid_len
		);
		copyFixedText(
			flashSettings.ap_password,
			sizeof(flashSettings.ap_password),
			accessPoint.password,
			sizeof(accessPoint.password)
		);
	}

	return NotOK_;
}

bool Settings_Write() {
	flashSettings.magic = LAMP_SETTINGS_MAGIC;
	flashSettings.version = LAMP_SETTINGS_VERSION;
	flashSettings.struct_size = sizeof(flashSettings);
	flashSettings.hostname[sizeof(flashSettings.hostname) - 1] = Null_;
	flashSettings.ap_ssid[sizeof(flashSettings.ap_ssid) - 1] = Null_;
	flashSettings.ap_password[sizeof(flashSettings.ap_password) - 1] = Null_;
	flashSettings.sta_ssid[sizeof(flashSettings.sta_ssid) - 1] = Null_;
	flashSettings.sta_password[sizeof(flashSettings.sta_password) - 1] = Null_;
	flashSettings.crc32 = calculateCRC32(
		reinterpret_cast<const U8 *>(&flashSettings) +
			sizeof(flashSettings.crc32),
		sizeof(flashSettings) - sizeof(flashSettings.crc32)
	);

	EEPROM.put(0, flashSettings);
	const bool success = EEPROM.commit();
	if (success) settingsError = 0;
	return success;
}

void applyHostname() {
	if (!isValidHostName(flashSettings.hostname)) {
		strncpy(
			flashSettings.hostname,
			FW_PRODUCT_ID,
			sizeof(flashSettings.hostname) - 1
		);
		flashSettings.hostname[sizeof(flashSettings.hostname) - 1] = Null_;
	}

	WiFi.setHostname(flashSettings.hostname);
	MDNS.setHostname(flashSettings.hostname);
	NBNS.begin(flashSettings.hostname);
	LLMNR.begin(flashSettings.hostname);
	SSDPDevice.setName(flashSettings.hostname);
	SSDPDevice.update();
}

void WiFi_Setup() {
	WiFi.persistent(false);
	WiFi.mode(WIFI_OFF);
	WiFi.disconnect(true);
	WiFi.config(0U, 0U, 0U);
	applyHostname();
	WiFi.softAPdisconnect(false);

	setNetFlags(flashSettings.net_flags);
	const U8 mode = wifi_get_opmode();
	const bool stationEnabled = (mode & WIFI_STA) != 0;
	const bool accessPointEnabled = (mode & WIFI_AP) != 0;

	if (accessPointEnabled) {
		WiFi.softAPConfig(
			IPAddress(192, 168, 4, 1),
			IPAddress(0, 0, 0, 0),
			IPAddress(255, 255, 255, 0)
		);
	}

	WiFi.forceSleepWake();

	if (accessPointEnabled) {
		WiFi.softAP(flashSettings.ap_ssid, flashSettings.ap_password);
	} else {
		WiFi.softAPdisconnect(true);
	}

	if (stationEnabled) {
		WiFi.begin(flashSettings.sta_ssid, flashSettings.sta_password);
	} else {
		WiFi.disconnect(true);
	}

	WiFi.setAutoReconnect(stationEnabled);
	WiFi.setAutoConnect(stationEnabled);
}

#define LAMP_MODE "rayanlamp"
String lampList() {
    return String(F("{\"mode\":\"rayanlamp\",\"lamps\":[{\"id\":1,\"name\":\"Main\",\"pin\":5,\"enabled\":true,\"state\":\"")) +
        (relayState == HIGH ? "ON" : "OFF") + "\"}],\"buzzer\":" + (buzzerEnabled() ? "true}" : "false}");
}


void registerLampRoutes() {
    server->on("/api/lamps", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(200, "application/json", lampList());
    });
    server->on("/api/buzzer", HTTP_GET | HTTP_POST, [](AsyncWebServerRequest *request) {
        if (request->method() == HTTP_POST) {
            if (!FirmwareTransferAuthorize(request)) return;
            const auto *param = request->getParam("enabled", true);
            if (!param || request->params() != 1 || (param->value() != "0" && param->value() != "1")) {
                request->send(400, "text/plain", "expected enabled=0 or enabled=1");
                return;
            }
            if (Update.isRunning() || AsyncOTA.rebootRequired() ||
                !configureBuzzer(param->value() == "1")) {
                request->send(409, "text/plain", "settings unavailable");
                return;
            }
        }
        request->send(200, "application/json", buzzerEnabled() ? "{\"enabled\":true}" : "{\"enabled\":false}");
    });
	server->on(
		"/beep",
		HTTP_GET | HTTP_POST,
		[](AsyncWebServerRequest *request) {
			int requested = request->hasArg(F("count"))
				? request->arg(F("count")).toInt()
				: 1;
			if (requested < 1) requested = 1;
			if (requested > 10) requested = 10;

			playBeeps(static_cast<U8>(requested));
			ws.printfAll("beep:%u", static_cast<U8>(requested));
			request->send(200, "text/plain", "ok!");
		}
	);

	server->on(
		"/message/send",
		HTTP_POST,
		[](AsyncWebServerRequest *request) {
			if (!request->hasArg(F("text"))) {
				request->send(400, "text/plain", "missing `text` argument");
				return;
			}

			String message = request->arg(F("text"));
			if (message.length() > 256) {
				request->send(413, "text/plain", "message is too long");
				return;
			}

			// The same text is mirrored to serial and Telnet shells. Strip all
			// ASCII controls (especially ESC and BEL), not just CR/LF, so an
			// HTTP caller cannot inject terminal control sequences.
			for (size_t index = 0; index < message.length(); ++index) {
				const U8 value = static_cast<U8>(message[index]);
				if (value < 0x20U || value == 0x7fU) {
					message.setCharAt(index, ' ');
				}
			}
			ws.textAll("message:" + message);

			const String shellLine = "Message: " + message;
			ShellBroadcastLine(shellLine.c_str());
			request->send(200, "text/plain", "ok!");
		}
	);

	server->on(
		"/lamp/on",
		HTTP_GET | HTTP_POST,
		[](AsyncWebServerRequest *request) {
			setLampState(true);
			request->send(200, "text/plain", "ok!");
		}
	);

	server->on(
		"/lamp/off",
		HTTP_GET | HTTP_POST,
		[](AsyncWebServerRequest *request) {
			setLampState(false);
			request->send(200, "text/plain", "ok!");
		}
	);

	server->on(
		"/lamp/toggle",
		HTTP_GET | HTTP_POST,
		[](AsyncWebServerRequest *request) {
			setLampState(relayState == LOW);
			request->send(200, "text/plain", "ok!");
		}
	);

	server->on(
		"/lamp/get",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			request->send(
				200,
				"text/plain",
				relayState == HIGH ? "ON" : "OFF"
			);
		}
	);
}

void registerNetworkRoutes() {
	server->on(
		"/wifi/signal",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			const S8 rssi = wifi_station_get_rssi();
			String quality = "Invalid";

			if (rssi != 31) {
				if (rssi <= -110) quality = "No signal";
				else if (rssi <= -80) quality = "Bad";
				else if (rssi <= -70) quality = "Low";
				else if (rssi <= -60) quality = "Normal";
				else if (rssi <= -50) quality = "Good";
				else quality = "Excellent";
			}

			request->send(
				200,
				"text/plain",
				String(rssi) + "\n" + quality
			);
		}
	);

	server->on(
		"/wifi/country",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			wifi_country_t country = {};
			wifi_get_country(&country);
			country.cc[2] = Null_;
			const String countryCode = isprint(country.cc[0])
				? String(country.cc)
				: String("(unknown)");
			request->send(
				200,
				"text/plain",
				"country: " + countryCode + "\n"
			);
		}
	);

	server->on(
		"/wifi/status",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			request->send(
				200,
				"text/plain",
				"ap status: " + String(getAPStatus()) + "\n" +
				"st status: " + String(getStationStatus()) + "\n"
			);
		}
	);

	server->on(
		"/config/ap",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			struct softap_config config = {};
			struct ip_info ip = {};
			const bool success =
				wifi_softap_get_config(&config) &&
				wifi_get_ip_info(SOFTAP_IF, &ip);

			if (!success) {
				request->send(500, "text/plain", "fail");
				return;
			}

			const size_t ssidLength =
				config.ssid_len <= sizeof(config.ssid)
					? config.ssid_len
					: sizeof(config.ssid);
			const String ssid = stringFromFixedText(
				config.ssid,
				sizeof(config.ssid),
				ssidLength
			);
#if FW_EXPOSE_WIFI_CREDENTIALS
			const String password = stringFromFixedText(
				config.password,
				sizeof(config.password)
			);
#endif
			request->send(
				200,
				"text/plain",
				"ssid: " + ssid + "\n" +
#if FW_EXPOSE_WIFI_CREDENTIALS
				"pass: " + password + "\n" +
#else
				"pass: (redacted)\n" +
#endif
				"ip: " + IPAddress(ip.ip.addr).toString() + "\n" +
				"netmask: " + IPAddress(ip.netmask.addr).toString() + "\n"
			);
		}
	);

	server->on(
		"/config/st",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			struct station_config config = {};
			struct ip_info ip = {};
			const bool success =
				wifi_station_get_config(&config) &&
				wifi_get_ip_info(STATION_IF, &ip);

			if (!success) {
				request->send(500, "text/plain", "fail");
				return;
			}

			const String ssid = stringFromFixedText(
				config.ssid,
				sizeof(config.ssid)
			);
#if FW_EXPOSE_WIFI_CREDENTIALS
			const String password = stringFromFixedText(
				config.password,
				sizeof(config.password)
			);
#endif
			const ip_addr_t dns1 = *dns_getserver(0);
			const ip_addr_t dns2 = *dns_getserver(1);
			request->send(
				200,
				"text/plain",
				"ssid: " + ssid + "\n" +
#if FW_EXPOSE_WIFI_CREDENTIALS
				"pass: " + password + "\n" +
#else
				"pass: (redacted)\n" +
#endif
				"dhcp: " +
					String(
						wifi_station_dhcpc_status() == DHCP_STARTED
							? "enabled"
							: "disabled"
					) +
					"\n" +
				"ip: " + IPAddress(ip.ip.addr).toString() + "\n" +
				"netmask: " + IPAddress(ip.netmask.addr).toString() + "\n" +
				"gw: " + IPAddress(ip.gw.addr).toString() + "\n" +
				"dns: " + IPAddress(dns1).toString() + ", " +
					IPAddress(dns2).toString() + "\n"
			);
		}
	);

	server->on(
		"/hostname/check",
		HTTP_GET | HTTP_POST,
		[](AsyncWebServerRequest *request) {
			if (!request->hasArg(F("value"))) {
				request->send(400, "text/plain", "missing `value` argument");
				return;
			}

			const String value = request->arg(F("value"));
			if (!isValidHostName(value.c_str())) {
				request->send(400, "text/plain", "invalid hostname provided");
				return;
			}

			IPAddress address;
			if (!WiFi.hostByName(value.c_str(), address)) {
				request->send(404, "text/plain", "hostname not found");
				return;
			}

			request->send(200, "text/plain", address.toString());
		}
	);
}

void registerDiagnosticRoutes() {
	server->on(
		"/update/info",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			String response;
			response.reserve(256);
			response += "{\"product\":\"" FW_PRODUCT_ID "\",";
			response += "\"mode\":\"" LAMP_MODE "\",";
			response += "\"name\":\"" FW_PRODUCT_NAME "\",";
			response += "\"model\":\"" FW_PRODUCT_MODEL_NAME "\",";
			response += "\"hash\":\"" + String(ESP.getSketchMD5()) + "\",";
			response += "\"size\":" + String(ESP.getSketchSize()) + ",";
			response += "\"free\":" + String(ESP.getFreeSketchSpace()) + ",";
#if FW_ENABLE_FIRMWARE_DOWNLOAD
			response += "\"download\":\"/firmware/download\",";
#else
			response += "\"download\":null,";
#endif
			response += "\"date\":\"" __DATE__ " " __TIME__ "\"}";
			request->send(200, "application/json", response);
		}
	);

	server->on(
		"/debug/info",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			request->send(
				200,
				"text/plain",
				"uptime: " + getFormattedUptime(millis() / 1000) + "\n" +
				"reset: " + ESP.getResetInfo() + "\n" +
				"heap free: " + String(ESP.getFreeHeap()) + "\n" +
				"websocket clients: " + String(ws.count()) + "\n"
			);
		}
	);

	server->on(
		"/info",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			request->send(
				200,
				"text/plain",
				"product: " FW_PRODUCT_ID "\n"
				"product name: " FW_PRODUCT_NAME "\n"
				"model: " FW_PRODUCT_MODEL_NAME "\n"
				"serial: " + getDeviceSerialNumber() + "\n" +
				"hostname: " + String(WiFi.hostname()) + "\n" +
				"lamp: " + String(relayState == HIGH ? "ON" : "OFF") + "\n" +
				"wifi version: " + String(ESP.getFullVersion()) +
					"/WebServer:" ASYNCWEBSERVER_VERSION + "\n" +
				"esp chip id: " + String(ESP.getChipId(), HEX) + "\n" +
				"flash chip id: " + String(ESP.getFlashChipId(), HEX) + "\n" +
				"firmware hash: " + String(ESP.getSketchMD5()) +
					(firmwareIsValid ? "" : " (CORRUPTED!)") + "\n" +
				"st mac: " + WiFi.macAddress() + "\n" +
				"ap mac: " + WiFi.softAPmacAddress() + "\n" +
				"client ip: " + request->client()->remoteIP().toString() + "\n" +
				"flash size: " + humanReadableBytes(ESP.getFlashChipSize()) +
					(ESP.getFlashChipSize() == ESP.getFlashChipRealSize()
						? ""
						: " (real: " +
							humanReadableBytes(ESP.getFlashChipRealSize()) +
							")") +
					"\n" +
				"program usage: " +
					String(
						(ESP.getSketchSize() * 100) /
						(ESP.getSketchSize() + ESP.getFreeSketchSpace())
					) +
					"%\n" +
				"settings hash: " + String(flashSettings.crc32, HEX) +
					(settingsError == 0
						? ""
						: ", status: " + String(settingsError)) +
					"\n" +
				"heap free: " + String(ESP.getFreeHeap()) + "\n" +
				"heap largest block: " +
					String(ESP.getMaxFreeBlockSize()) + "\n" +
				"heap fragmentation: " +
					String(ESP.getHeapFragmentation()) + "%\n" +
				"reset reason: " + ESP.getResetReason() + "\n" +
				"reset info: " + ESP.getResetInfo() + "\n" +
				"build: " __DATE__ " " __TIME__ "\n" +
				"uptime: " + getFormattedUptime(millis() / 1000) + "\n"
			);
		}
	);
}

void setup() {
	pinMode(buttonPin, INPUT_PULLUP);
	pinMode(relayPin, OUTPUT);
	pinMode(buzzerPin, OUTPUT);
	digitalWrite(relayPin, relayState);
	buttonState = digitalRead(buttonPin);
	lastButtonState = buttonState;

	Serial.begin(LAMP_SERIAL_BAUD);
	Serial.setRxBufferSize(256);

	firmwareIsValid = ESP.checkFlashCRC();
	Settings_Begin();
	Settings_Read();

	wifi_set_event_handler_cb(wifi_handle_event_cb);
	WiFi_Setup();

	delete server;
	server = new AsyncWebServer(HTTP_Port);

	MDNS.begin(WiFi.hostname().c_str());
	NBNS.begin(WiFi.hostname().c_str());
	LLMNR.begin(WiFi.hostname().c_str());
	MDNS.addService("http", "tcp", HTTP_Port);
	MDNS.addServiceTxt("http", "tcp", "name", FW_PRODUCT_NAME);
	MDNS.addServiceTxt("http", "tcp", "model", FW_PRODUCT_MODEL_NAME);
	MDNS.addServiceTxt("http", "tcp", "product", FW_PRODUCT_ID);
	MDNS.addServiceTxt("http", "tcp", "path", "/");

	initSSDP();
	initUPnPBinaryLight();
	initWebSocket();

	registerLampRoutes();
	registerNetworkRoutes();
	registerDiagnosticRoutes();
	RegisterFirmwareTransferRoutes(server);

	server->on(
		"/",
		HTTP_GET,
		[](AsyncWebServerRequest *request) {
			request->send(
				200,
				"text/plain; charset=UTF-8",
				relayState == HIGH ? on_index_content : off_index_content
			);
		}
	);

	server->onNotFound([](AsyncWebServerRequest *request) {
		if (request->method() == HTTP_OPTIONS) {
			request->send(204);
			return;
		}
		request->send(404, "text/plain", "API Not Found");
	});

	DefaultHeaders::Instance().addHeader(
		"Access-Control-Allow-Methods",
		"GET, HEAD, POST, SUBSCRIBE, UNSUBSCRIBE, OPTIONS"
	);
	DefaultHeaders::Instance().addHeader(
		"Access-Control-Allow-Headers",
		"Authorization, Content-Type, Range, If-None-Match"
	);
	DefaultHeaders::Instance().addHeader(
		"Access-Control-Expose-Headers",
		"Content-Length, Content-Range, Content-MD5, Digest, ETag, "
			"X-Firmware-MD5, X-Firmware-Size, X-Product-ID"
	);
	DefaultHeaders::Instance().addHeader("Access-Control-Allow-Origin", "*");
	DefaultHeaders::Instance().addHeader("Cache-Control", "no-cache");
	DefaultHeaders::Instance().addHeader("Server", FW_HTTP_SERVER_NAME);

	AsyncOTA.begin(server);
	server->begin();

	ShellInitialize(
		SerialShellSession,
		ShellTransport_Serial,
		SerialShellWrite
	);
	ShellClearScreen(SerialShellSession);
	String_ToShell(
		SerialShellSession,
		ansi.setFG(ANSI_BRIGHT_GREEN).c_str()
	);
	const String welcome = "Welcome to " + String(WiFi.hostname()) + "!";
	String_NewLine_ToShell(SerialShellSession, welcome.c_str());
	String_ToShell(SerialShellSession, ansi.reset().c_str());
	ShellNewPrompt(SerialShellSession, false);

	lampCue.queue(LampCue::Kind::Startup, millis());
#ifdef BOARD_LAMPCONTROLLER
    controllerBegin();
#endif
}

void wifi_handle_event_cb(System_Event_t *event) {
	switch (event->event) {
		case EVENT_STAMODE_CONNECTED:
			isDHCPTimeout = false;
			memcpy(
				BSSID,
				event->event_info.connected.bssid,
				sizeof(BSSID)
			);
			break;

		case EVENT_STAMODE_DISCONNECTED:
			memset(BSSID, Null_, sizeof(BSSID));
			break;

		case EVENT_STAMODE_GOT_IP:
			isDHCPTimeout = false;
			break;

		case EVENT_STAMODE_DHCP_TIMEOUT:
			isDHCPTimeout = true;
			break;

		default:
			break;
	}

	ws.printfAll("network:%u", getStationStatus());
}

U8 getDHCPStatus() {
	if (isDHCPTimeout) return 3;

	const dhcp_status status = wifi_station_dhcpc_status();
	if (status == DHCP_STOPPED) return 0;

	if (wifi_station_get_connect_status() == STATION_GOT_IP) {
		struct ip_info station = {};
		wifi_get_ip_info(STATION_IF, &station);
		if (station.ip.addr != 0 && station.ip.addr != UINT32_MAX) return 2;
	}

	return status == DHCP_STARTED ? 1 : 0xff;
}

bool setNetFlags(U8 flags) {
	bool success = true;
	U8 mode = wifi_get_opmode();

	if (BitIsSet(flags, 0)) SetMode(mode, WIFI_STA);
	else ClearMode(mode, WIFI_STA);

	if (BitIsSet(flags, 1)) SetMode(mode, WIFI_AP);
	else ClearMode(mode, WIFI_AP);

	success = WiFi.mode(static_cast<WiFiMode_t>(mode));

	if ((mode & WIFI_STA) != 0) {
		isDHCPTimeout = false;
		if (BitIsSet(flags, 2)) success &= wifi_station_dhcpc_start();
		else success &= wifi_station_dhcpc_stop();
	}

	flashSettings.net_flags = flags;
	return success;
}

U32 getNetFlags() {
	U8 flags = 0;
	const U8 mode = wifi_get_opmode();

	if (ModeIsSet(mode, WIFI_STA)) SetBit(flags, 0);
	if (ModeIsSet(mode, WIFI_AP)) SetBit(flags, 1);
	if (wifi_station_dhcpc_status() == DHCP_STARTED) SetBit(flags, 2);
	return flags;
}

U8 getAPStatus() {
	return (wifi_get_opmode() & WIFI_AP) != 0
		? NetStatus_OK_
		: NetStatus_Disconnected_;
}

U8 getStationStatus() {
	switch (wifi_station_get_connect_status()) {
		case STATION_GOT_IP:
			return NetStatus_OK_;
		case STATION_CONNECTING:
			return NetStatus_Connecting_;
		case STATION_WRONG_PASSWORD:
			return NetStatus_WrongPassword_;
		case STATION_NO_AP_FOUND:
			return NetStatus_NotFound_;
		case STATION_CONNECT_FAIL:
			return NetStatus_ConnectFail_;
		case STATION_IDLE:
			return NetStatus_Idle_;
		default:
			return NetStatus_Disconnected_;
	}
}

void onWsReceivedCommand(
	AsyncWebSocketClient *client,
	const uint8_t *input,
	size_t length
) {
	if (client == nullptr || input == nullptr) return;

	constexpr size_t maximumCommandLength = 64;
	if (length == 0 || length > maximumCommandLength || memchr(input, 0, length)) {
		client->text("error:command-too-long");
		return;
	}

	C8 command[maximumCommandLength + 1];
	memcpy(command, input, length);
	command[length] = Null_;

	while (
		length > 0 &&
		(command[length - 1] == '\r' ||
		 command[length - 1] == '\n' ||
		 command[length - 1] == ' ')
	) {
		command[--length] = Null_;
	}

	if (strcasecmp(command, "on") == 0) {
		if (!setLampState(true)) client->text("ON");
		return;
	}

	if (strcasecmp(command, "off") == 0) {
		if (!setLampState(false)) client->text("OFF");
		return;
	}

	if (strcasecmp(command, "toggle") == 0) {
		setLampState(relayState == LOW);
		return;
	}

	if (strcasecmp(command, "get") == 0) {
		client->text(relayState == HIGH ? "ON" : "OFF");
		return;
	}

	if (strcasecmp(command, "ping") == 0) {
		client->text("pong");
		return;
	}

	if (strcmp(command, "client:helloWorld") == 0) {
		client->text("server:" FW_WEBSOCKET_SERVER_ID "_OK");
		return;
	}

	client->text("error:unknown-command");
}

void checkSwitch() {
	const int reading = digitalRead(buttonPin);
	if (reading != lastButtonState) lastDebounceTime = millis();

	if (
		millis() - lastDebounceTime > debounceDelay &&
		reading != buttonState
	) {
		buttonState = reading;
		if (buttonState == LOW) {
			const bool changed = setLampState(relayState == LOW);
			if (changed && relayState == HIGH) {
				ShellBroadcastLine("Lamp is now ON");
			} else if (changed) {
				ShellBroadcastLine("Lamp is now OFF");
			}
		}
	}

	lastButtonState = reading;
}

void loop() {
    serviceBuzzer();
	checkSwitch();

	const bool updateIdle =
		!AsyncOTA.rebootRequired() &&
		!Update.isRunning() &&
		updateProgress == 0xff;

	if (updateIdle) {
#ifdef BOARD_LAMPCONTROLLER
        controllerService();
#endif
		MDNS.update();
		SSDP_Service();
		UPnPBinaryLight_Service();
	}

	Telnet_Service();
	SerialShell_Service();
	ws.cleanupClients();

	const U32 now = millis();
	if (now - last100msMillis >= 100) {
		last100msMillis = now;

		if (lastRelayState != relayState) {
			lastRelayState = relayState;
			ws.textAll(relayState == HIGH ? "ON" : "OFF");
		}

		if (
			updateProgress != 0xff &&
			lastUpdateProgress != updateProgress
		) {
			lastUpdateProgress = updateProgress;
			ws.printfAll("update:%u%%", updateProgress);
		}

		if (updateIdle && (mndpRunning != (WiFi.status() == WL_CONNECTED))) setupMNDP();
	}

	if (now - last1sMillis >= 1000) {
		last1sMillis = now;
		ESP.wdtFeed();
		if (updateProgress != 0xff) {
			ws.printfAll("update:%u%%", updateProgress);
		}
		if (updateIdle && mndpRunning) sendMNDP();
	}

	if (AsyncOTA.rebootRequired()) {
		ws.textAll("rebooting");
		Telnet_End();
		// Let the asynchronous server flush the exact "ok!" response before
		// rebooting into the verified image.
		delay(500);
		ESP.restart();
	}
}
