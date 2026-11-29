#pragma once

#include <webkit2/webkit2.h>

typedef struct Playback Playback;

Playback *playback_new(WebKitWebView *view, gboolean diagnostics);
void playback_free(Playback *playback);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Playback, playback_free)
