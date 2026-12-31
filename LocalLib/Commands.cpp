#include "../ASA0002E.h"
#include "Commands.h"
#include "Shell.h"

// Define the array of device parameters
const DeviceParameter DeviceParameters[] =
{
	{
		.name = "Hostname",
		.type = TYPE_STRING,

		.get = [](ShellSession& session, C8* args) -> U8 {
			AssignResult(session, args, WiFi.hostname().c_str());
			return OK_;
		},

		.set = [](ShellSession&, const C8* args) -> U8 {
			bool success = isValidHostName(args) && WiFi.hostname(args);
			if (success) {
				copyFixedText(
					flashSettings.hostname,
					sizeof(flashSettings.hostname),
					reinterpret_cast<const U8 *>(args),
					strlen(args)
				);
				applyHostname();
			}
			return success ? OK_ : NotOK_;
		},
	},

	{
		.name = "WiFi_Mode",
		.type = TYPE_INT,

		.get = [](ShellSession& session, C8* args) -> U8 {
			AssignResult(session, args, String((U8) WiFi.getMode()).c_str());
			return OK_;
		},

		.set = [](ShellSession&, const C8* args) -> U8 {
			S32 num;
			bool success = NumberFromString(args, &num);
			if (success && (success = WiFi.mode((WiFiMode_t) num))) {
				// U8 wifi_mode = wifi_get_opmode();
			}
			flashSettings.net_flags = getNetFlags();
			return success ? OK_ : NotOK_;
		},
	},

	{
		.name = "Station_SSID",
		.type = TYPE_STRING,

		.get = [](ShellSession& session, C8* args) -> U8 {
			struct station_config config = {};
			if (!wifi_station_get_config(&config)) {
				AssignResult(session, args, "");
				return NotOK_;
			}
			const String ssid = stringFromFixedText(
				config.ssid,
				sizeof(config.ssid)
			);
			AssignResult(session, args, ssid.c_str());
			return OK_;
		},

		.set = [](ShellSession&, const C8* args) -> U8 {
			struct station_config config = {};
			size_t length = 0;
			bool success =
				wifi_station_get_config(&config) &&
				copyArgumentToFixedBuffer(
					config.ssid,
					sizeof(config.ssid),
					args,
					LAMP_SSID_MAX_LENGTH,
					&length
				);
			if (success && (success = wifi_station_set_config_current(&config))) {
				copyFixedText(
					flashSettings.sta_ssid,
					sizeof(flashSettings.sta_ssid),
					config.ssid,
					sizeof(config.ssid),
					length
				);
			}
			return success ? OK_ : NotOK_;
		},
	},

	{
		.name = "Station_Password",
		.type = TYPE_STRING,

		.get = [](ShellSession& session, C8* args) -> U8 {
			struct station_config config = {};
			if (!wifi_station_get_config(&config)) {
				AssignResult(session, args, "");
				return NotOK_;
			}
#if FW_EXPOSE_WIFI_CREDENTIALS
			const String password = stringFromFixedText(
				config.password,
				sizeof(config.password)
			);
			AssignResult(session, args, password.c_str());
#else
			AssignResult(session, args, "(redacted)");
#endif
			return OK_;
		},

		.set = [](ShellSession&, const C8* args) -> U8 {
			struct station_config config = {};
			size_t length = 0;
			bool success =
				wifi_station_get_config(&config) &&
				copyArgumentToFixedBuffer(
					config.password,
					sizeof(config.password),
					args,
					LAMP_PASSWORD_MAX_LENGTH,
					&length
				);
			if (success && (success = wifi_station_set_config_current(&config))) {
				copyFixedText(
					flashSettings.sta_password,
					sizeof(flashSettings.sta_password),
					config.password,
					sizeof(config.password),
					length
				);
			}
			return success ? OK_ : NotOK_;
		},
	},

	{
		.name = "AP_SSID",
		.type = TYPE_STRING,

		.get = [](ShellSession& session, C8* args) -> U8 {
			struct softap_config config = {};
			if (!wifi_softap_get_config(&config)) {
				AssignResult(session, args, "");
				return NotOK_;
			}
			const size_t length =
				config.ssid_len <= sizeof(config.ssid)
					? config.ssid_len
					: sizeof(config.ssid);
			const String ssid = stringFromFixedText(
				config.ssid,
				sizeof(config.ssid),
				length
			);
			AssignResult(session, args, ssid.c_str());
			return OK_;
		},

		.set = [](ShellSession&, const C8* args) -> U8 {
			struct softap_config config = {};
			size_t length = 0;
			bool success =
				wifi_softap_get_config(&config) &&
				copyArgumentToFixedBuffer(
					config.ssid,
					sizeof(config.ssid),
					args,
					LAMP_SSID_MAX_LENGTH,
					&length
				) &&
				length != 0;
			config.ssid_len = static_cast<uint8_t>(length);
			if (success && (success = wifi_softap_set_config_current(&config))) {
				copyFixedText(
					flashSettings.ap_ssid,
					sizeof(flashSettings.ap_ssid),
					config.ssid,
					sizeof(config.ssid),
					length
				);
			}
			return success ? OK_ : NotOK_;
		},
	},

	{
		.name = "AP_Password",
		.type = TYPE_STRING,

		.get = [](ShellSession& session, C8* args) -> U8 {
			struct softap_config config = {};
			if (!wifi_softap_get_config(&config)) {
				AssignResult(session, args, "");
				return NotOK_;
			}
#if FW_EXPOSE_WIFI_CREDENTIALS
			const String password = stringFromFixedText(
				config.password,
				sizeof(config.password)
			);
			AssignResult(session, args, password.c_str());
#else
			AssignResult(session, args, "(redacted)");
#endif
			return OK_;
		},

		.set = [](ShellSession&, const C8* args) -> U8 {
			struct softap_config config = {};
			size_t length = 0;
			bool success =
				wifi_softap_get_config(&config) &&
				copyArgumentToFixedBuffer(
					config.password,
					sizeof(config.password),
					args,
					LAMP_PASSWORD_MAX_LENGTH,
					&length
				);
			if (success && (success = wifi_softap_set_config_current(&config))) {
				copyFixedText(
					flashSettings.ap_password,
					sizeof(flashSettings.ap_password),
					config.password,
					sizeof(config.password),
					length
				);
			}
			return success ? OK_ : NotOK_;
		},
	},

	/*
	{
		.name = "AP_IP",
		.type = TYPE_STRING,

		.get = [](ShellSession& session, C8* args) -> U8 {
			struct ip_info info;
			bool success = wifi_get_ip_info(SOFTAP_IF, &info);
			const C8* ip = reinterpret_cast<const char*>(&info.ip.addr);
			AssignResult(session, args, ip);
			return success ? OK_ : NotOK_;
		},

		.set = [](ShellSession&, const C8* args) -> U8 {
			struct ip_info info;
			bool success = wifi_get_ip_info(SOFTAP_IF, &info);
			ip_addr_t ip;
			ip.addr = ipaddr_addr(args);
			info.ip = ip;
			if (success) success = wifi_set_ip_info(SOFTAP_IF, &info);
			return success ? OK_ : NotOK_;
		},
	},

	{
		.name = "AP_Gateway",
		.type = TYPE_STRING,

		.get = [](ShellSession& session, C8* args) -> U8 {
			struct ip_info info;
			bool success = wifi_get_ip_info(SOFTAP_IF, &info);
			const C8* gateway = reinterpret_cast<const char*>(&info.gw.addr);
			AssignResult(session, args, gateway);
			return success ? OK_ : NotOK_;
		},

		.set = [](ShellSession&, const C8* args) -> U8 {
			struct ip_info info;
			bool success = wifi_get_ip_info(SOFTAP_IF, &info);
			ip_addr_t gateway;
			gateway.addr = ipaddr_addr(args);
			info.gw = gateway;
			if (success) success = wifi_set_ip_info(SOFTAP_IF, &info);
			return success ? OK_ : NotOK_;
		},
	},

	{
		.name = "AP_Subnet",
		.type = TYPE_STRING,

		.get = [](ShellSession& session, C8* args) -> U8 {
			struct ip_info info;
			bool success = wifi_get_ip_info(SOFTAP_IF, &info);
			const C8* subnet = reinterpret_cast<const char*>(&info.netmask.addr);
			AssignResult(session, args, subnet);
			return success ? OK_ : NotOK_;
		},

		.set = [](ShellSession&, const C8* args) -> U8 {
			struct ip_info info;
			bool success = wifi_get_ip_info(SOFTAP_IF, &info);
			ip_addr_t subnet;
			subnet.addr = ipaddr_addr(args);
			info.netmask = subnet;
			if (success) success = wifi_set_ip_info(SOFTAP_IF, &info);
			return success ? OK_ : NotOK_;
		},
	},
	*/

	// ─────────────────────────────────────────────────────────────────────────

	{
		.name = "Uptime",
		.type = TYPE_STRING | FLAG_READONLY,

		.get = [](ShellSession& session, C8* args) -> U8 {
			AssignResult(session, args, getFormattedUptime(millis() / 1000).c_str());
			return OK_;
		},
	},

	{
		.name = "Firmware_Hash",
		.type = TYPE_STRING | FLAG_READONLY,

		.get = [](ShellSession& session, C8* args) -> U8 {
			AssignResult(session, args, ESP.getSketchMD5().c_str());
			return OK_;
		},
	},

	{
		.name = "Build_Date",
		.type = TYPE_STRING | FLAG_READONLY,

		.get = [](ShellSession& session, C8* args) -> U8 {
			AssignResult(session, args, __DATE__ " " __TIME__);
			return OK_;
		},
	},


	{
		.name = "Lamp",
		.type = TYPE_STRING,

		.get = [](ShellSession& session, C8* args) -> U8 {
			C8 status[10];

			if (relayState) strcpy(status, "ON");
			else strcpy(status, "OFF");

			AssignResult(session, args, status);
			return OK_;
		},

		.set = [](ShellSession& session, const C8* args) -> U8 {

			if (strcasecmp(args, "ON") == 0)
			{
				if (setLampState(true)) {
					String_NewLine_ToShell(session, "Lamp is now ON");
				}

				return OK_;
			}

			if (strcasecmp(args, "OFF") == 0)
			{

				if (setLampState(false)) {
					String_NewLine_ToShell(session, "Lamp is now OFF");
				}


				return OK_;
			}

			return NotOK_;
		},
	},


};

