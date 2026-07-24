#ifndef RAYANLAMP_UPNP_BINARY_LIGHT_H
#define RAYANLAMP_UPNP_BINARY_LIGHT_H

#include <Arduino.h>

/*
 * UPnP BinaryLight:1 / SwitchPower:1 public contract.
 *
 * GENA SUBSCRIBE and UNSUBSCRIBE share the normal HTTP listener. The build
 * pins a minimally extended ESPAsyncWebServer so HTTP, SOAP, eventing, and the
 * configured HTTP port remain one coherent service without starving Telnet.
 */
extern const char UPNP_BINARYLIGHT_DEVICE_URN[];
extern const char UPNP_SWITCHPOWER_SERVICE_URN[];
extern const char UPNP_SWITCHPOWER_SERVICE_ID[];

extern const char UPNP_SWITCHPOWER_SCPD_PATH[];
extern const char UPNP_SWITCHPOWER_CONTROL_PATH[];
extern const char UPNP_SWITCHPOWER_EVENT_PATH[];

void initUPnPBinaryLight();
void UPnPBinaryLight_Service();
void UPnPBinaryLight_onStateChanged(bool state);

// Returns true only when the physical lamp state actually changed.
bool setLampState(bool state);

// Adds _rayanlamp._tcp and the UUID-named _guid._tcp alias.
void advertiseUPnPDNSSD();

#endif
