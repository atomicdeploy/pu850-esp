#include "UPnPBinaryLight.h"

#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <ESPAsyncWebServer.h>

#ifndef ESPASYNCWEBSERVER_HAS_GENA_METHODS
#error "Initialize the pinned ESPAsyncWebServer submodule and use the project build script for GENA support"
#endif

#include <new>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "AsyncWebServer.h"
#include "SSDPDevice.h"

const char UPNP_BINARYLIGHT_DEVICE_URN[] =
	FW_UPNP_DEVICE_TYPE;
const char UPNP_SWITCHPOWER_SERVICE_URN[] =
	FW_UPNP_SERVICE_TYPE;
const char UPNP_SWITCHPOWER_SERVICE_ID[] =
	"urn:upnp-org:serviceId:SwitchPower";

const char UPNP_SWITCHPOWER_SCPD_PATH[] = "/upnp/switchpower.xml";
const char UPNP_SWITCHPOWER_CONTROL_PATH[] = "/upnp/control/switchpower";
const char UPNP_SWITCHPOWER_EVENT_PATH[] = "/upnp/event/switchpower";

extern int relayState;
extern const int relayPin;

namespace {

const size_t SOAP_BODY_LIMIT = 2048;
const char SOAP_ENVELOPE_NAMESPACE[] =
	"http://schemas.xmlsoap.org/soap/envelope/";
const char SOAP_ENCODING_NAMESPACE[] =
	"http://schemas.xmlsoap.org/soap/encoding/";
const size_t GENA_CALLBACK_HOST_LIMIT = 63;
const size_t GENA_CALLBACK_PATH_LIMIT = 191;
const uint8_t GENA_CALLBACK_LIMIT = 2;
const uint32_t GENA_DEFAULT_TIMEOUT_SECONDS = 1800;
const uint32_t GENA_MAX_TIMEOUT_SECONDS = 86400;
const uint8_t GENA_SUBSCRIPTION_LIMIT = 4;

const char SWITCHPOWER_SCPD[] PROGMEM =
	"<?xml version=\"1.0\" encoding=\"utf-8\"?>"
	"<scpd xmlns=\"urn:schemas-upnp-org:service-1-0\">"
		"<specVersion><major>1</major><minor>0</minor></specVersion>"
		"<actionList>"
			"<action>"
				"<name>SetTarget</name>"
				"<argumentList>"
					"<argument>"
						"<name>newTargetValue</name>"
						"<direction>in</direction>"
						"<relatedStateVariable>Target</relatedStateVariable>"
					"</argument>"
				"</argumentList>"
			"</action>"
			"<action>"
				"<name>GetTarget</name>"
				"<argumentList>"
					"<argument>"
						"<name>RetTargetValue</name>"
						"<direction>out</direction>"
						"<relatedStateVariable>Target</relatedStateVariable>"
					"</argument>"
				"</argumentList>"
			"</action>"
			"<action>"
				"<name>GetStatus</name>"
				"<argumentList>"
					"<argument>"
						"<name>ResultStatus</name>"
						"<direction>out</direction>"
						"<relatedStateVariable>Status</relatedStateVariable>"
					"</argument>"
				"</argumentList>"
			"</action>"
		"</actionList>"
		"<serviceStateTable>"
			"<stateVariable sendEvents=\"no\">"
				"<name>Target</name>"
				"<dataType>boolean</dataType>"
				"<defaultValue>0</defaultValue>"
			"</stateVariable>"
			"<stateVariable sendEvents=\"yes\">"
				"<name>Status</name>"
				"<dataType>boolean</dataType>"
				"<defaultValue>0</defaultValue>"
			"</stateVariable>"
		"</serviceStateTable>"
	"</scpd>";

struct SoapBody {
	String data;
	bool overflow;

