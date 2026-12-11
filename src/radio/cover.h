// Immutable artwork jobs; the worker only fetches, decodes and encodes image bytes.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stdint.h>
#define COVER_IMAGE_BYTES 65536
#define COVER_URL_CAP 2048
#define COVER_HEADERS_CAP 4096
int cover_start(void); // idempotent; 0 success, -1 unavailable
// Copy a new job; supersedes pending/in-flight work and unread results. Empty
// URLs and headers may be NULL. 0 queued, -1 rejected; all strings are copied.
int cover_request(const char *primary_url, const char *fallback_url, const char *headers);
// Consume only the newest job's result: +1 image, -1 no image, 0 nothing new.
int cover_take(uint8_t out[COVER_IMAGE_BYTES]);
// Invalidate results and join. Existing HTTP calls finish under net.c timeouts.
void cover_stop(void);
