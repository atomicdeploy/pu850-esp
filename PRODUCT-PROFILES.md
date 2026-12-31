# Product profiles and firmware transfer contract

This directory is the Rayan Lamp downstream of the shared ASA-derived ESP8266
firmware. It keeps the reusable networking, shell, build, discovery, and
transfer code aligned with PU850 upstream while carrying only lamp-specific
GPIO, HTTP/WebSocket commands, and the BinaryLight SwitchPower service.

## Compile-time identity

`ProductConfig.h` is the single source of default product identity used by
HTTP, WebSocket, SSDP/UPnP, MNDP, diagnostics, and firmware download metadata.
Every `FW_*` value may be supplied as a compiler definition or defined in the
generated/local header before `ProductConfig.h` is included.

The Rayan profile deliberately advertises `http://rayanlamp.local/` for its
UPnP manufacturer, model, and presentation URLs. It must not inherit PU850 or
Pand Caspian URLs.

This branch builds only the Rayan Lamp profile. Run build.cmd on Windows
or ./build.sh on Linux. Other product profiles are rejected.

Individual values can be overridden without adding another profile:

```console
set EXTRA_BUILD_FLAGS=-DFW_PRODUCT_NAME=\"Lab Device\" -DFW_PRODUCT_MODEL_NAME=\"LAB-1\"
build.cmd
```

Do not commit credentials in a profile or pass them through compiler flags,
which can appear in process listings and build logs. For maintenance access, copy `~secrets.h.example` to the ignored `~secrets.h` and define
`FW_OTA_BEARER_TOKEN` there.

## Transfer endpoints

The shared transfer protocol is deliberately versionless:

| Endpoint | Purpose |
| --- | --- |
| `POST /update` | Multipart gzip OTA upload. `MD5` is the compressed body MD5. |
| `GET /update/info` | JSON product metadata and the running raw-sketch hash. |
| `GET /info` | Human-readable diagnostics and hash fallback. |
| `GET /firmware/download` | Running raw sketch with length and integrity metadata. |
| `HEAD /firmware/download` | Download metadata without a response body. |

`/firmware/download` supports one RFC 7233 byte range, conditional ETags, and
atomic resume in the supplied clients. A full-flash dump may expose Wi-Fi and
persisted application settings, so `?full=true` is rejected unless
`FW_ENABLE_FULL_FLASH_DOWNLOAD=1` is explicitly selected.

The build artifact remains gzip-compressed for OTA. Its adjacent `.md5` file
contains exactly two `md5sum` records: first the raw/gunzipped sketch, then the
compressed artifact marked with ` (compressed)`. Transfer clients validate both
records before network access, compare the raw hash before upload, and verify
the running raw hash after reboot.

GET /update/info remains public. Upload, sketch download and buzzer settings
require a bearer token of at least 32 characters. Missing keys disable those
operations. Use a protected LAN. The running image itself contains the token.

## Downstream policy

This device fork should:

1. Track this repository as its `upstream` remote.
2. Rebase or merge shared firmware/tooling changes from `upstream/main`.
3. Select its product profile in the build rather than duplicating identity
   strings throughout the codebase.
4. Keep device-only routes, protocols, GPIO, and UPnP services in downstream
   modules.
5. Exclude unrelated PU850 UART, weight, receipt, report, page, and file
   operations when they are not part of that device.

Wi-Fi passwords are redacted from `/config/ap` and `/config/st` by default.
Legacy exposure requires the explicit `FW_EXPOSE_WIFI_CREDENTIALS=1` build flag.