	SoapBody() : overflow(false) {}
};

struct GenaCallbackEndpoint {
	char host[GENA_CALLBACK_HOST_LIMIT + 1];
	uint16_t port;
	char path[GENA_CALLBACK_PATH_LIMIT + 1];
};

struct GenaSubscription {
	bool used;
	bool pending;
	bool notifying;
	bool pendingInitial;
	bool awaitingSubscribeResponse;
	bool cancelAfterInitial;
	bool pendingState;
	uint32_t generation;
	char sid[48];
	uint8_t callbackCount;
	GenaCallbackEndpoint callbacks[GENA_CALLBACK_LIMIT];
	uint32_t expiresAt;
	uint32_t retryAt;
	uint32_t nextSequence;
	uint8_t failures;
};

struct GenaNotifyTransfer {
	int8_t subscription;
	uint32_t generation;
	uint8_t callbackIndex;
	uint32_t sequence;
	GenaCallbackEndpoint callback;
	char request[768];
	size_t requestLength;
};

enum GenaDeliveryResult {
	GENA_DELIVERY_FAILED,
	GENA_DELIVERY_ACCEPTED,
	GENA_DELIVERY_INVALID_SID
};

GenaSubscription subscriptions[GENA_SUBSCRIPTION_LIMIT];
GenaNotifyTransfer notifyTransfer;
uint32_t subscriptionGeneration = 0;

bool binaryLightInitialized = false;
uint32_t dnsSDRetryAt = 0;
MDNSResponder::hMDNSService rayanLampDNSService = nullptr;
MDNSResponder::hMDNSService guidDNSService = nullptr;

char asciiLower(char value) {
	if (value >= 'A' && value <= 'Z') return value + ('a' - 'A');
	return value;
}

bool equalsIgnoreCase(const char *left, const char *right) {
	if (!left || !right) return false;
	while (*left && *right) {
		if (asciiLower(*left) != asciiLower(*right)) return false;
		++left;
		++right;
	}
	return *left == '\0' && *right == '\0';
}

bool startsWithIgnoreCase(const char *value, const char *prefix) {
	if (!value || !prefix) return false;
	while (*prefix) {
		if (!*value || asciiLower(*value) != asciiLower(*prefix)) return false;
		++value;
		++prefix;
	}
	return true;
}

char *trimASCII(char *value) {
	if (!value) return value;
	while (*value == ' ' || *value == '\t') ++value;

	char *end = value + strlen(value);
	while (end > value && (end[-1] == ' ' || end[-1] == '\t')) --end;
	*end = '\0';
	return value;
}

bool timeReached(uint32_t now, uint32_t deadline) {
	return static_cast<int32_t>(now - deadline) >= 0;
}

String authoritativeUDN() {
	const char *uuid = SSDPDevice.uuid();
	if (!uuid || !*uuid) return String();
	if (startsWithIgnoreCase(uuid, "uuid:")) return String(uuid);
	return String("uuid:") + uuid;
}

void addUPnPResponseHeaders(AsyncWebServerResponse *response) {
	if (!response) return;
	response->addHeader("EXT", "");
	response->addHeader(
		"SERVER",
		"ESP8266/1.0 UPnP/1.1 "
			FW_UPNP_SERVER_PRODUCT "/" FW_UPNP_SERVER_VERSION,
		true
	);
	response->addHeader("Cache-Control", "no-store");
}

void sendSOAPEnvelope(AsyncWebServerRequest *request, const String &body) {
	String response;
	response.reserve(body.length() + 220);
	response =
		"<?xml version=\"1.0\" encoding=\"utf-8\"?>"
		"<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
		"s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
		"<s:Body>";
	response += body;
	response += "</s:Body></s:Envelope>";

	AsyncWebServerResponse *webResponse =
		request->beginResponse(200, "text/xml; charset=\"utf-8\"", response);
	addUPnPResponseHeaders(webResponse);
	request->send(webResponse);
}

void sendSOAPFault(
	AsyncWebServerRequest *request,
	uint16_t errorCode,
	const char *description
) {
	String response;
	response.reserve(520);
	response =
		"<?xml version=\"1.0\" encoding=\"utf-8\"?>"
		"<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
		"s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
		"<s:Body><s:Fault>"
			"<faultcode>s:Client</faultcode>"
			"<faultstring>UPnPError</faultstring>"
			"<detail>"
				"<UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\">"
					"<errorCode>";
	response += String(errorCode);
	response += "</errorCode><errorDescription>";
	response += description;
	response +=
					"</errorDescription>"
				"</UPnPError>"
			"</detail>"
		"</s:Fault></s:Body></s:Envelope>";

	AsyncWebServerResponse *webResponse =
		request->beginResponse(500, "text/xml; charset=\"utf-8\"", response);
	addUPnPResponseHeaders(webResponse);
	request->send(webResponse);
}

void sendHTTPStatus(AsyncWebServerRequest *request, uint16_t status) {
	AsyncWebServerResponse *response =
		request->beginResponse(status, "text/plain", "");
	response->addHeader(
		"SERVER",
		"ESP8266/1.0 UPnP/1.1 "
			FW_UPNP_SERVER_PRODUCT "/" FW_UPNP_SERVER_VERSION,
		true
	);
	request->send(response);
}

size_t requestHeaderCount(
	AsyncWebServerRequest *request,
	const char *name
) {
	size_t count = 0;
	for (const AsyncWebHeader &header : request->getHeaders()) {
		if (header.name().equalsIgnoreCase(name)) ++count;
	}
	return count;
}

bool validSOAPContentType(AsyncWebServerRequest *request) {
	if (requestHeaderCount(request, "Content-Type") != 1) return false;
	String contentType = request->header("Content-Type");
	int cursor = 0;
	const int separator = contentType.indexOf(';');
	String mediaType = separator < 0
		? contentType
		: contentType.substring(0, separator);
	mediaType.trim();
	if (!mediaType.equalsIgnoreCase("text/xml")) return false;

	if (separator < 0) return true;
	cursor = separator + 1;
	bool sawCharset = false;
	while (cursor < static_cast<int>(contentType.length())) {
		while (
			cursor < static_cast<int>(contentType.length()) &&
			(contentType[cursor] == ' ' || contentType[cursor] == '\t')
		) {
			++cursor;
		}
		if (cursor >= static_cast<int>(contentType.length())) return false;

		const int nameStart = cursor;
		while (
			cursor < static_cast<int>(contentType.length()) &&
			contentType[cursor] != '=' &&
			contentType[cursor] != ';'
		) {
			++cursor;
		}
		if (
			cursor >= static_cast<int>(contentType.length()) ||
			contentType[cursor] != '='
		) {
			return false;
		}
		String name = contentType.substring(nameStart, cursor);
		name.trim();
		if (name.length() == 0) return false;
		++cursor;
		while (
			cursor < static_cast<int>(contentType.length()) &&
			(contentType[cursor] == ' ' || contentType[cursor] == '\t')
		) {
			++cursor;
		}
		if (cursor >= static_cast<int>(contentType.length())) return false;

		String value;
		if (contentType[cursor] == '"') {
			const int valueStart = ++cursor;
			while (
				cursor < static_cast<int>(contentType.length()) &&
				contentType[cursor] != '"'
			) {
				if (
					contentType[cursor] == '\r' ||
					contentType[cursor] == '\n'
				) {
					return false;
				}
				++cursor;
			}
			if (cursor >= static_cast<int>(contentType.length())) return false;
			value = contentType.substring(valueStart, cursor++);
			while (
				cursor < static_cast<int>(contentType.length()) &&
				(contentType[cursor] == ' ' || contentType[cursor] == '\t')
			) {
				++cursor;
			}
		} else {
			const int valueStart = cursor;
			while (
				cursor < static_cast<int>(contentType.length()) &&
				contentType[cursor] != ';'
			) {
				++cursor;
			}
			value = contentType.substring(valueStart, cursor);
			value.trim();
		}
		if (value.length() == 0) return false;

		if (name.equalsIgnoreCase("charset")) {
			if (sawCharset || !value.equalsIgnoreCase("utf-8")) return false;
			sawCharset = true;
		}
		if (cursor >= static_cast<int>(contentType.length())) break;
		if (contentType[cursor] != ';') return false;
		++cursor;
	}
	return true;
}

bool parseUPnPBoolean(String value, bool &result) {
	value.trim();
	value.toLowerCase();
	if (value == "1" || value == "true" || value == "yes") {
		result = true;
		return true;
	}
	if (value == "0" || value == "false" || value == "no") {
		result = false;
		return true;
	}
	return false;
}

bool soapActionName(AsyncWebServerRequest *request, String &action) {
	if (requestHeaderCount(request, "SOAPAction") != 1) return false;

	String header = request->header("SOAPAction");
	header.trim();
	if (
		header.length() < 3 ||
		header[0] != '"' ||
		header[header.length() - 1] != '"'
	) return false;
	header = header.substring(1, header.length() - 1);

	const String prefix = String(UPNP_SWITCHPOWER_SERVICE_URN) + "#";
	if (!header.startsWith(prefix)) return false;
	action = header.substring(prefix.length());
	if (action.length() == 0 || action.indexOf('#') >= 0) return false;
	for (size_t index = 0; index < action.length(); ++index) {
		const char value = action[index];
		const bool valid = index == 0
			? (
				(value >= 'A' && value <= 'Z') ||
				(value >= 'a' && value <= 'z') ||
				value == '_'
			)
			: (
				(value >= 'A' && value <= 'Z') ||
				(value >= 'a' && value <= 'z') ||
				(value >= '0' && value <= '9') ||
				value == '_' ||
				value == '-' ||
				value == '.'
			);
		if (!valid) return false;
	}
	return true;
}

struct XMLSpan {
	const char *data;
	uint16_t length;
};

bool spanEquals(const XMLSpan &span, const char *value) {
	const size_t length = strlen(value);
	return span.length == length && memcmp(span.data, value, length) == 0;
}

bool spansEqual(const XMLSpan &left, const XMLSpan &right) {
	return (
		left.length == right.length &&
		(left.length == 0 || memcmp(left.data, right.data, left.length) == 0)
	);
}

enum SOAPElementRole : uint8_t {
	SOAP_ROLE_ENVELOPE,
	SOAP_ROLE_HEADER,
	SOAP_ROLE_BODY,
	SOAP_ROLE_SET_TARGET,
	SOAP_ROLE_GET_TARGET,
	SOAP_ROLE_GET_STATUS,
	SOAP_ROLE_UNKNOWN_ACTION,
	SOAP_ROLE_TARGET_ARGUMENT,
	SOAP_ROLE_OPAQUE
};

struct XMLAttribute {
	XMLSpan qualifiedName;
	XMLSpan prefix;
	XMLSpan localName;
	XMLSpan value;
	bool namespaceDeclaration;
};

struct XMLNamespaceBinding {
	XMLSpan prefix;
	XMLSpan uri;
};

struct XMLOpenElement {
	XMLSpan qualifiedName;
	uint8_t namespaceBase;
	uint8_t childCount;
	SOAPElementRole role;
};

struct SOAPXMLParser {
	static const uint8_t ATTRIBUTE_LIMIT = 16;
	static const uint8_t DEPTH_LIMIT = 12;
	static const uint8_t NAMESPACE_LIMIT = 24;
	static const uint8_t ELEMENT_LIMIT = 48;

	const char *data;
	size_t length;
	size_t cursor;
	const String &expectedAction;
	XMLNamespaceBinding namespaces[NAMESPACE_LIMIT];
	XMLOpenElement elements[DEPTH_LIMIT];
	uint8_t namespaceCount;
	uint8_t depth;
	uint8_t elementCount;
	bool rootSeen;
	bool rootClosed;
	bool headerSeen;
	bool bodySeen;
	bool actionSeen;
	String targetText;

	SOAPXMLParser(const String &xml, const String &action)
		: data(xml.c_str()),
		  length(xml.length()),
		  cursor(0),
		  expectedAction(action),
		  namespaceCount(0),
		  depth(0),
		  elementCount(0),
		  rootSeen(false),
		  rootClosed(false),
		  headerSeen(false),
		  bodySeen(false),
		  actionSeen(false) {}

	bool isWhitespace(char value) const {
		return value == ' ' || value == '\t' || value == '\r' || value == '\n';
	}

	bool skipWhitespace() {
		bool skipped = false;
		while (cursor < length && isWhitespace(data[cursor])) {
			++cursor;
			skipped = true;
		}
		return skipped;
	}

	bool isNameStart(char value) const {
		return (
			(value >= 'A' && value <= 'Z') ||
			(value >= 'a' && value <= 'z') ||
			value == '_'
		);
	}

	bool isNameCharacter(char value) const {
		return (
			isNameStart(value) ||
			(value >= '0' && value <= '9') ||
			value == '-' ||
			value == '.' ||
			value == ':'
		);
	}

