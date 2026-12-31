# Rayan Lamp GENA extension

This directory vendors ESP Async WebServer 3.12.1 under its original
LGPL-3.0 license. The lamp build selects this copy explicitly.

The request parser, log formatter, method masks and optional platform HTTP
adapter all use the table in src/AsyncUpnpMethods.h. Preserve QUERY on bit 24
and the invalid sentinel on 31. SUBSCRIBE, UNSUBSCRIBE, NOTIFY and M-SEARCH
occupy 25 through 28 respectively. Missing platform enumerators fail closed.
Recognizing a verb does not authorize it. Only SUBSCRIBE and UNSUBSCRIBE may
enter the event handler. Discovery still uses UDP and events use outbound NOTIFY.

The patch also validates exact HTTP/1.0 or HTTP/1.1 request lines and exposes
ESPASYNCWEBSERVER_HAS_GENA_METHODS. The same HTTP listener serves control and
eventing, leaving the other ESP8266 listening slot available to Telnet.
After updating upstream run tests/test_upnp_methods.py and the on-device
subscription, renewal, notification and cancellation checks.
