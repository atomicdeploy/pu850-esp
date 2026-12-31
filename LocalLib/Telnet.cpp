#include "Telnet.h"
#include "Shell.h"
#include <ESP8266mDNS.h>

static void TelnetSendNegotiation(U8 command, U8 option)
{
	const U8 data[] = {TELNET_IAC, command, option};
	telnet.write(data, sizeof(data));
}

static void TelnetNegotiate(U8 command, U8 option)
{
	switch (command) {
		case TELNET_DO:
			if (option == TELNET_OPTION_ECHO || option == TELNET_OPTION_SGA)
				TelnetSendNegotiation(TELNET_WILL, option);
			else
				TelnetSendNegotiation(TELNET_WONT, option);
			break;

		case TELNET_DONT:
			if (option == TELNET_OPTION_ECHO || option == TELNET_OPTION_SGA)
				TelnetSendNegotiation(TELNET_WONT, option);
			break;

		case TELNET_WILL:
			if (option == TELNET_OPTION_SGA)
				TelnetSendNegotiation(TELNET_DO, option);
			else
				TelnetSendNegotiation(TELNET_DONT, option);
			break;

		case TELNET_WONT:
			if (option == TELNET_OPTION_SGA)
				TelnetSendNegotiation(TELNET_DONT, option);
			break;
	}
}

static size_t TelnetShellWrite(void *, const U8 *data, size_t size)
{
	if (!telnet.isConnected() || data == nullptr || size == 0)
		return 0;

	return telnet.write(data, size);
}

static void TelnetShellClose(void *)
{
	if (telnet.isConnected())
		telnet.disconnectClient(true);
	else
		ShellDisconnect(TelnetShellSession);
}

void TelnetResetParser()
{
	telnetInputState = TelnetState_Data;
	telnetNegotiationCommand = 0;
}

static void TelnetSendGreeting()
{
	if (!telnetGreetingPending || !telnet.isConnected())
		return;

	telnetGreetingPending = false;
	// Server-side echo and character-at-a-time operation.
	TelnetSendNegotiation(TELNET_WILL, TELNET_OPTION_ECHO);
	TelnetSendNegotiation(TELNET_WILL, TELNET_OPTION_SGA);
	TelnetSendNegotiation(TELNET_DO, TELNET_OPTION_SGA);

	ShellClearScreen(TelnetShellSession);
	String_ToShell(
		TelnetShellSession,
		ansi.setFG(ANSI_BRIGHT_GREEN).c_str()
	);

	const String welcome =
		"Welcome " + telnet.getIP() + " to " + WiFi.hostname() + "!";
	String_NewLine_ToShell(TelnetShellSession, welcome.c_str());
	String_ToShell(TelnetShellSession, ansi.reset().c_str());
	ShellNewPrompt(TelnetShellSession, false);
}

void onTelnetConnect(String)
{
	TelnetResetParser();
	ShellInitialize(
		TelnetShellSession,
		ShellTransport_Telnet,
		TelnetShellWrite,
		TelnetShellClose
	);

	// ESPTelnet drains its receive buffer for 50 ms after the connect callback.
	// Sending a prompt from this callback invites fast clients to answer before
	// that drain and silently lose their first command. Defer all visible output
	// until Telnet_Service() regains control after telnet.loop().
	telnetGreetingPending = true;
}

void onTelnetDisconnect(String)
{
	telnetGreetingPending = false;
	TelnetResetParser();
	ShellDisconnect(TelnetShellSession);
}

void onTelnetReconnect(String ip)
{
	onTelnetConnect(ip);
}

void onTelnetConnectionAttempt(String)
{
}

void onTelnetInput(String input)
{
	const size_t length = input.length();

	for (size_t i = 0; i < length; ++i)
		TelnetProcessByte(static_cast<U8>(input[i]));
}

void TelnetProcessByte(U8 ch)
{
	switch (telnetInputState) {
		case TelnetState_Data:
			if (ch == TELNET_IAC) {
				telnetInputState = TelnetState_IAC;
			} else {
				ShellService(TelnetShellSession, ch);
			}
			break;

		case TelnetState_IAC:
			switch (ch) {
				case TELNET_IAC:
					ShellService(TelnetShellSession, ch);
					telnetInputState = TelnetState_Data;
					break;

				case TELNET_DO:
				case TELNET_DONT:
				case TELNET_WILL:
				case TELNET_WONT:
					telnetNegotiationCommand = ch;
					telnetInputState = TelnetState_Option;
					break;

				case TELNET_SB:
					telnetInputState = TelnetState_Subnegotiation;
					break;

				default:
					// Ignore simple Telnet commands such as NOP and GA.
					telnetInputState = TelnetState_Data;
					break;
			}
			break;

		case TelnetState_Option:
			TelnetNegotiate(telnetNegotiationCommand, ch);
			telnetNegotiationCommand = 0;
			telnetInputState = TelnetState_Data;
			break;

		case TelnetState_Subnegotiation:
			if (ch == TELNET_IAC)
				telnetInputState = TelnetState_SubnegotiationIAC;
			break;

		case TelnetState_SubnegotiationIAC:
			if (ch == TELNET_SE)
				telnetInputState = TelnetState_Data;
			else
				telnetInputState = TelnetState_Subnegotiation;
			break;
	}
}

bool Telnet_Setup()
{
	telnet.onConnect(onTelnetConnect);
	telnet.onConnectionAttempt(onTelnetConnectionAttempt);
	telnet.onReconnect(onTelnetReconnect);
	telnet.onDisconnect(onTelnetDisconnect);
	telnet.onInputReceived(onTelnetInput);
	telnet.setLineMode(false);

	return telnet.begin(Telnet_Port);
}

void Telnet_End()
{
	if (Telnet_Initialized)
		telnet.stop();

	Telnet_Initialized = false;
	telnetGreetingPending = false;
	TelnetResetParser();
	ShellDisconnect(TelnetShellSession);
	MDNS.removeService("telnet");
}

void Telnet_Service()
{
	const bool networkAvailable =
		WiFi.status() == WL_CONNECTED || WiFi.softAPIP().isSet();

	if (!networkAvailable) {
		if (Telnet_Initialized)
			Telnet_End();
		return;
	}

	if (!Telnet_Initialized) {
		Telnet_Initialized = Telnet_Setup();

		if (Telnet_Initialized)
			MDNS.addService("telnet", "tcp", Telnet_Port);

		return;
	}

	telnet.loop();
	TelnetSendGreeting();
}