	bool parseName(
		XMLSpan &qualifiedName,
		XMLSpan &prefix,
		XMLSpan &localName
	) {
		if (cursor >= length || !isNameStart(data[cursor])) return false;
		const size_t start = cursor++;
		size_t colon = length;
		while (cursor < length && isNameCharacter(data[cursor])) {
			if (data[cursor] == ':') {
				if (colon != length) return false;
				colon = cursor;
			}
			++cursor;
		}
		if (cursor - start > UINT16_MAX) return false;
		qualifiedName.data = data + start;
		qualifiedName.length = static_cast<uint16_t>(cursor - start);
		if (colon == length) {
			prefix.data = data + start;
			prefix.length = 0;
			localName = qualifiedName;
		} else {
			if (colon == start || colon + 1 == cursor) return false;
			prefix.data = data + start;
			prefix.length = static_cast<uint16_t>(colon - start);
			localName.data = data + colon + 1;
			localName.length = static_cast<uint16_t>(cursor - colon - 1);
		}
		return true;
	}

	bool parseEntity(size_t &position, uint32_t &codepoint) const {
		if (position >= length || data[position] != '&') return false;
		const size_t start = ++position;
		size_t end = start;
		while (
			end < length &&
			data[end] != ';' &&
			end - start <= 10
		) {
			++end;
		}
		if (end >= length || data[end] != ';' || end == start) return false;

		XMLSpan entity = {
			data + start,
			static_cast<uint16_t>(end - start)
		};
		if (spanEquals(entity, "amp")) codepoint = '&';
		else if (spanEquals(entity, "lt")) codepoint = '<';
		else if (spanEquals(entity, "gt")) codepoint = '>';
		else if (spanEquals(entity, "apos")) codepoint = '\'';
		else if (spanEquals(entity, "quot")) codepoint = '"';
		else if (data[start] == '#') {
			bool hexadecimal = start + 1 < end &&
				(data[start + 1] == 'x' || data[start + 1] == 'X');
			size_t digit = start + (hexadecimal ? 2 : 1);
			if (digit >= end) return false;
			codepoint = 0;
			for (; digit < end; ++digit) {
				uint8_t value;
				if (data[digit] >= '0' && data[digit] <= '9') {
					value = data[digit] - '0';
				} else if (
					hexadecimal &&
					data[digit] >= 'a' &&
					data[digit] <= 'f'
				) {
					value = data[digit] - 'a' + 10;
				} else if (
					hexadecimal &&
					data[digit] >= 'A' &&
					data[digit] <= 'F'
				) {
					value = data[digit] - 'A' + 10;
				} else {
					return false;
				}
				if (codepoint > (0x10ffffU - value) / (hexadecimal ? 16 : 10)) {
					return false;
				}
				codepoint = codepoint * (hexadecimal ? 16 : 10) + value;
			}
			if (
				codepoint == 0 ||
				codepoint > 0x10ffffU ||
				(codepoint >= 0xd800U && codepoint <= 0xdfffU) ||
				(codepoint < 0x20U &&
				 codepoint != '\t' &&
				 codepoint != '\n' &&
				 codepoint != '\r')
			) {
				return false;
			}
		} else {
			return false;
		}
		position = end + 1;
		return true;
	}

	bool validText(size_t start, size_t textLength) const {
		const size_t end = start + textLength;
		for (size_t position = start; position < end;) {
			const uint8_t value = static_cast<uint8_t>(data[position]);
			if (value == '&') {
				uint32_t codepoint;
				size_t next = position;
				if (!parseEntity(next, codepoint) || next > end) return false;
				position = next;
				continue;
			}
			if (
				value == 0 ||
				(value < 0x20 && value != '\t' && value != '\n' && value != '\r')
			) {
				return false;
			}
			++position;
		}
		return true;
	}

	bool appendTargetText(size_t start, size_t textLength, bool cdata) {
		const size_t end = start + textLength;
		for (size_t position = start; position < end;) {
			uint32_t codepoint =
				static_cast<uint8_t>(data[position]);
			if (!cdata && data[position] == '&') {
				if (!parseEntity(position, codepoint) || position > end) return false;
			} else {
				++position;
			}

			if (targetText.length() >= 32) return false;
			if (codepoint <= 0x7fU) {
				targetText += static_cast<char>(codepoint);
			} else {
				// A UPnP boolean is ASCII. Retain structural validity while
				// ensuring a non-ASCII value cannot be accepted as one.
				targetText += '?';
			}
		}
		return true;
	}

	bool processText(size_t start, size_t textLength, bool cdata = false) {
		if (!cdata && !validText(start, textLength)) return false;
		if (depth == 0) {
			for (size_t index = start; index < start + textLength; ++index) {
				if (!isWhitespace(data[index])) return false;
			}
			return true;
		}

		const SOAPElementRole role = elements[depth - 1].role;
		if (role == SOAP_ROLE_TARGET_ARGUMENT) {
			return appendTargetText(start, textLength, cdata);
		}
		if (role == SOAP_ROLE_HEADER || role == SOAP_ROLE_OPAQUE) return true;
		for (size_t index = start; index < start + textLength; ++index) {
			if (!isWhitespace(data[index])) return false;
		}
		return true;
	}

	bool findSequence(const char *sequence, size_t &found) const {
		const size_t wanted = strlen(sequence);
		for (size_t index = cursor; index + wanted <= length; ++index) {
			if (memcmp(data + index, sequence, wanted) == 0) {
				found = index;
				return true;
			}
		}
		return false;
	}

	bool parseComment() {
		cursor += 4;
		size_t end;
		if (!findSequence("-->", end)) return false;
		for (size_t index = cursor; index + 1 < end; ++index) {
			if (data[index] == '-' && data[index + 1] == '-') return false;
		}
		cursor = end + 3;
		return true;
	}

	bool parseProcessingInstruction() {
		cursor += 2;
		size_t end;
		if (!findSequence("?>", end)) return false;
		cursor = end + 2;
		return true;
	}

	bool parseCDATA() {
		if (depth == 0) return false;
		cursor += 9;
		size_t end;
		if (!findSequence("]]>", end)) return false;
		if (!processText(cursor, end - cursor, true)) return false;
		cursor = end + 3;
		return true;
	}

	bool resolveNamespace(
		const XMLSpan &prefix,
		bool attribute,
		XMLSpan &uri
	) const {
		if (prefix.length == 0) {
			if (attribute) {
				uri.data = data;
				uri.length = 0;
				return true;
			}
			for (int index = namespaceCount - 1; index >= 0; --index) {
				if (namespaces[index].prefix.length == 0) {
					uri = namespaces[index].uri;
					return true;
				}
			}
			uri.data = data;
			uri.length = 0;
			return true;
		}
		if (spanEquals(prefix, "xml")) {
			static const char XML_NAMESPACE[] =
				"http://www.w3.org/XML/1998/namespace";
			uri.data = XML_NAMESPACE;
			uri.length = sizeof(XML_NAMESPACE) - 1;
			return true;
		}
		for (int index = namespaceCount - 1; index >= 0; --index) {
			if (spansEqual(namespaces[index].prefix, prefix)) {
				uri = namespaces[index].uri;
				return uri.length > 0;
			}
		}
		return false;
	}

