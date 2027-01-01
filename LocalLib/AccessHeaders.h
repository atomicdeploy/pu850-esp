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
