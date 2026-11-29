#pragma once

#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include "locale.h"

enum { ACCESS_WIDTH = 800, ACCESS_HEIGHT = 660, ACCESS_MIN_WIDTH = 430, ACCESS_MIN_HEIGHT = 440 };

gboolean preferences_attach(WebKitWebView *view, GtkWindow *window, const char *page_url, AppLocale *locale);