	bool inspectElement(
		const XMLSpan &localName,
		const XMLSpan &uri,
		XMLAttribute *attributes,
		uint8_t attributeCount,
		SOAPElementRole &role
	) {
		uint8_t nonNamespaceAttributes = 0;
		uint8_t encodingStyleCount = 0;
		for (uint8_t index = 0; index < attributeCount; ++index) {
			if (attributes[index].namespaceDeclaration) continue;
			++nonNamespaceAttributes;
			XMLSpan attributeURI;
			if (!resolveNamespace(attributes[index].prefix, true, attributeURI)) {
				return false;
			}
			for (uint8_t other = 0; other < index; ++other) {
				if (attributes[other].namespaceDeclaration) continue;
				XMLSpan otherURI;
				if (
					!resolveNamespace(attributes[other].prefix, true, otherURI)
				) {
					return false;
				}
				if (
					spansEqual(attributeURI, otherURI) &&
					spansEqual(
						attributes[index].localName,
						attributes[other].localName
					)
				) {
					return false;
				}
			}
			if (
				spanEquals(attributes[index].localName, "encodingStyle") &&
				spanEquals(attributeURI, SOAP_ENVELOPE_NAMESPACE)
			) {
				++encodingStyleCount;
				if (
					!spanEquals(
						attributes[index].value,
						SOAP_ENCODING_NAMESPACE
					)
				) {
					return false;
				}
			}
		}

		if (depth == 0) {
			if (
				rootSeen ||
				rootClosed ||
				!spanEquals(localName, "Envelope") ||
				!spanEquals(uri, SOAP_ENVELOPE_NAMESPACE) ||
				encodingStyleCount != 1
			) {
				return false;
			}
			rootSeen = true;
			role = SOAP_ROLE_ENVELOPE;
			return true;
		}

		XMLOpenElement &parent = elements[depth - 1];
		if (parent.childCount == UINT8_MAX) return false;
		++parent.childCount;

		if (parent.role == SOAP_ROLE_ENVELOPE) {
			if (
				spanEquals(localName, "Header") &&
				spanEquals(uri, SOAP_ENVELOPE_NAMESPACE)
			) {
				if (headerSeen || bodySeen) return false;
				headerSeen = true;
				role = SOAP_ROLE_HEADER;
				return true;
			}
			if (
				spanEquals(localName, "Body") &&
				spanEquals(uri, SOAP_ENVELOPE_NAMESPACE)
			) {
				if (bodySeen) return false;
				bodySeen = true;
				role = SOAP_ROLE_BODY;
				return true;
			}
			return false;
		}

		if (parent.role == SOAP_ROLE_BODY) {
			if (
				parent.childCount != 1 ||
				actionSeen ||
				!spanEquals(uri, UPNP_SWITCHPOWER_SERVICE_URN) ||
				localName.length != expectedAction.length() ||
				memcmp(
					localName.data,
					expectedAction.c_str(),
					localName.length
				) != 0
			) {
				return false;
			}
			actionSeen = true;
			if (expectedAction == "SetTarget") role = SOAP_ROLE_SET_TARGET;
			else if (expectedAction == "GetTarget") role = SOAP_ROLE_GET_TARGET;
			else if (expectedAction == "GetStatus") role = SOAP_ROLE_GET_STATUS;
			else role = SOAP_ROLE_UNKNOWN_ACTION;
			return true;
		}

		if (parent.role == SOAP_ROLE_SET_TARGET) {
			if (
				parent.childCount != 1 ||
				!spanEquals(localName, "newTargetValue") ||
				!(
					uri.length == 0 ||
					spanEquals(uri, UPNP_SWITCHPOWER_SERVICE_URN)
				) ||
				nonNamespaceAttributes != 0
			) {
				return false;
			}
			role = SOAP_ROLE_TARGET_ARGUMENT;
			return true;
		}

		if (
			parent.role == SOAP_ROLE_GET_TARGET ||
			parent.role == SOAP_ROLE_GET_STATUS ||
			parent.role == SOAP_ROLE_TARGET_ARGUMENT
		) {
			return false;
		}

		role = SOAP_ROLE_OPAQUE;
		return true;
	}

	bool finishElement(SOAPElementRole role, uint8_t childCount) {
		if (role == SOAP_ROLE_ENVELOPE) {
			if (!bodySeen) return false;
			rootClosed = true;
		} else if (role == SOAP_ROLE_BODY) {
			if (!actionSeen || childCount != 1) return false;
		} else if (role == SOAP_ROLE_SET_TARGET) {
			if (childCount != 1) return false;
		} else if (
			role == SOAP_ROLE_GET_TARGET ||
			role == SOAP_ROLE_GET_STATUS
		) {
			if (childCount != 0) return false;
		} else if (
			role == SOAP_ROLE_TARGET_ARGUMENT &&
			childCount != 0
		) {
			return false;
		}
		return true;
	}

	bool parseStartElement() {
		++cursor;
		XMLSpan qualifiedName;
		XMLSpan prefix;
		XMLSpan localName;
		if (!parseName(qualifiedName, prefix, localName)) return false;

		XMLAttribute attributes[ATTRIBUTE_LIMIT];
		uint8_t attributeCount = 0;
		bool selfClosing = false;
		bool tagClosed = false;
		bool separated = skipWhitespace();
		while (cursor < length) {
			if (data[cursor] == '>') {
				++cursor;
				tagClosed = true;
				break;
			}
			if (
				data[cursor] == '/' &&
				cursor + 1 < length &&
				data[cursor + 1] == '>'
			) {
				cursor += 2;
				selfClosing = true;
				tagClosed = true;
				break;
			}
			if (!separated || attributeCount >= ATTRIBUTE_LIMIT) return false;

			XMLAttribute &attribute = attributes[attributeCount];
			if (
				!parseName(
					attribute.qualifiedName,
					attribute.prefix,
					attribute.localName
				)
			) {
				return false;
			}
			for (uint8_t index = 0; index < attributeCount; ++index) {
				if (
					spansEqual(
						attributes[index].qualifiedName,
						attribute.qualifiedName
					)
				) {
					return false;
				}
			}
			skipWhitespace();
			if (cursor >= length || data[cursor++] != '=') return false;
			skipWhitespace();
			if (
				cursor >= length ||
				(data[cursor] != '"' && data[cursor] != '\'')
			) {
				return false;
			}
			const char quote = data[cursor++];
			const size_t valueStart = cursor;
			while (
				cursor < length &&
				data[cursor] != quote &&
				data[cursor] != '<'
			) {
				++cursor;
			}
			if (cursor >= length || data[cursor] != quote) return false;
			attribute.value.data = data + valueStart;
			attribute.value.length =
				static_cast<uint16_t>(cursor - valueStart);
			if (!validText(valueStart, cursor - valueStart)) return false;
			++cursor;

			attribute.namespaceDeclaration =
				(
					attribute.prefix.length == 0 &&
					spanEquals(attribute.localName, "xmlns")
				) ||
				spanEquals(attribute.prefix, "xmlns");
			++attributeCount;
			separated = skipWhitespace();
		}
		if (
			!tagClosed ||
			cursor > length ||
			elementCount >= ELEMENT_LIMIT ||
			depth >= DEPTH_LIMIT ||
			rootClosed
		) {
			return false;
		}
		++elementCount;

		const uint8_t namespaceBase = namespaceCount;
		for (uint8_t index = 0; index < attributeCount; ++index) {
			if (!attributes[index].namespaceDeclaration) continue;
			if (namespaceCount >= NAMESPACE_LIMIT) return false;

			XMLSpan declaredPrefix;
			if (
				attributes[index].prefix.length == 0 &&
				spanEquals(attributes[index].localName, "xmlns")
			) {
				declaredPrefix.data = data;
				declaredPrefix.length = 0;
			} else {
				declaredPrefix = attributes[index].localName;
				if (
					spanEquals(declaredPrefix, "xmlns") ||
					attributes[index].value.length == 0
				) {
					return false;
				}
			}
			if (spanEquals(declaredPrefix, "xml")) {
				if (
					!spanEquals(
						attributes[index].value,
						"http://www.w3.org/XML/1998/namespace"
					)
				) {
					return false;
				}
			} else if (spanEquals(declaredPrefix, "xmlns")) {
				return false;
			}
			for (
				uint16_t offset = 0;
				offset < attributes[index].value.length;
				++offset
			) {
				if (attributes[index].value.data[offset] == '&') return false;
			}
			namespaces[namespaceCount].prefix = declaredPrefix;
			namespaces[namespaceCount].uri = attributes[index].value;
			++namespaceCount;
		}

		XMLSpan uri;
		if (
			spanEquals(prefix, "xmlns") ||
			!resolveNamespace(prefix, false, uri)
		) {
			namespaceCount = namespaceBase;
			return false;
		}

		SOAPElementRole role;
		if (
			!inspectElement(
				localName,
				uri,
				attributes,
				attributeCount,
				role
			)
		) {
			namespaceCount = namespaceBase;
			return false;
		}

		XMLOpenElement element = {
			qualifiedName,
			namespaceBase,
			0,
			role
		};
		if (selfClosing) {
			const bool valid = finishElement(role, 0);
			namespaceCount = namespaceBase;
			return valid;
		}
		elements[depth++] = element;
		return true;
	}

