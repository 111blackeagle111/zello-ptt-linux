#include "locale.h"

#include <string.h>

struct AppLocale {
    GKeyFile *catalog;
    gchar *directory;
    gchar language[3];
};

static gboolean has_language(const AppLocale *locale, const char *language) {
    if (!locale->catalog || !language || strlen(language) != 2) return FALSE;
    return g_key_file_has_group(locale->catalog, language);
}

AppLocale *app_locale_new(const char *web_root) {
    AppLocale *locale = g_new0(AppLocale, 1);
    memcpy(locale->language, "en", sizeof locale->language);
    locale->directory = g_build_filename(g_get_user_config_dir(), "ptt-da-linux", NULL);
    if (!web_root) return locale;
    g_autofree gchar *catalog_path = g_build_filename(web_root, "locale-native.ini", NULL);
    locale->catalog = g_key_file_new();
    if (!g_key_file_load_from_file(locale->catalog, catalog_path, G_KEY_FILE_NONE, NULL)) return locale;

    g_autofree gchar *path = g_build_filename(locale->directory, "language", NULL);
    g_autofree gchar *saved = NULL;
    if (g_file_get_contents(path, &saved, NULL, NULL) && has_language(locale, g_strstrip(saved))) {
        memcpy(locale->language, saved, sizeof locale->language);
        return locale;
    }
    for (const gchar * const *name = g_get_language_names(); *name; name++) {
        const gchar *system = *name;
        if (strlen(system) < 2 || (system[2] && !strchr("_-.@", system[2]))) continue;
        const gchar code[] = { g_ascii_tolower(system[0]), g_ascii_tolower(system[1]), 0 };
        if (has_language(locale, code)) {
            memcpy(locale->language, code, sizeof locale->language);
            break;
        }
    }
    return locale;
}

void app_locale_free(AppLocale *locale) {
    g_clear_pointer(&locale->catalog, g_key_file_unref);
    g_free(locale->directory);
    g_free(locale);
}

const char *app_locale_language(const AppLocale *locale) {
    return locale->language;
}

gboolean app_locale_set(AppLocale *locale, const char *language) {
    if (!has_language(locale, language) || g_mkdir_with_parents(locale->directory, 0700) != 0) return FALSE;
    g_autofree gchar *path = g_build_filename(locale->directory, "language", NULL);
    if (!g_file_set_contents_full(path, language, 2, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL)) return FALSE;
    memcpy(locale->language, language, sizeof locale->language);
    return TRUE;
}

gchar *app_locale_text(const AppLocale *locale, const char *key, const char *fallback) {
    if (!locale->catalog) return g_strdup(fallback);
    gchar *value = g_key_file_get_string(locale->catalog, locale->language, key, NULL);
    return value ? value : g_strdup(fallback);
}
