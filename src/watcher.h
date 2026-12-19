#ifndef SUPERFIND_WATCHER_H
#define SUPERFIND_WATCHER_H

#include "common.h"
#include "index.h"

typedef struct LiveWatcher LiveWatcher;

/*
 * Start real-time background directory monitoring completely asynchronously!
 * Performs ZERO filesystem I/O on the calling (UI) thread, builds the O(1) lookup
 * map in the background, and updates the lock-free paged FileIndex without ever
 * blocking UI rendering or search threads.
 */
LiveWatcher *watcher_start(FileIndex *idx, HWND notify_hwnd);

/*
 * Request watcher stop asynchronously (NEVER blocks the UI thread!).
 * If wait_ms > 0 (e.g. during final app shutdown), waits up to wait_ms before detaching.
 */
void watcher_stop(LiveWatcher *w, DWORD wait_ms);

#endif /* SUPERFIND_WATCHER_H */