	bool parseEndElement() {
		cursor += 2;
		if (depth == 0) return false;
		XMLSpan qualifiedName;
		XMLSpan prefix;
		XMLSpan localName;
		if (!parseName(qualifiedName, prefix, localName)) return false;
		skipWhitespace();
		if (cursor >= length || data[cursor++] != '>') return false;

		XMLOpenElement &element = elements[depth - 1];
		if (!spansEqual(qualifiedName, element.qualifiedName)) return false;
		if (!finishElement(element.role, element.childCount)) return false;
		namespaceCount = element.namespaceBase;
		--depth;
		return true;
	}

	bool parse(bool &target) {
		if (
			length >= 3 &&
			static_cast<uint8_t>(data[0]) == 0xef &&
			static_cast<uint8_t>(data[1]) == 0xbb &&
			static_cast<uint8_t>(data[2]) == 0xbf
		) {
			cursor = 3;
		}

		while (cursor < length) {
			if (data[cursor] != '<') {
				const size_t start = cursor;
				while (cursor < length && data[cursor] != '<') ++cursor;
				if (!processText(start, cursor - start)) return false;
				continue;
			}
			if (
				cursor + 4 <= length &&
				memcmp(data + cursor, "<!--", 4) == 0
			) {
				if (!parseComment()) return false;
			} else if (
				cursor + 9 <= length &&
				memcmp(data + cursor, "<![CDATA[", 9) == 0
			) {
				if (!parseCDATA()) return false;
			} else if (
				cursor + 2 <= length &&
				data[cursor + 1] == '?'
			) {
				if (!parseProcessingInstruction()) return false;
			} else if (
				cursor + 2 <= length &&
				data[cursor + 1] == '!'
			) {
				// SOAP control requests never need a DTD or external entity.
				return false;
			} else if (
				cursor + 2 <= length &&
				data[cursor + 1] == '/'
			) {
				if (!parseEndElement()) return false;
			} else {
				if (!parseStartElement()) return false;
			}
		}
		if (
			depth != 0 ||
			!rootSeen ||
			!rootClosed ||
			!bodySeen ||
			!actionSeen
		) {
			return false;
		}
		if (expectedAction == "SetTarget") {
			return parseUPnPBoolean(targetText, target);
		}
		return true;
	}
};

bool parseSOAPStructure(
	const String &xml,
	const String &action,
	bool &target
) {
	SOAPXMLParser *parser =
		new (std::nothrow) SOAPXMLParser(xml, action);
	if (!parser) return false;
	const bool valid = parser->parse(target);
	delete parser;
	return valid;
}

void handleSOAPControl(
	AsyncWebServerRequest *request,
	const String &action,
	bool target
) {
	if (action == "SetTarget") {
		setLampState(target);
		sendSOAPEnvelope(
			request,
			String("<u:SetTargetResponse xmlns:u=\"") +
				UPNP_SWITCHPOWER_SERVICE_URN +
				"\"></u:SetTargetResponse>"
		);
		return;
	}

	if (action == "GetTarget") {
		String body =
			String("<u:GetTargetResponse xmlns:u=\"") +
			UPNP_SWITCHPOWER_SERVICE_URN +
			"\"><RetTargetValue>";
		body += relayState ? "1" : "0";
		body += "</RetTargetValue></u:GetTargetResponse>";
		sendSOAPEnvelope(request, body);
		return;
	}

	if (action == "GetStatus") {
		String body =
			String("<u:GetStatusResponse xmlns:u=\"") +
			UPNP_SWITCHPOWER_SERVICE_URN +
			"\"><ResultStatus>";
		body += relayState ? "1" : "0";
		body += "</ResultStatus></u:GetStatusResponse>";
		sendSOAPEnvelope(request, body);
		return;
	}

	sendSOAPFault(request, 401, "Invalid Action");
}

void collectSOAPBody(
	AsyncWebServerRequest *request,
	uint8_t *data,
	size_t length,
	size_t index,
	size_t total
) {
	SoapBody *body = static_cast<SoapBody *>(request->_tempObject);
	if (index == 0) {
		body = new (std::nothrow) SoapBody();
		request->_tempObject = body;
		if (!body) return;
		request->onDisconnect([request]() {
			SoapBody *pending = static_cast<SoapBody *>(request->_tempObject);
			request->_tempObject = nullptr;
			delete pending;
		});
		if (total > SOAP_BODY_LIMIT || !body->data.reserve(total + 1)) {
			body->overflow = true;
		}
	}
	if (!body || body->overflow) return;

	if (
		index != body->data.length() ||
		length > SOAP_BODY_LIMIT ||
		index > SOAP_BODY_LIMIT - length
	) {
		body->overflow = true;
		return;
	}
	for (size_t offset = 0; offset < length; ++offset) {
		body->data += static_cast<char>(data[offset]);
	}
}

void finishSOAPRequest(AsyncWebServerRequest *request) {
	SoapBody *body = static_cast<SoapBody *>(request->_tempObject);
	request->_tempObject = nullptr;

	if (!validSOAPContentType(request)) {
		delete body;
		sendHTTPStatus(request, 415);
		return;
	}

	if (!body) {
		sendSOAPFault(request, 402, "Invalid Args");
		return;
	}

	const bool invalid = body->overflow || body->data.length() == 0;
	if (invalid) {
		delete body;
		sendSOAPFault(request, 402, "Invalid Args");
		return;
	}

	String action;
	if (!soapActionName(request, action)) {
		delete body;
		sendSOAPFault(request, 401, "Invalid Action");
		return;
	}

	bool target = false;
	if (!parseSOAPStructure(body->data, action, target)) {
		delete body;
		sendSOAPFault(request, 402, "Invalid Args");
		return;
	}

	handleSOAPControl(request, action, target);
	delete body;
}

void clearSubscription(uint8_t index) {
	if (index >= GENA_SUBSCRIPTION_LIMIT) return;
	memset(&subscriptions[index], 0, sizeof(subscriptions[index]));
}

uint32_t nextSubscriptionGeneration() {
	++subscriptionGeneration;
	if (subscriptionGeneration == 0) ++subscriptionGeneration;
	return subscriptionGeneration;
}

int findSubscription(const char *sid) {
	if (!sid || !*sid) return -1;
	const uint32_t now = millis();
	for (uint8_t index = 0; index < GENA_SUBSCRIPTION_LIMIT; ++index) {
		if (
			subscriptions[index].used &&
			timeReached(now, subscriptions[index].expiresAt)
		) {
			clearSubscription(index);
			continue;
		}
		if (
			subscriptions[index].used &&
			strcmp(subscriptions[index].sid, sid) == 0
		) {
			return index;
		}
	}
	return -1;
}

int findFreeSubscription() {
	const uint32_t now = millis();
	for (uint8_t index = 0; index < GENA_SUBSCRIPTION_LIMIT; ++index) {
		if (
			subscriptions[index].used &&
			timeReached(now, subscriptions[index].expiresAt)
		) {
			clearSubscription(index);
		}
		if (!subscriptions[index].used) return index;
	}
	return -1;
}

void makeSubscriptionSID(char *target, size_t capacity) {
	uint32_t a = os_random() ^ ESP.getChipId() ^ micros();
	uint32_t b = os_random() ^ ESP.getCycleCount();
	uint32_t c = os_random() ^ millis();
	uint32_t d = os_random() ^ (a << 7);

	snprintf(
		target,
		capacity,
		"uuid:%08lx-%04x-4%03x-%04x-%04x%08lx",
		static_cast<unsigned long>(a),
		static_cast<unsigned int>((b >> 16) & 0xffff),
		static_cast<unsigned int>(b & 0x0fff),
		static_cast<unsigned int>((c & 0x3fff) | 0x8000),
		static_cast<unsigned int>((d >> 16) & 0xffff),
		static_cast<unsigned long>((d & 0xffff) ^ c)
	);
}

uint32_t parseTimeoutSeconds(const char *value, bool &valid) {
	valid = true;
	if (!value || !*value) return GENA_DEFAULT_TIMEOUT_SECONDS;
	if (strncmp(value, "Second-", 7) != 0) {
		valid = false;
		return 0;
	}

	value += 7;
	if (strcmp(value, "infinite") == 0) return GENA_MAX_TIMEOUT_SECONDS;
	if (!*value) {
		valid = false;
		return 0;
	}

	uint32_t seconds = 0;
	while (*value) {
		if (*value < '0' || *value > '9') {
			valid = false;
			return 0;
		}
		const uint8_t digit = *value - '0';
		if (seconds > (GENA_MAX_TIMEOUT_SECONDS - digit) / 10) {
			seconds = GENA_MAX_TIMEOUT_SECONDS;
			while (*++value) {
				if (*value < '0' || *value > '9') valid = false;
			}
			return valid ? seconds : 0;
		}
		seconds = seconds * 10 + digit;
		++value;
	}
	if (seconds == 0) {
		valid = false;
		return 0;
	}
	if (seconds > GENA_MAX_TIMEOUT_SECONDS) seconds = GENA_MAX_TIMEOUT_SECONDS;
	return seconds;
}

bool validHostCharacter(char value) {
	return (
		(value >= 'a' && value <= 'z') ||
		(value >= 'A' && value <= 'Z') ||
		(value >= '0' && value <= '9') ||
		value == '-' ||
		value == '.'
	);
}

bool parseCallbackURL(
	char *header,
	char *host,
	uint16_t &port,
	char *path
) {
	char *value = trimASCII(header);
	if (!value || *value != '<') return false;
	char *close = strchr(value + 1, '>');
	if (!close) return false;
	*close = '\0';

	char *url = value + 1;
	if (!startsWithIgnoreCase(url, "http://")) return false;
	url += 7;
	if (!*url) return false;

	char *pathStart = strchr(url, '/');
	char *authorityEnd = pathStart ? pathStart : url + strlen(url);
	if (authorityEnd == url) return false;

	char *colon = nullptr;
	for (char *cursor = url; cursor < authorityEnd; ++cursor) {
		if (*cursor == '@' || *cursor == '[' || *cursor == ']') return false;
		if (*cursor == ':') colon = cursor;
	}

	char *hostEnd = colon ? colon : authorityEnd;
	const size_t hostLength = hostEnd - url;
	if (hostLength == 0 || hostLength > GENA_CALLBACK_HOST_LIMIT) return false;
	for (size_t index = 0; index < hostLength; ++index) {
		if (!validHostCharacter(url[index])) return false;
	}
	memcpy(host, url, hostLength);
	host[hostLength] = '\0';

	port = 80;
	if (colon) {
		if (colon + 1 == authorityEnd) return false;
		uint32_t parsedPort = 0;
		for (char *cursor = colon + 1; cursor < authorityEnd; ++cursor) {
			if (*cursor < '0' || *cursor > '9') return false;
			parsedPort = parsedPort * 10 + (*cursor - '0');
			if (parsedPort > 65535) return false;
		}
		if (parsedPort == 0) return false;
		port = static_cast<uint16_t>(parsedPort);
	}

	if (!pathStart) {
		strcpy(path, "/");
		return true;
	}

	const size_t pathLength = strlen(pathStart);
	if (pathLength == 0 || pathLength > GENA_CALLBACK_PATH_LIMIT) return false;
	for (size_t index = 0; index < pathLength; ++index) {
		const uint8_t byte = static_cast<uint8_t>(pathStart[index]);
		if (byte <= 0x20 || byte == 0x7f || pathStart[index] == '#') return false;
	}
	memcpy(path, pathStart, pathLength + 1);
	return true;
}

bool parseCallbackList(
	char *header,
	GenaCallbackEndpoint *endpoints,
	uint8_t &count
) {
	count = 0;
	if (!header || !endpoints) return false;

	char *cursor = header;
	while (true) {
		cursor = trimASCII(cursor);
		if (!cursor || !*cursor) break;
		if (count >= GENA_CALLBACK_LIMIT || *cursor != '<') return false;

		char *close = strchr(cursor + 1, '>');
		if (!close) return false;
		char *next = close + 1;

		GenaCallbackEndpoint &endpoint = endpoints[count];
		if (
			!parseCallbackURL(
				cursor,
				endpoint.host,
				endpoint.port,
				endpoint.path
			)
		) {
			return false;
		}

		++count;
		cursor = next;
	}

	return count > 0;
}

struct GenaRequestHeader {
	bool present;
	bool valid;
	String value;

