#pragma once

// Macro to test if a character is a hexadecimal character (0-9, a-f, A-F)
#define is_hex_char(c) (is_between(c, '0', '9') || is_between(c, 'a', 'f') || is_between(c, 'A', 'F'))

/**
 * @brief Converts an array of bytes to a string that represents the hexadecimal values.
 *
 * @param hexArray The array of bytes.
 * @param length The length of the array.
 * @return The string representation of the hexadecimal values.
 */
String convertToHexString(const C8* hexArray, U16 length) {
	String hexString = "";
	hexString.reserve(length * 2);
	for (size_t i = 0; i < length; i++) {
		const auto value = static_cast<uint8_t>(hexArray[i]);
		if (value < 0x10) hexString += '0';
		hexString += String(value, HEX);
	}
	return hexString;
}

/**
 * @brief Decodes a session token into exactly TOKEN_LENGTH / 2 bytes.
 *
 * @param hexString The hexadecimal string to parse.
 * @param output The output byte array where the parsed values will be stored.
 * @return True if the parsing is successful, false otherwise.
 */
bool parseHexString(const String& hexString, C8* output) {
	const size_t length = hexString.length();

	if (length != TOKEN_LENGTH) return false;

	char byteValue[3]{};

	for (size_t i = 0; i < length; i += 2) {
		byteValue[0] = hexString[i];
		byteValue[1] = hexString[i + 1];

		if (!is_hex_char(byteValue[0]) || !is_hex_char(byteValue[1]))
			return false;

		output[i / 2] = strtol(byteValue, nullptr, 16);
	}

	return true;
}
