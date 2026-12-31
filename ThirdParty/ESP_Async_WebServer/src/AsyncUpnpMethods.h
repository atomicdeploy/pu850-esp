// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Keep the method bits independent of the platform http_method ordinals.
// The adjacent standard QUERY method is included to guard the allocation.
#define ESPASYNC_QUERY_AND_UPNP(X) \
  X(QUERY,       24, "QUERY")      \
  X(SUBSCRIBE,   25, "SUBSCRIBE")  \
  X(UNSUBSCRIBE, 26, "UNSUBSCRIBE")\
  X(NOTIFY,      27, "NOTIFY")     \
  X(MSEARCH,     28, "M-SEARCH")