	GenaRequestHeader() : present(false), valid(true) {}
};

GenaRequestHeader readGENAHeader(
	AsyncWebServerRequest *request,
	const char *name,
	size_t maximumLength
) {
	GenaRequestHeader result;
	if (!request || !name) {
		result.valid = false;
		return result;
	}

	for (const AsyncWebHeader &header : request->getHeaders()) {
		if (!equalsIgnoreCase(header.name().c_str(), name)) continue;
		if (result.present) {
			result.valid = false;
			continue;
		}

		result.present = true;
		if (header.value().length() > maximumLength) {
			result.valid = false;
			continue;
		}
		result.value = header.value();
		if (
			header.value().length() != 0 &&
			result.value.length() != header.value().length()
		) {
			result.valid = false;
			continue;
		}
		result.value.trim();
	}
	return result;
}

bool sendGENAResponse(
	AsyncWebServerRequest *request,
	uint16_t status,
	const char *sid = nullptr,
	uint32_t timeoutSeconds = 0,
	bool includeAllow = false
) {
	if (!request) return false;
	AsyncWebServerResponse *response =
		request->beginResponse(status, "text/plain; charset=utf-8", "");
	if (!response) return false;

	response->addHeader(
		"SERVER",
		"ESP8266/1.0 UPnP/1.1 "
			FW_UPNP_SERVER_PRODUCT "/" FW_UPNP_SERVER_VERSION,
		true
	);
	response->addHeader("Cache-Control", "no-store");
	if (sid) response->addHeader("SID", sid);
	if (sid && timeoutSeconds) {
		char timeout[48];
		snprintf(
			timeout,
			sizeof(timeout),
			"Second-%lu",
			static_cast<unsigned long>(timeoutSeconds)
		);
		response->addHeader("TIMEOUT", timeout);
	}
	if (includeAllow) {
		response->addHeader("Allow", "SUBSCRIBE, UNSUBSCRIBE");
	}
	request->send(response);
	return true;
}

void armInitialEventAfterSubscribeResponse(
	AsyncWebServerRequest *request,
	uint8_t index,
	uint32_t generation
) {
	request->onDisconnect([request, index, generation]() {
		if (index >= GENA_SUBSCRIPTION_LIMIT) return;
		GenaSubscription &subscription = subscriptions[index];
		if (
			!subscription.used ||
			subscription.generation != generation ||
			!subscription.pendingInitial ||
			!subscription.awaitingSubscribeResponse
		) {
			return;
		}

		AsyncClient *client = request->client();
		AsyncWebServerResponse *response = request->getResponse();
		const bool responseCompleted =
			client &&
			client->getCloseError() == ERR_OK &&
			response &&
			response->code() == 200 &&
			response->_finished() &&
			!response->_failed();

		if (!responseCompleted) {
			// The control point cannot correlate an event without the SID.
			clearSubscription(index);
			return;
		}

		// AsyncWebServer calls this after its response has completed and it has
		// initiated the Connection: close FIN, satisfying UDA section 4.1.1.
		subscription.awaitingSubscribeResponse = false;
		subscription.pendingState = relayState != LOW;
		subscription.pending = true;
	});
}

void handleGENASubscribe(AsyncWebServerRequest *request) {
	GenaRequestHeader sid = readGENAHeader(request, "SID", 63);
	GenaRequestHeader callback = readGENAHeader(request, "CALLBACK", 599);
	GenaRequestHeader nt = readGENAHeader(request, "NT", 47);
	GenaRequestHeader timeout = readGENAHeader(request, "TIMEOUT", 47);

	if (sid.present) {
		if (!sid.valid || sid.value.length() == 0) {
			sendGENAResponse(request, 412);
			return;
		}
		if (callback.present || nt.present) {
			sendGENAResponse(request, 400);
			return;
		}
		if (timeout.present && !timeout.valid) {
			sendGENAResponse(request, 400);
			return;
		}

		const int index = findSubscription(sid.value.c_str());
		if (index < 0 || subscriptions[index].cancelAfterInitial) {
			sendGENAResponse(request, 412);
			return;
		}

		bool timeoutValid;
		const uint32_t seconds = parseTimeoutSeconds(
			timeout.present ? timeout.value.c_str() : nullptr,
			timeoutValid
		);
		if (!timeoutValid || (timeout.present && timeout.value.length() == 0)) {
			sendGENAResponse(request, 400);
			return;
		}

		subscriptions[index].expiresAt = millis() + seconds * 1000UL;
		sendGENAResponse(request, 200, subscriptions[index].sid, seconds);
		return;
	}

	if (
		!callback.present ||
		!callback.valid ||
		callback.value.length() == 0 ||
		!nt.present ||
		!nt.valid ||
		strcmp(nt.value.c_str(), "upnp:event") != 0
	) {
		sendGENAResponse(request, 412);
		return;
	}
	if (timeout.present && !timeout.valid) {
		sendGENAResponse(request, 400);
		return;
	}

	bool timeoutValid;
	const uint32_t seconds = parseTimeoutSeconds(
		timeout.present ? timeout.value.c_str() : nullptr,
		timeoutValid
	);
	if (!timeoutValid || (timeout.present && timeout.value.length() == 0)) {
		sendGENAResponse(request, 400);
		return;
	}

	GenaCallbackEndpoint *callbacks =
		new (std::nothrow) GenaCallbackEndpoint[GENA_CALLBACK_LIMIT];
	if (!callbacks) {
		sendGENAResponse(request, 503);
		return;
	}
	memset(
		callbacks,
		0,
		sizeof(GenaCallbackEndpoint) * GENA_CALLBACK_LIMIT
	);
	uint8_t callbackCount = 0;
	if (
		!parseCallbackList(
			callback.value.begin(),
			callbacks,
			callbackCount
		)
	) {
		delete[] callbacks;
		sendGENAResponse(request, 412);
		return;
	}

	const int index = findFreeSubscription();
	if (index < 0) {
		delete[] callbacks;
		sendGENAResponse(request, 503);
		return;
	}

	GenaSubscription &subscription = subscriptions[index];
	memset(&subscription, 0, sizeof(subscription));
	subscription.used = true;
	subscription.pendingInitial = true;
	subscription.awaitingSubscribeResponse = true;
	subscription.pendingState = relayState != LOW;
	subscription.generation = nextSubscriptionGeneration();
	subscription.callbackCount = callbackCount;
	memcpy(
		subscription.callbacks,
		callbacks,
		sizeof(GenaCallbackEndpoint) * GENA_CALLBACK_LIMIT
	);
	delete[] callbacks;
	subscription.expiresAt = millis() + seconds * 1000UL;
	makeSubscriptionSID(subscription.sid, sizeof(subscription.sid));

	const uint32_t generation = subscription.generation;
	armInitialEventAfterSubscribeResponse(request, index, generation);
	if (!sendGENAResponse(request, 200, subscription.sid, seconds)) {
		clearSubscription(index);
	}
}

void handleGENAUnsubscribe(AsyncWebServerRequest *request) {
	GenaRequestHeader sid = readGENAHeader(request, "SID", 63);
	GenaRequestHeader callback = readGENAHeader(request, "CALLBACK", 599);
	GenaRequestHeader nt = readGENAHeader(request, "NT", 47);
	GenaRequestHeader timeout = readGENAHeader(request, "TIMEOUT", 47);

	if (callback.present || nt.present || timeout.present) {
		sendGENAResponse(request, 400);
		return;
	}
	if (!sid.present || !sid.valid || sid.value.length() == 0) {
		sendGENAResponse(request, 412);
		return;
	}

	const int index = findSubscription(sid.value.c_str());
	if (index < 0) {
		sendGENAResponse(request, 412);
		return;
	}

	if (subscriptions[index].pendingInitial) {
		// The initial event is mandatory even when UNSUBSCRIBE races it.
		subscriptions[index].cancelAfterInitial = true;
	}
	else {
		clearSubscription(index);
	}
	sendGENAResponse(request, 200);
}

void handleGENARequest(AsyncWebServerRequest *request) {
	GenaRequestHeader host = readGENAHeader(request, "HOST", 255);
	if (
		request->version() != 1 ||
		!host.present ||
		!host.valid ||
		host.value.length() == 0
	) {
		sendGENAResponse(request, 400);
		return;
	}

	if (request->method() == AsyncWebRequestMethod::HTTP_SUBSCRIBE) {
		handleGENASubscribe(request);
		return;
	}
	if (request->method() == AsyncWebRequestMethod::HTTP_UNSUBSCRIBE) {
		handleGENAUnsubscribe(request);
		return;
	}
	sendGENAResponse(request, 405, nullptr, 0, true);
}


void completeNotifyTransfer(bool delivered) {
	if (notifyTransfer.subscription < 0) return;
	const uint8_t index = notifyTransfer.subscription;
	if (index < GENA_SUBSCRIPTION_LIMIT) {
		GenaSubscription &subscription = subscriptions[index];
		if (
			subscription.used &&
			subscription.generation == notifyTransfer.generation
		) {
			subscription.notifying = false;
			const bool wasInitial = subscription.pendingInitial;
			// A GENA event key belongs to an event attempt, not its HTTP
			// acknowledgement. A lost 200 response must not make the next
			// state change reuse the same SEQ.
			subscription.pendingInitial = false;
			subscription.nextSequence =
				notifyTransfer.sequence == 0xffffffffUL
					? 1
					: notifyTransfer.sequence + 1;

			if (delivered) {
				subscription.failures = 0;
			}
			else {
				if (subscription.failures < 0xff) ++subscription.failures;
				subscription.retryAt = 0;
				// UDA 1.0 section 4.2.1 says to abandon this message when
				// delivery fails, retain the subscription, and try future
				// events until expiry. Retrying this same SEQ can duplicate an
				// event whose HTTP 200 response was merely lost.
			}
			if (wasInitial && subscription.cancelAfterInitial) {
				clearSubscription(index);
			}
		}
	}
	notifyTransfer.subscription = -1;
	notifyTransfer.generation = 0;
	notifyTransfer.callbackIndex = 0;
}

bool buildNotifyRequest(uint8_t index, uint8_t callbackIndex) {
	GenaSubscription &subscription = subscriptions[index];
	if (callbackIndex >= subscription.callbackCount) return false;
	notifyTransfer.callback = subscription.callbacks[callbackIndex];
	const GenaCallbackEndpoint &callback = notifyTransfer.callback;
	const bool state = subscription.pendingState;
	const uint32_t sequence = subscription.nextSequence;

	const char *format =
		"NOTIFY %s HTTP/1.1\r\n"
		"HOST: %s:%u\r\n"
		"CONTENT-TYPE: text/xml; charset=\"utf-8\"\r\n"
		"NT: upnp:event\r\n"
		"NTS: upnp:propchange\r\n"
		"SID: %s\r\n"
		"SEQ: %lu\r\n"
		"CONTENT-LENGTH: %u\r\n"
		"CONNECTION: close\r\n"
		"\r\n"
		"%s";

	char body[224];
	const int bodyLength = snprintf(
		body,
		sizeof(body),
		"<?xml version=\"1.0\" encoding=\"utf-8\"?>"
		"<e:propertyset xmlns:e=\"urn:schemas-upnp-org:event-1-0\">"
			"<e:property><Status>%u</Status></e:property>"
		"</e:propertyset>",
		state ? 1 : 0
	);
	if (bodyLength <= 0 || static_cast<size_t>(bodyLength) >= sizeof(body)) return false;

	const int requestLength = snprintf(
		notifyTransfer.request,
		sizeof(notifyTransfer.request),
		format,
		callback.path,
		callback.host,
		callback.port,
		subscription.sid,
		static_cast<unsigned long>(sequence),
		static_cast<unsigned int>(bodyLength),
		body
	);
	if (
		requestLength <= 0 ||
		static_cast<size_t>(requestLength) >= sizeof(notifyTransfer.request)
	) {
		return false;
	}

	notifyTransfer.subscription = index;
	notifyTransfer.generation = subscription.generation;
	notifyTransfer.callbackIndex = callbackIndex;
	notifyTransfer.sequence = sequence;
	notifyTransfer.requestLength = requestLength;
	return true;
}

GenaDeliveryResult sendBuiltNotify() {
	const GenaCallbackEndpoint &callback = notifyTransfer.callback;
	IPAddress address;
	if (
		!address.fromString(callback.host) &&
		!WiFi.hostByName(callback.host, address, 750)
	) {
		return GENA_DELIVERY_FAILED;
	}

	WiFiClient client;
	client.setTimeout(750);
	if (!client.connect(address, callback.port)) return GENA_DELIVERY_FAILED;

	client.setNoDelay(true);
	client.setSync(true);
	if (
		client.write(
			reinterpret_cast<const uint8_t *>(notifyTransfer.request),
			notifyTransfer.requestLength
		) != notifyTransfer.requestLength
	) {
		client.stop(100);
		return GENA_DELIVERY_FAILED;
	}

	char responseLine[40];
	size_t responseLength = 0;
	responseLine[0] = '\0';
	bool complete = false;
	const uint32_t deadline = millis() + 1000UL;
	while (!timeReached(millis(), deadline)) {
		while (client.available() > 0) {
			const int value = client.read();
			if (value < 0) break;
			if (responseLength + 1 >= sizeof(responseLine)) {
				complete = true;
				break;
			}
			responseLine[responseLength++] = static_cast<char>(value);
			responseLine[responseLength] = '\0';
			if (
				responseLength >= 2 &&
				responseLine[responseLength - 2] == '\r' &&
				responseLine[responseLength - 1] == '\n'
			) {
				complete = true;
				break;
			}
		}
		if (complete || (!client.connected() && client.available() == 0)) break;
		delay(1);
	}

	client.stop(100);
	if (
		startsWithIgnoreCase(responseLine, "HTTP/1.1 200 ") ||
		startsWithIgnoreCase(responseLine, "HTTP/1.0 200 ")
	) {
		return GENA_DELIVERY_ACCEPTED;
	}
	if (
		startsWithIgnoreCase(responseLine, "HTTP/1.1 412 ") ||
		startsWithIgnoreCase(responseLine, "HTTP/1.0 412 ")
	) {
		return GENA_DELIVERY_INVALID_SID;
	}
	return GENA_DELIVERY_FAILED;
}

void beginPendingNotify(uint8_t index) {
	if (index >= GENA_SUBSCRIPTION_LIMIT) return;
	GenaSubscription &subscription = subscriptions[index];
	if (!subscription.used) return;

	subscription.pending = false;
	subscription.notifying = true;
	const uint32_t generation = subscription.generation;
	notifyTransfer.subscription = index;
	notifyTransfer.generation = generation;
	notifyTransfer.sequence = subscription.nextSequence;

	bool delivered = false;
	for (
		uint8_t callbackIndex = 0;
		callbackIndex < subscription.callbackCount;
		++callbackIndex
	) {
		if (
			!subscription.used ||
			subscription.generation != generation
		) {
			break;
		}
		if (!buildNotifyRequest(index, callbackIndex)) continue;
		const GenaDeliveryResult result = sendBuiltNotify();
		if (result == GENA_DELIVERY_INVALID_SID) {
			// UDA 1.0 requires the service to terminate a SID when the
			// subscriber explicitly rejects it as unknown.
			clearSubscription(index);
			break;
		}
		if (result == GENA_DELIVERY_ACCEPTED) {
			delivered = true;
			break;
		}
	}

	completeNotifyTransfer(delivered);
}

void expireSubscriptions() {
	const uint32_t now = millis();
	for (uint8_t index = 0; index < GENA_SUBSCRIPTION_LIMIT; ++index) {
		if (
			subscriptions[index].used &&
			timeReached(now, subscriptions[index].expiresAt)
		) {
			clearSubscription(index);
		}
	}
}

bool addDiscoveryTXT(
	MDNSResponder::hMDNSService service,
	const String &udn
) {
	if (!service) return false;
	// ESP8266mDNS prepends each entry. Add these in reverse so txtvers is
	// first on the wire, as recommended by RFC 6763 section 6.7.
	return (
		MDNS.addServiceTxt(service, "service", UPNP_SWITCHPOWER_SERVICE_URN) &&
		MDNS.addServiceTxt(service, "device", UPNP_BINARYLIGHT_DEVICE_URN) &&
		MDNS.addServiceTxt(service, "path", "/" FW_UPNP_SCHEMA_PATH) &&
		MDNS.addServiceTxt(service, "udn", udn.c_str()) &&
		MDNS.addServiceTxt(service, "txtvers", "1")
	);
}

} // namespace

