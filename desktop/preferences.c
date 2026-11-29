#include "preferences.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>

typedef enum { LAYOUT_ACCESS, LAYOUT_RADIO, LAYOUT_MINI, LAYOUT_COUNT } Layout;
typedef struct { gint width, height; } WindowSize;

static const WindowSize DEFAULT_SIZES[] = {
    [LAYOUT_ACCESS] = { ACCESS_WIDTH, ACCESS_HEIGHT },
    [LAYOUT_RADIO] = { 420, 530 },
    [LAYOUT_MINI] = { 350, 350 },
};
static const WindowSize MIN_SIZES[] = {
    [LAYOUT_ACCESS] = { ACCESS_MIN_WIDTH, ACCESS_MIN_HEIGHT },
    [LAYOUT_RADIO] = { 350, 440 },
    [LAYOUT_MINI] = { 300, 300 },
};
static const char *LAYOUT_NAMES[] = { "access", "radio", "mini" };

typedef struct {
    GtkWindow *window;
    gchar *page_url;
    gchar *directory;
    AppLocale *locale;
    WindowSize sizes[LAYOUT_COUNT];
    Layout layout;
    gboolean restore_maximized;
} Preferences;

static const char *PROFILE_GROUP = "Profilo";
static const char *PROFILE_KEYS[] = { "network", "username", "channel" };

static gboolean valid_profile(GKeyFile *profile) {
    for (gsize i = 0; i < G_N_ELEMENTS(PROFILE_KEYS); i++) {
        g_autofree gchar *value = g_key_file_get_string(profile, PROFILE_GROUP, PROFILE_KEYS[i], NULL);
        if (!value || !*value || strlen(value) > 512 || !g_utf8_validate(value, -1, NULL)) return FALSE;
        for (const char *character = value; *character; character = g_utf8_next_char(character)) {
            if (g_unichar_iscntrl(g_utf8_get_char(character))) return FALSE;
        }
        if (i == 0) {
            gsize length = strlen(value);
            if (length > 63 || !g_ascii_isalnum(value[0]) || !g_ascii_isalnum(value[length - 1])
                || strspn(value, "abcdefghijklmnopqrstuvwxyz0123456789-") != length) return FALSE;
        }
    }
    return TRUE;
}

static GKeyFile *profile_from_message(JSCValue *value) {
    if (!jsc_value_is_object(value)) return NULL;
    g_autoptr(GKeyFile) profile = g_key_file_new();
    for (gsize i = 0; i < G_N_ELEMENTS(PROFILE_KEYS); i++) {
        g_autoptr(JSCValue) field = jsc_value_object_get_property(value, PROFILE_KEYS[i]);
        if (!jsc_value_is_string(field)) return NULL;
        g_autofree gchar *text = jsc_value_to_string(field);
        g_key_file_set_string(profile, PROFILE_GROUP, PROFILE_KEYS[i], text);
    }
    return valid_profile(profile) ? g_steal_pointer(&profile) : NULL;
}

static gchar *profile_path(const char *directory, GKeyFile *profile) {
    g_autoptr(GChecksum) hash = g_checksum_new(G_CHECKSUM_SHA256);
    for (gsize i = 0; i < G_N_ELEMENTS(PROFILE_KEYS); i++) {
        g_autofree gchar *value = g_key_file_get_string(profile, PROFILE_GROUP, PROFILE_KEYS[i], NULL);
        g_checksum_update(hash, (const guchar *) value, strlen(value) + 1);
    }
    g_autofree gchar *filename = g_strconcat(g_checksum_get_string(hash), ".ini", NULL);
    return g_build_filename(directory, filename, NULL);
}

