# Rayan Lamp GENA extension

This directory vendors ESP Async WebServer 3.12.1 under its original
LGPL-3.0 license. `build.cmd` selects this copy explicitly.

The Rayan Lamp patch is intentionally small:

- add `HTTP_SUBSCRIBE` and `HTTP_UNSUBSCRIBE` on unused method bits 25 and 26 (24 is HTTP_QUERY);
- add their string literals and request-parser/stringifier mappings;
- reject request-line versions other than exact HTTP/1.0 or HTTP/1.1; and
- expose `ESPASYNCWEBSERVER_HAS_GENA_METHODS` so firmware builds fail early
  if Arduino accidentally selects an unpatched library.

This lets UPnP GENA eventing share the configured HTTP listener. The ESP8266
lwIP profile has only two listening TCP PCBs, so a separate event listener
would prevent the existing Telnet service from listening.

When updating upstream, reapply and review the changes in:

- `src/ESPAsyncWebServer.h`
- `src/literals.h`
- `src/WebRequest.cpp`
