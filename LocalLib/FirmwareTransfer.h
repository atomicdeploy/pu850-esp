#pragma once

#include <ESPAsyncWebServer.h>

/**
 * Checks the independent transfer policy and sends a 401 response on denial.
 */
bool FirmwareTransferAuthorize(AsyncWebServerRequest* request);

/**
 * Checks each upload chunk before any write, even before server middleware runs.
 */
bool FirmwareTransferHasAuthorization(AsyncWebServerRequest* request);

/**
 * Registers verified sketch-download endpoints on the shared HTTP server.
 */
void RegisterFirmwareTransferRoutes(AsyncWebServer* server);