bool setLampState(bool state) {
	const int requested = state ? HIGH : LOW;
	if (relayState == requested) return false;
	relayState = requested;
	digitalWrite(relayPin, relayState);
	if (buzzerEnabled()) lampCue.queue(state ? LampCue::Kind::On : LampCue::Kind::Off, millis());
	UPnPBinaryLight_onStateChanged(state);
	return true;
}

void UPnPBinaryLight_onStateChanged(bool state) {
	expireSubscriptions();
	for (uint8_t index = 0; index < GENA_SUBSCRIPTION_LIMIT; ++index) {
		GenaSubscription &subscription = subscriptions[index];
		if (!subscription.used) continue;
		subscription.pendingState = state;
		if (!subscription.awaitingSubscribeResponse) {
			subscription.pending = true;
		}
	}
}

void advertiseUPnPDNSSD() {
	if (rayanLampDNSService && guidDNSService) {
		dnsSDRetryAt = 0;
		return;
	}

	const uint32_t now = millis();
	if (dnsSDRetryAt != 0 && !timeReached(now, dnsSDRetryAt)) return;

	// Avoid allocating and freeing the 41-byte UDN String on every firmware
	// loop once both records exist or while a retry is cooling down.
	const String udn = authoritativeUDN();
	if (udn.length() <= 5) return;

	dnsSDRetryAt = now + 5000UL;

	if (!rayanLampDNSService) {
		MDNSResponder::hMDNSService service = MDNS.addService(
			FW_PRODUCT_NAME,
			FW_PRODUCT_ID,
			"tcp",
			HTTP_Port
		);
		if (service && addDiscoveryTXT(service, udn)) {
			rayanLampDNSService = service;
		}
		else if (service) {
			MDNS.removeService(service);
		}
	}

	if (!guidDNSService) {
		const char *uuidName = udn.c_str() + 5;
		MDNSResponder::hMDNSService service = MDNS.addService(
			uuidName,
			"guid",
			"tcp",
			HTTP_Port
		);
		if (service && addDiscoveryTXT(service, udn)) {
			guidDNSService = service;
		}
		else if (service) {
			MDNS.removeService(service);
		}
	}

	if (rayanLampDNSService && guidDNSService) dnsSDRetryAt = 0;
}