// Map of command-function pairs
const CommandEntry commandMap[] = {
    {"buzzer", [](ShellSession& session, const C8* args) {
        if (*args) {
            if (session.transport != ShellTransport_Serial ||
                (strcmp(args,"on") && strcmp(args,"off")) ||
                !configureBuzzer(!strcmp(args,"on"))) {
                String_NewLine_ToShell(session, "Use UART: buzzer on|off");
                return;
            }
        }
        String_NewLine_ToShell(session, buzzerEnabled() ? "ON" : "OFF");
    }},
	{"echo",    [](ShellSession& session, const C8* args) -> void { String_NewLine_ToShell(session, args); }},
	// {"strlen",  [](ShellSession& session, const C8* args) -> void { String_Num_NewLine_ToShell(session, "Length = ", strlen(args)); }},

	{"save",    [](ShellSession& session, const C8*) -> void { String_NewLine_ToShell(session, Settings_Write() ? "Saved" : "Failed"); }},
	{"restore", [](ShellSession& session, const C8*) -> void { String_NewLine_ToShell(session, Settings_Read()  ? "OK" : (settingsError == 1 ? "Empty data" : (settingsError == 2 ? "CRC Mismatch" : "Unknown Error"))); }},
	{"connect", [](ShellSession&, const C8*) -> void { WiFi_Setup(); }},

	{"reboot",  [](ShellSession& session, const C8*) -> void {
		ShellClearScreen(session);
		String_NewLine_ToShell(session, "\e[1;33m" "Rebooting..." "\e[0m");
		ShellExit(session);
		ESP.restart();
	}},

	{"status",  [](ShellSession& session, const C8*) -> void {
		station_status_t status = wifi_station_get_connect_status();

		switch (status) {
			case STATION_IDLE:           String_NewLine_ToShell(session, "Station Idle");           break;
			case STATION_CONNECTING:     String_NewLine_ToShell(session, "Station Connecting");     break;
			case STATION_WRONG_PASSWORD: String_NewLine_ToShell(session, "Station Wrong Password"); break;
			case STATION_NO_AP_FOUND:    String_NewLine_ToShell(session, "Station No AP Found");    break;
			case STATION_CONNECT_FAIL:   String_NewLine_ToShell(session, "Station Connect Fail");   break;
			case STATION_GOT_IP:         String_NewLine_ToShell(session, "Station Got IP");         break;
			default:                     String_NewLine_ToShell(session, "Unknown Status");         break;
		}
	}},
};


// Define the number of parameters
const U8 numParameters = count_of(DeviceParameters);

// Function to get the device parameter ID by name
U8 getDeviceParameterIdByName(const C8* paramName) {
	for (U8 i = 0; i < numParameters; i++) {
		if ( CompStr(DeviceParameters[i].name, paramName) == OK_ ) {
			return i;
		}
	}

	return 0xff; // Parameter name not found
}
