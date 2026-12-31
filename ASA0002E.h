#pragma once

#ifndef LWIP_OPEN_SRC
#define LWIP_OPEN_SRC
#endif

#define ShellOnSerial

#include "Arduino.h"
#include <ESP8266WiFi.h>
#include <ESP_EEPROM.h>
#include "user_interface.h"
#include "wl_definitions.h"
#include "IPAddress.h"

#include "defines.h"

class AsyncWebSocketClient;

constexpr int buttonPin = 4;
constexpr int relayPin = 5;
constexpr int buzzerPin = 15;

int relayState = LOW;
int buttonState = HIGH;
int lastButtonState = HIGH;
unsigned long lastDebounceTime = 0;
constexpr unsigned long debounceDelay = 50;

#include "LocalLib/LampCue.h"
LampCue lampCue;

constexpr U32 LAMP_SETTINGS_MAGIC = 0x524C414DU; // "RLAM"
constexpr U16 LAMP_SETTINGS_VERSION = 1;

// Layout used by releases before the settings schema was versioned. It must
// remain byte-for-byte stable so ESP_EEPROM data can be migrated in place.
struct LegacyLampSettings {
	U32 crc32;
	U8 net_flags;
	C8 hostname[16];
	C8 ap_ssid[16];
	C8 ap_password[16];
	C8 sta_ssid[16];
	C8 sta_password[16];
};

static_assert(
	sizeof(LegacyLampSettings) == 88,
	"legacy EEPROM layout changed; migration would be unsafe"
);

struct LampSettings {
	U32 crc32;
	U32 magic;
	U16 version;
	U16 struct_size;
	U8 net_flags;
	U8 reserved[3];
	C8 hostname[LAMP_HOSTNAME_CAPACITY];
	C8 ap_ssid[LAMP_SSID_CAPACITY];
	C8 ap_password[LAMP_PASSWORD_CAPACITY];
	C8 sta_ssid[LAMP_SSID_CAPACITY];
	C8 sta_password[LAMP_PASSWORD_CAPACITY];
} flashSettings;

static_assert(
	sizeof(LampSettings) == 240,
	"deployed Rayan Lamp EEPROM layout changed"
);

U8 settingsError = 0;
bool resetChecked = false;
bool firmwareIsValid = false;
bool isDHCPTimeout = false;

U8 BSSID[6] = {0, 0, 0, 0, 0, 0};
U8 lastRelayState = 0xff;
U16 lastWsCount = 0;
U32 last1sMillis = 0;
U32 last100msMillis = 0;
U8 updateProgress = 0xff;
U8 lastUpdateProgress = 0xff;

#define count_of(value) (sizeof(value) / sizeof((value)[0]))
#define is_between(value, minimum, maximum) \
	((value) >= (minimum) && (value) <= (maximum))

#define ModeIsSet(mode, bit) (((mode) & (bit)) != 0)
#define SetMode(mode, bit) ((mode) |= (bit))
#define ClearMode(mode, bit) ((mode) &= ~(bit))

void WiFi_Setup();
void Settings_Begin();
bool Settings_Read();
bool Settings_Write();
bool isValidHostName(const C8 *str);
bool setNetFlags(U8 flags);
U32 getNetFlags();
U8 getStationStatus();
U8 getAPStatus();
U8 getDHCPStatus();
void applyHostname();
void onWsReceivedCommand(
	AsyncWebSocketClient *client,
	const uint8_t *data,
	size_t length
);
bool setLampState(bool state);

size_t fixedTextLength(const U8 *text, size_t capacity) {
	if (text == nullptr) return 0;
	size_t length = 0;
	while (length < capacity && text[length] != 0) ++length;
	return length;
}

size_t fixedTextLength(const C8 *text, size_t capacity) {
	return fixedTextLength(reinterpret_cast<const U8 *>(text), capacity);
}

void copyFixedText(
	C8 *destination,
	size_t destinationCapacity,
	const U8 *source,
	size_t sourceCapacity,
	size_t sourceLength
) {
	if (destination == nullptr || destinationCapacity == 0) return;

	size_t length = sourceLength;
	if (length > sourceCapacity) length = sourceCapacity;
	if (length >= destinationCapacity) length = destinationCapacity - 1;

	if (source != nullptr && length != 0) {
		memcpy(destination, source, length);
	}
	destination[length] = Null_;
	if (length + 1 < destinationCapacity) {
		memset(destination + length + 1, 0, destinationCapacity - length - 1);
	}
}

void copyFixedText(
	C8 *destination,
	size_t destinationCapacity,
	const U8 *source,
	size_t sourceCapacity
) {
	copyFixedText(
		destination,
		destinationCapacity,
		source,
		sourceCapacity,
		fixedTextLength(source, sourceCapacity)
	);
}

