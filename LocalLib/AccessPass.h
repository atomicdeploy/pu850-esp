#pragma once

// The PU returns a 16-bit status. Do not truncate it to an 8-bit success code.
// Keep the password out of both the debug trace and the shared TX buffer.
U16 CheckAccessPass_PU(const C8 *password)
{
	const size_t length = strlen(password);
	if (!length || length > FCSTS_ || WaitForSerialProcessing() == NotOK_)
		return result_Fail;

	eResponseCode = result_Undefined;
	eResponsePrefix = ESP_Prefix_GetStr;
	eResponseSuffix = ESP_Suffix_AccessPass;
	Serial_Write(SOH);
	Serial_Write(ESP_Prefix_GetStr);
	Serial_Write(ESP_Suffix_AccessPass);
	for (size_t i = 0; i < length; ++i) Serial_Write(password[i]);
	if (length < FCSTS_) Serial_Write(Null_);
	Serial_Write(EOT);

	const U32 started = millis();
	while ((eResponseCode == result_Undefined || eResponseCode == result_Processing) &&
	       (U32)(millis() - started) < validTimeOut_)
		SerialPortReceiveProcess();

	return eResponseCode;
}
