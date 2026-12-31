#pragma once

#include <Arduino.h>
#include <stdint.h>

#if __has_include("~local.h")
#include "~local.h"
#endif

/*
 * Optional, ignored secret definitions. Keep bearer tokens out of command
 * lines, process listings, build logs, and CI metadata.
 */
#if __has_include("~secrets.h")
#include "~secrets.h"
#endif

/*
 * Unlike the shared PU850 firmware, this downstream implements the complete
 * BinaryLight SwitchPower SOAP/GENA service and may therefore advertise it.
 */
#ifndef FW_UPNP_SERVICE_TYPE
#define FW_UPNP_SERVICE_TYPE "urn:schemas-upnp-org:service:SwitchPower:1"
#endif

#include "ProductConfig.h"

using C8 = char;
using U8 = uint8_t;
using S8 = int8_t;
using U16 = uint16_t;
using S16 = int16_t;
using U32 = uint32_t;
using S32 = int32_t;

constexpr bool NotOK_ = false;
constexpr bool OK_ = true;
constexpr C8 Null_ = '\0';
constexpr U32 ErrorNum_ = UINT32_MAX;

// Retained network-state values are part of the diagnostics surface, not the
// removed PU850 serial protocol.
constexpr U8 NetStatus_UnDefined_ = 0;
constexpr U8 NetStatus_OK_ = 1;
constexpr U8 NetStatus_Disconnected_ = 2;
constexpr U8 NetStatus_Connecting_ = 3;
constexpr U8 NetStatus_NotFound_ = 4;
constexpr U8 NetStatus_WrongPassword_ = 5;
constexpr U8 NetStatus_ConnectFail_ = 6;
constexpr U8 NetStatus_Idle_ = 7;

// ESP8266 SDK buffers can contain a full 32-byte SSID without a trailing NUL
// and a 64-byte PSK. Keep one extra byte in our persisted representation so
// every value is safe to use as a C string after it has been length-bounded.
constexpr size_t LAMP_HOSTNAME_CAPACITY = 25;
constexpr size_t LAMP_SSID_CAPACITY = 33;
constexpr size_t LAMP_PASSWORD_CAPACITY = 65;
constexpr size_t LAMP_SSID_MAX_LENGTH = LAMP_SSID_CAPACITY - 1;
constexpr size_t LAMP_PASSWORD_MAX_LENGTH = LAMP_PASSWORD_CAPACITY - 1;
constexpr uint32_t LAMP_SERIAL_BAUD = 115200;

#define SetBit(value, bit) ((value) |= (1U << (bit)))
#define ClearBit(value, bit) ((value) &= ~(1U << (bit)))
#define BitIsSet(value, bit) (((value) & (1U << (bit))) != 0)

#ifndef BUILD_USERNAME
#define BUILD_USERNAME "Unknown"
#endif

#ifndef BUILD_HOSTNAME
#define BUILD_HOSTNAME "Unknown"
#endif