bool copyArgumentToFixedBuffer(
	U8 *destination,
	size_t destinationCapacity,
	const C8 *source,
	size_t maximumLength,
	size_t *copiedLength = nullptr
) {
	if (destination == nullptr || destinationCapacity == 0 || source == nullptr) {
		return false;
	}

	const size_t length = fixedTextLength(source, maximumLength + 1);
	if (length > maximumLength || length > destinationCapacity) return false;

	memset(destination, 0, destinationCapacity);
	if (length != 0) memcpy(destination, source, length);
	if (copiedLength != nullptr) *copiedLength = length;
	return true;
}

String stringFromFixedText(
	const U8 *source,
	size_t sourceCapacity,
	size_t explicitLength
) {
	size_t length = explicitLength;
	if (length > sourceCapacity) length = sourceCapacity;

	String value;
	if (length == 0 || !value.reserve(length)) return value;
	value.concat(reinterpret_cast<const C8 *>(source), length);
	return value;
}

String stringFromFixedText(const U8 *source, size_t sourceCapacity) {
	return stringFromFixedText(
		source,
		sourceCapacity,
		fixedTextLength(source, sourceCapacity)
	);
}

// Reserved bytes were zero in deployed records. Preserve the layout, CRC
// coverage and default audible feedback across both directions of rollback.
bool buzzerEnabled() {
    return flashSettings.reserved[0] != 0xB7 || flashSettings.reserved[1] != 1;
}

bool configureBuzzer(bool enabled) {
    if (buzzerEnabled() == enabled) return true;
    if (settingsError != 0) return false;
    const LampSettings previous = flashSettings;
    flashSettings.reserved[0] = enabled ? 0 : 0xB7;
    flashSettings.reserved[1] = enabled ? 0 : 1;
    if (Settings_Write()) return true;
    flashSettings = previous;
    EEPROM.put(0, previous);
    return false;
}

void playBeeps(U8 count) {
    if (buzzerEnabled()) lampCue.queue(LampCue::Kind::Beep, millis(), count);
}

void serviceBuzzer() {
    lampCue.service(millis(), buzzerEnabled(), [](uint16_t frequency, uint16_t duration) {
        if (frequency) tone(buzzerPin, frequency, duration);
        else noTone(buzzerPin);
    });
}

U32 calculateCRC32(const U8 *data, size_t length) {
	U32 crc = UINT32_MAX;
	while (length--) {
		const U8 value = *data++;
		for (U32 mask = 0x80; mask > 0; mask >>= 1) {
			bool bit = (crc & 0x80000000U) != 0;
			if ((value & mask) != 0) bit = !bit;
			crc <<= 1;
			if (bit) crc ^= 0x04c11db7U;
		}
	}
	return crc;
}

bool isValidHostName(const C8 *str) {
	if (str == nullptr) return false;

	size_t index = 0;
	while (str[index] != Null_) {
		const C8 value = str[index];
		const bool alpha =
			is_between(value, 'a', 'z') ||
			is_between(value, 'A', 'Z');
		const bool digit = is_between(value, '0', '9');

		if (!alpha && !digit && value != '-' && value != '.') return false;
		if (index == 0 && !alpha) return false;
		if (++index > 24) return false;
	}

	if (index == 0) return false;
	return str[index - 1] != '-' && str[index - 1] != '.';
}

String getFormattedUptime(U32 totalSeconds) {
	C8 buffer[32];
	const U32 seconds = totalSeconds % 60;
	const U32 minutes = (totalSeconds / 60) % 60;
	const U32 hours = (totalSeconds / 3600) % 24;
	const U32 days = totalSeconds / 86400;

	if (days == 0) {
		snprintf(
			buffer,
			sizeof(buffer),
			PSTR("%02lu:%02lu:%02lu"),
			static_cast<unsigned long>(hours),
			static_cast<unsigned long>(minutes),
			static_cast<unsigned long>(seconds)
		);
	} else {
		snprintf(
			buffer,
			sizeof(buffer),
			PSTR("%lu days, %02lu:%02lu:%02lu"),
			static_cast<unsigned long>(days),
			static_cast<unsigned long>(hours),
			static_cast<unsigned long>(minutes),
			static_cast<unsigned long>(seconds)
		);
	}

	return String(buffer);
}

String humanReadableBytes(U32 bytes) {
	static const C8 *suffixes[] = {"B", "KB", "MB", "GB"};
	double value = bytes;
	U8 suffix = 0;

	while (
		value >= 1024 &&
		static_cast<size_t>(suffix + 1) < count_of(suffixes)
	) {
		value /= 1024.0;
		++suffix;
	}

	return String(value, suffix > 1 ? 2 : 0) + " " + suffixes[suffix];
}

String getDeviceSerialNumber() {
	C8 value[9];
	snprintf(value, sizeof(value), "%08lX", static_cast<unsigned long>(ESP.getChipId()));
	return String(value);
}

// UART0 is an interactive shell. Prevent SDK diagnostics from corrupting a
// partially typed command; useful information remains available through /info.
#undef os_printf
#define os_printf(...)

#include "LocalLib/AsyncWebServer.h"
#include "LocalLib/Shell.h"
#include "LocalLib/Telnet.h"
