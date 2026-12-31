#pragma once

inline bool trustedOrigin(AsyncWebServerRequest *request) {
	unsigned origins = 0, authorizations = 0, cookies = 0;
	for (const auto &header : request->getHeaders()) {
		if (header.name().equalsIgnoreCase("Origin")) {
			if (++origins > 1 || request->host().isEmpty() ||
			    !header.value().equalsIgnoreCase(String("http://") + request->host())) return false;
		}
		if (header.name().equalsIgnoreCase("Sec-Fetch-Site") &&
		    header.value() != "same-origin" && header.value() != "none") return false;
		if (header.name().equalsIgnoreCase("Authorization") && ++authorizations > 1) return false;
		if (header.name().equalsIgnoreCase("Cookie") && ++cookies > 1) return false;
	}
	return true;
}

// File upload callbacks can run before server middleware. Enforce the
// transfer credential on the request itself, including every upload chunk.
inline bool allowsFirmwareTransfer(AsyncWebServerRequest *request, const char *configuredToken) {
	if (!trustedOrigin(request)) return false;
	const size_t length = strlen(configuredToken);
	if (!length)
		return request->method() == HTTP_GET && request->url() == "/update/info";

	const String &value = request->header("Authorization");
	if (value.length() != 7 + length || !value.startsWith("Bearer ")) return false;
	unsigned difference = 0;
	for (size_t i = 0; i < length; ++i)
		difference |= static_cast<uint8_t>(value[i + 7] ^ configuredToken[i]);
	return difference == 0;
}
