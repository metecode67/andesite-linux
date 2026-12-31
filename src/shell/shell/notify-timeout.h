#pragma once
#include <glib.h>

/* How long a freedesktop notification stays up, in milliseconds; 0 means it never expires.
 * timeout is the sender's value: negative for the server's default, 0 for no expiry, else ms. */
static inline int notify_timeout_ms(gboolean urgent, int timeout, guint8 urgency)
{
    if (urgent || timeout == 0)
        return 0;
    if (timeout > 0)
        return CLAMP(timeout, 1000, 30000);
    return urgency == 0 ? 4000 : 6000;
}