static JSCValue *list_profiles(const char *directory, JSCContext *context, GError **error) {
    g_autoptr(GError) open_error = NULL;
    g_autoptr(GDir) dir = g_dir_open(directory, 0, &open_error);
    if (!dir && !g_error_matches(open_error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
        g_propagate_error(error, g_steal_pointer(&open_error));
        return NULL;
    }
    JSCValue *list = jsc_value_new_array(context, G_TYPE_NONE);
    if (!dir) return list;
    const gchar *filename;
    unsigned index = 0;
    while ((filename = g_dir_read_name(dir))) {
        if (!g_str_has_suffix(filename, ".ini")) continue;
        g_autofree gchar *path = g_build_filename(directory, filename, NULL);
        g_autoptr(GKeyFile) profile = g_key_file_new();
        if (!g_key_file_load_from_file(profile, path, G_KEY_FILE_NONE, NULL) || !valid_profile(profile)) continue;
        g_autoptr(JSCValue) object = jsc_value_new_object(context, NULL, NULL);
        for (gsize i = 0; i < G_N_ELEMENTS(PROFILE_KEYS); i++) {
            g_autofree gchar *text = g_key_file_get_string(profile, PROFILE_GROUP, PROFILE_KEYS[i], NULL);
            g_autoptr(JSCValue) value = jsc_value_new_string(context, text);
            jsc_value_object_set_property(object, PROFILE_KEYS[i], value);
        }
        jsc_value_object_set_property_at_index(list, index++, object);
    }
    return list;
}

static gboolean change_profile(const char *directory, GKeyFile *profile, gboolean removing) {
    g_autofree gchar *path = profile_path(directory, profile);
    if (removing) return g_remove(path) == 0 || errno == ENOENT;
    if (g_mkdir_with_parents(directory, 0700) != 0) return FALSE;
    gsize size;
    g_autofree gchar *data = g_key_file_to_data(profile, &size, NULL);
    return g_file_set_contents_full(path, data, size, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
}

static void set_layout(Preferences *preferences, Layout layout) {
    const Layout previous = preferences->layout;
    if (previous == layout) return;
    preferences->layout = layout;
    GtkWindow *window = preferences->window;
    const gboolean maximized = gtk_window_is_maximized(window);
    if (!maximized) {
        WindowSize *size = &preferences->sizes[previous];
        gtk_window_get_size(window, &size->width, &size->height);
    }
    gtk_widget_set_size_request(GTK_WIDGET(window), MIN_SIZES[layout].width, MIN_SIZES[layout].height);
    if (layout == LAYOUT_MINI) {
        preferences->restore_maximized = maximized;
        if (maximized) gtk_window_unmaximize(window);
    } else if (previous == LAYOUT_MINI && preferences->restore_maximized) {
        gtk_window_maximize(window);
        return;
    } else if (maximized) {
        return;
    }
    const WindowSize size = preferences->sizes[layout];
    gtk_window_resize(window, size.width, size.height);
}

static gboolean receive_preference(WebKitUserContentManager *manager, JSCValue *message,
                                   WebKitScriptMessageReply *reply, WebKitWebView *view) {
    (void) manager;
    Preferences *preferences = g_object_get_data(G_OBJECT(view), "ptt-preferences");
    if (g_strcmp0(webkit_web_view_get_uri(view), preferences->page_url) != 0 || !jsc_value_is_object(message)) {
        webkit_script_message_reply_return_error_message(reply, "Richiesta non valida");
        return TRUE;
    }
    g_autoptr(JSCValue) action_value = jsc_value_object_get_property(message, "action");
    g_autofree gchar *action = jsc_value_is_string(action_value) ? jsc_value_to_string(action_value) : NULL;
    JSCContext *context = jsc_value_get_context(message);
    if (g_strcmp0(action, "language") == 0) {
        g_autoptr(JSCValue) value = jsc_value_object_get_property(message, "value");
        if (!jsc_value_is_undefined(value)) {
            g_autofree gchar *language = jsc_value_is_string(value) ? jsc_value_to_string(value) : NULL;
            if (!app_locale_set(preferences->locale, language)) {
                webkit_script_message_reply_return_error_message(reply, "Language preference unavailable");
                return TRUE;
            }
        }
        g_autoptr(JSCValue) result = jsc_value_new_string(context, app_locale_language(preferences->locale));
        webkit_script_message_reply_return_value(reply, result);
        return TRUE;
    }
    if (g_strcmp0(action, "layout") == 0) {
        g_autoptr(JSCValue) value = jsc_value_object_get_property(message, "value");
        g_autofree gchar *name = jsc_value_is_string(value) ? jsc_value_to_string(value) : NULL;
        Layout layout;
        for (layout = 0; layout < LAYOUT_COUNT; layout++) {
            if (g_strcmp0(LAYOUT_NAMES[layout], name) == 0) break;
        }
        if (layout == LAYOUT_COUNT) {
            webkit_script_message_reply_return_error_message(reply, "Modalità finestra non valida");
            return TRUE;
        }
        set_layout(preferences, layout);
        g_autoptr(JSCValue) result = jsc_value_new_undefined(context);
        webkit_script_message_reply_return_value(reply, result);
        return TRUE;
    }
    gboolean removing = g_strcmp0(action, "remove") == 0;
    if (removing || g_strcmp0(action, "save") == 0) {
        g_autoptr(JSCValue) value = jsc_value_object_get_property(message, "profile");
        g_autoptr(GKeyFile) profile = profile_from_message(value);
        if (!profile || !change_profile(preferences->directory, profile, removing)) {
            webkit_script_message_reply_return_error_message(reply, "Impossibile aggiornare il profilo");
            return TRUE;
        }
    } else if (g_strcmp0(action, "list") != 0) {
        webkit_script_message_reply_return_error_message(reply, "Operazione non valida");
        return TRUE;
    }
    g_autoptr(GError) error = NULL;
    g_autoptr(JSCValue) list = list_profiles(preferences->directory, context, &error);
    if (list) webkit_script_message_reply_return_value(reply, list);
    else webkit_script_message_reply_return_error_message(reply, "Impossibile leggere i profili salvati");
    return TRUE;
}

static void free_preferences(gpointer data) {
    Preferences *preferences = data;
    g_free(preferences->page_url);
    g_free(preferences->directory);
    g_free(preferences);
}

gboolean preferences_attach(WebKitWebView *view, GtkWindow *window, const char *page_url, AppLocale *locale) {
    Preferences *preferences = g_new0(Preferences, 1);
    preferences->window = window;
    memcpy(preferences->sizes, DEFAULT_SIZES, sizeof preferences->sizes);
    preferences->locale = locale;
    preferences->page_url = g_strdup(page_url);
    preferences->directory = g_build_filename(g_get_user_config_dir(), "ptt-da-linux", "profiles", NULL);
    g_object_set_data_full(G_OBJECT(view), "ptt-preferences", preferences, free_preferences);
    WebKitUserContentManager *manager = webkit_web_view_get_user_content_manager(view);
    g_signal_connect_object(manager, "script-message-with-reply-received::pttPreferences",
        G_CALLBACK(receive_preference), view, 0);
    return webkit_user_content_manager_register_script_message_handler_with_reply(manager, "pttPreferences", NULL);
}