void initUPnPBinaryLight() {
	if (binaryLightInitialized) return;
	binaryLightInitialized = true;

	memset(subscriptions, 0, sizeof(subscriptions));
	memset(&notifyTransfer, 0, sizeof(notifyTransfer));
	notifyTransfer.subscription = -1;

	if (server) {
		server->on(
			UPNP_SWITCHPOWER_SCPD_PATH,
			HTTP_GET,
			[](AsyncWebServerRequest *request) {
				AsyncWebServerResponse *response = request->beginResponse_P(
					200,
					"text/xml; charset=\"utf-8\"",
					SWITCHPOWER_SCPD
				);
				response->addHeader("Cache-Control", "max-age=86400");
				response->addHeader(
					"SERVER",
					"ESP8266/1.0 UPnP/1.1 "
						FW_UPNP_SERVER_PRODUCT "/" FW_UPNP_SERVER_VERSION,
					true
				);
				if (request->hasHeader("Accept-Language")) {
					response->addHeader("Content-Language", "en");
				}
				request->send(response);
			}
		);

		server->on(
			UPNP_SWITCHPOWER_CONTROL_PATH,
			HTTP_POST,
			finishSOAPRequest,
			nullptr,
			collectSOAPBody
		);

		server->on(
			UPNP_SWITCHPOWER_EVENT_PATH,
			HTTP_ANY,
			handleGENARequest
		);
	}

	advertiseUPnPDNSSD();
}

void UPnPBinaryLight_Service() {
	advertiseUPnPDNSSD();

	expireSubscriptions();

	const uint32_t now = millis();
	for (uint8_t index = 0; index < GENA_SUBSCRIPTION_LIMIT; ++index) {
		GenaSubscription &subscription = subscriptions[index];
		if (
			subscription.used &&
			subscription.pending &&
			!subscription.notifying &&
			(
				subscription.retryAt == 0 ||
				timeReached(now, subscription.retryAt)
			)
		) {
			subscription.retryAt = 0;
			beginPendingNotify(index);
			break;
		}
	}
}
