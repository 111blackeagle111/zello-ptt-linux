#pragma once

#include <glib.h>

typedef struct AppLocale AppLocale;

AppLocale *app_locale_new(const char *web_root);
void app_locale_free(AppLocale *locale);
const char *app_locale_language(const AppLocale *locale);
gboolean app_locale_set(AppLocale *locale, const char *language);
gchar *app_locale_text(const AppLocale *locale, const char *key, const char *fallback);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AppLocale, app_locale_free)
