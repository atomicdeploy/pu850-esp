# Rayan Lamp downstream

This firmware is the lamp-only downstream of the ASA/PU850 ESP8266 codebase.
Reusable build, discovery, shell, and firmware-transfer pieces should continue
to track the PU850 upstream. Lamp GPIO and commands plus the UPnP
`BinaryLight:1` / `SwitchPower:1` SOAP and GENA implementation remain
downstream-specific.

## Device interfaces retained

- HTTP lamp commands: `/lamp/get`, `/lamp/on`, `/lamp/off`, `/lamp/toggle`
- WebSocket commands and events: `/ws`
- Local cues/messages: `/beep`, `/message/send`
- Diagnostics: `/info`, `/debug/info`, `/update/info`
- Network status: `/wifi/signal`, `/wifi/status`, `/wifi/country`,
  `/config/ap`, `/config/st`, `/hostname/check`
- Firmware: `POST /update`, `GET|HEAD /firmware/download`
- UPnP: `/description.xml`, SwitchPower SCPD, SOAP control, and GENA eventing
- Discovery: SSDP/UPnP, DNS-SD/mDNS, MNDP, NBNS, and LLMNR
- Independent Serial and Telnet shell sessions

The UPnP manufacturer, model, and presentation links all point to
`http://rayanlamp.local/`; no PU850/Pand Caspian URL belongs in a Rayan build.

PU850 weight, tare, receipt, report, page, file-transfer, authentication, user,
and USART protocol routes are intentionally absent.

## Security defaults

- `/config/ap`, `/config/st`, and shell password reads are redacted unless
  `FW_EXPOSE_WIFI_CREDENTIALS=1` is explicitly selected.
- The update metadata is public. Uploads, sketch downloads and changes to
  /api/buzzer require FW_OTA_BEARER_TOKEN (32+ characters). An empty token disables them. Copy
  `~secrets.h.example` to ignored `~secrets.h` for authenticated deployments;
  never pass a token through compiler flags, process listings, or build logs.
- Full-flash download is disabled. Only the running sketch can be downloaded
  unless `FW_ENABLE_FULL_FLASH_DOWNLOAD=1` is explicitly selected, because a
  full flash image can contain persisted credentials.
- Never commit tokens or Wi-Fi credentials to `ProductConfig.h`.

## Building

Windows:

```console
build.cmd
```

Linux/CI:

```console
./build.sh
```

The Rayan profile is the source default. `EXTRA_BUILD_FLAGS` can override
individual `FW_*` identity and feature values. Both scripts require and force
the vendored ESP Async WebServer because its GENA method support is part of the
BinaryLight implementation.
