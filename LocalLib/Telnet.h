#pragma once

#include "../ASA0002E.h"
#include <ESP8266WiFi.h>

#define ESP8266WEBSERVER_H
#include <ESPTelnet.h>
#include <EscapeCodes.h>

#define TELNET_SE   0xF0
#define TELNET_SB   0xFA
#define TELNET_WILL 0xFB
#define TELNET_WONT 0xFC
#define TELNET_DO   0xFD
#define TELNET_DONT 0xFE
#define TELNET_IAC  0xFF

#define TELNET_OPTION_ECHO 0x01
#define TELNET_OPTION_SGA  0x03

enum TelnetInputState : U8 {
	TelnetState_Data = 0,
	TelnetState_IAC,
	TelnetState_Option,
	TelnetState_Subnegotiation,
	TelnetState_SubnegotiationIAC,
};

bool Telnet_Initialized = false;
U16 Telnet_Port = 23;
ESPTelnet telnet;
EscapeCodes ansi;

TelnetInputState telnetInputState = TelnetState_Data;
U8 telnetNegotiationCommand = 0;
bool telnetGreetingPending = false;

void TelnetProcessByte(U8 ch);
void TelnetResetParser();
