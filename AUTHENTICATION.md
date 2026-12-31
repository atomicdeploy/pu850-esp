# PU850 sign-in and permissions

The indicator verifies its own operator password over UART. The ESP8266 does
not keep a password database. Use the same trusted, isolated network for the
device and client. HTTP, WebSocket and Telnet are cleartext. Do not expose
these ports to the Internet or use them across untrusted networks.

## Before installing

1. Confirm the attached PU is ready, uses the matching UART protocol and has
   an operator with a private password. Serial-shell and serial-debug builds
   take over the PU UART, so they cannot issue web sessions.
2. If OTA or firmware download is required, copy `~secrets.h.example` to
   the ignored `~secrets.h`. Set `FW_OTA_BEARER_TOKEN` to a unique random
   value, such as 32 random bytes encoded in hex. Supply the same value to
   the transfer client through its private environment, for example
   `UPDATE_BEARER_TOKEN` for the Node tool. Keep the binary private too.
   It contains the provisioned credential.
3. **An empty transfer credential disables both upload and download.** A
   device installed without a token will need physical access to install a
   token-bearing build. Verify the recovery path before installation.
   `GET /update/info` remains readable when unset and reports a null download
   URL. When configured, metadata and transfers require this independent
   bearer credential. A PU session never grants transfer access. Full flash
   remains opt-in via `FW_ENABLE_FULL_FLASH_DOWNLOAD=1`.
4. Update every client before rollout. The previous unauthenticated control
   and WebSocket requests now return 401. The browser demo now opens
   `/console` on the indicator and no longer connects directly from a local
   file. Cross-origin browser requests are rejected.

## Sign in

Open `http://pu850.local/console` or the same path on the configured hostname.
The browser uses an HttpOnly, SameSite=Strict cookie. The console sends
`X-PU-Session: cookie` to omit the bearer token from the JSON body.

Native clients send `POST /login` with `application/x-www-form-urlencoded`.
Use a `password` field of 1–15 bytes without control characters. An optional
`username` must match the name returned by the indicator byte for byte.
The legacy `POST /pass` spelling uses the field `pass`. Either login path
also accepts HTTP Basic with a username and password and no request body.
An empty Basic username selects password-only login. Do not include
credentials in URLs.

A successful login returns 200 with a JSON object containing `token` (32 hex
characters), `accessLevel` (integer) and `executable` (boolean). Keep the
token in memory and send `Authorization: Bearer <token>` on every protected
request and the `/ws` handshake. An explicit Authorization header takes
precedence over the cookie. Invalid headers never fall back to cookies.

- `GET /auth` refreshes the session and returns the current level and
  execution flag without returning the token.
- `GET /username` keeps the existing three-line operator name, level and
  execution flag format. The name is URL-encoded and the flag is 0 or 1.
- `POST /logout` revokes the session, expires its cookie and returns 204.
  Logout works while the indicator is busy. Session expiry and revocation
  close attached WebSockets with code 1008 and disconnect Telnet.

## Permissions

| Scope | Operations |
| --- | --- |
| Bootstrap | GET on `/`, `/console`, `/info`, `/pu`, `/lang` and the UPnP schema |
| Operator session | Status, socket, power, weight reads, read-only display state, time and Wi-Fi status, page ID, execution status and file cancellation |
| Operator plus current execution permission | Tare, display changes, receipts, reports, beep, messages, file downloads and page navigation |
| Administrator, remote manager or designer plus execution permission | Configuration, time and language writes, reset, reboot, optional diagnostics, Telnet and otherwise unclassified handlers |

Operator levels 1 through 27 are valid. Management is restricted to levels
21, 26 and 27. The PU remains authoritative and may reject an operation
independently. The firmware refreshes identity and execution permission before
protected actions. A name or access-level change invalidates prior sessions.
The PU supports one active operator with multiple clients for that operator.

Telnet waits up to 30 seconds for an administrator session token from the
same source address. Enter only the token at the prompt. The login prompt
does not echo it. Access is checked again on command submission. Keep the
physical serial port private.

Sessions bind to the client IP and expire after 15 minutes without an
authenticated request or after eight hours in total. WebSocket traffic alone
does not refresh the idle timeout. A client monitoring a long-running feed can
call `GET /auth` before the idle deadline. The PU can set the session limit
from zero through eight, disconnect an individual zero-based slot with order
2 or revoke all slots using index 255. Zero disables new sessions. A full
table rejects new sign-ins without evicting active clients.

| Response | Meaning |
| --- | --- |
| 400 | Malformed credentials, unsupported form or token in request parameters |
| 401 | Invalid credentials, expired session or missing authorization |
| 403 | No permitted role, execution disabled, or rejected request origin |
| 429 | Device-wide login budget of five attempts in one minute exhausted. A successful sign-in resets the budget. |
| 503 | PU busy, failed verification, or session capacity unavailable |

## Receipts and reports

With an executable operator session, request `POST /receipt?id=123` or
`POST /report?fromYear=1403&fromMonth=1&fromDay=1&toYear=1403&toMonth=1&toDay=31`.
Both endpoints also accept GET. Report dates use the PU's Persian calendar
and cover 1380 through 1507 inclusive. A single unsigned decimal `parm` is
also accepted for existing PU clients. Its low 16 bits hold the start date
and its high 16 bits hold the end date. Each date contains a seven-bit year
offset from 1380, a four-bit month and a five-bit day. The PU decides leap
days. Reversed, incomplete or mixed ranges return 400 before a UART request.

A successful response streams the PU's binary print data. A missing item
returns 404 and a busy or unavailable controller returns 503. Check a short
and multi-chunk report on an indicator configured for graphical reports.

## Verify

With a C++17 compiler and the ESP8266 Arduino core installed, run
`bash tests/run-auth.sh`. On Windows, use Git Bash and set `ESP8266_CORE`
to the core's `cores/esp8266` directory if needed. The harness compiles
the real login, UART request framing, middleware, session table and transfer
policy with the core's Base64 decoder. HTTP transport, clock, random bytes
and PU replies are simulated.

For hardware acceptance, verify a rejected and successful login, a read-only
operator, permission change, file transfer, WebSocket revocation, Telnet
logout and the provisioned transfer client on a test indicator. A host test
cannot verify the PU's electrical connection or actual UART responses.
