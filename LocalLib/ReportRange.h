#pragma once

// PU paper commands use unsigned decimal arguments, including a full 32-bit
// packed range. String.toInt() accepts trailing junk and overflows signed long.
inline bool paperNumber(const String &text, uint32_t &out) {
	if (!text.length() || text.length() > 10) return false;
	out = 0;
	for (size_t i = 0; i < text.length(); ++i) {
		const char c = text[i];
		if (c < '0' || c > '9') return false;
		const uint32_t digit = c - '0';
		if (out > (UINT32_MAX - digit) / 10) return false;
		out = out * 10 + digit;
	}
	return true;
}

struct ReportRange {
	uint16_t from = 0, to = 0;

	bool read(AsyncWebServerRequest *request) {
		if (request->params() == 1) {
			const auto *param = request->getParam(size_t(0));
			uint32_t packed;
			if (!param || param->isFile() || param->name() != "parm" ||
			    !paperNumber(param->value(), packed)) return false;
			from = packed & 0xffff;
			to = packed >> 16;
			return valid(from) && valid(to) && from <= to;
		}

		if (request->params() != 6) return false;
		const char *names[] = {"fromYear", "fromMonth", "fromDay", "toYear", "toMonth", "toDay"};
		uint32_t fields[6]{};
		for (size_t i = 0; i < 6; ++i) {
			const auto *param = request->getParam(i);
			if (!param || param->isFile()) return false;
			size_t j = 0;
			while (j < 6 && param->name() != names[j]) ++j;
			if (j == 6 || fields[j] || !paperNumber(param->value(), fields[j]) || !fields[j])
				return false;
		}
		return pack(fields, from) && pack(fields + 3, to) && from <= to;
	}

private:
	static bool valid(uint16_t date) {
		const uint8_t month = (date >> 5) & 15, day = date & 31;
		// The PU calendar decides whether Esfand has a leap day.
		return month >= 1 && month <= 12 && day >= 1 && day <= (month <= 6 ? 31 : 30);
	}

	static bool pack(const uint32_t *parts, uint16_t &out) {
		if (parts[0] < 1380 || parts[0] > 1507 || parts[1] > 12 || parts[2] > 31)
			return false;
		out = ((parts[0] - 1380) << 9) | (parts[1] << 5) | parts[2];
		return valid(out);
	}
};
