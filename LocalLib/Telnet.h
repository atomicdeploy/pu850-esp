#pragma once

#include "../ASA0002E.h"
#include <ESP8266WiFi.h>
#include <EscapeCodes.h>

extern EscapeCodes ansi;

bool Telnet_Setup();
void Telnet_End();
void Telnet_Service();
void TelnetBroadcastLine(const char *line);
