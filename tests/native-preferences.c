#include "../desktop/preferences.h"

static gint window_width, window_height, minimum_width, minimum_height;
static gboolean window_maximized;

static void mock_get_size(GtkWindow *window, gint *width, gint *height) {
    (void) window;
    *width = window_width;
    *height = window_height;
}

static gboolean mock_is_maximized(GtkWindow *window) {
    (void) window;
    return window_maximized;
}

static void mock_resize(GtkWindow *window, gint width, gint height) {
    (void) window;
    window_width = width;
    window_height = height;
}

static void mock_minimum(GtkWidget *widget, gint width, gint height) {
    (void) widget;
    minimum_width = width;
    minimum_height = height;
}

static void mock_maximize(GtkWindow *window) {
    (void) window;
    window_maximized = TRUE;
}

static void mock_unmaximize(GtkWindow *window) {
    (void) window;
    window_maximized = FALSE;
}

#undef GTK_WIDGET
#define GTK_WIDGET(object) ((GtkWidget *) (object))
#define gtk_window_get_size mock_get_size
#define gtk_window_is_maximized mock_is_maximized
#define gtk_window_resize mock_resize
#define gtk_widget_set_size_request mock_minimum
#define gtk_window_maximize mock_maximize
#define gtk_window_unmaximize mock_unmaximize
#include "../desktop/preferences.c"

static void check_layouts(void) {
    Preferences preferences = {0};
    memcpy(preferences.sizes, DEFAULT_SIZES, sizeof preferences.sizes);
    mock_resize(NULL, 860, 680);
    set_layout(&preferences, LAYOUT_RADIO);
    g_assert_cmpint(window_width, ==, 420);
    g_assert_cmpint(window_height, ==, 530);
    set_layout(&preferences, LAYOUT_MINI);
    g_assert_cmpint(window_width, ==, 350);
    g_assert_cmpint(minimum_height, ==, 300);
    set_layout(&preferences, LAYOUT_RADIO);
    g_assert_cmpint(window_width, ==, 420);
    set_layout(&preferences, LAYOUT_ACCESS);
    g_assert_cmpint(window_width, ==, 860);
    g_assert_cmpint(window_height, ==, 680);
    g_assert_cmpint(minimum_width, ==, ACCESS_MIN_WIDTH);

    mock_maximize(NULL);
    set_layout(&preferences, LAYOUT_RADIO);
    g_assert_true(window_maximized);
    set_layout(&preferences, LAYOUT_MINI);
    g_assert_false(window_maximized);
    set_layout(&preferences, LAYOUT_RADIO);
    g_assert_true(window_maximized);
}

int main(void) {
    check_layouts();
    const char *directory = g_getenv("PTT_TEST_PROFILES");
    g_assert_nonnull(directory);
    g_autoptr(JSCContext) context = jsc_context_new();
    g_autoptr(GError) error = NULL;

    g_autoptr(JSCValue) empty = list_profiles(directory, context, &error);
    g_assert_no_error(error);
    g_autofree gchar *empty_json = jsc_value_to_json(empty, 0);
    g_assert_cmpstr(empty_json, ==, "[]");

    g_autoptr(JSCValue) input = jsc_value_new_from_json(context,
        "{\"network\":\"rete-test\",\"username\":\"operatore\","
        "\"channel\":\"Centrale città\",\"password\":\"non-salvare\"}");
    g_autoptr(GKeyFile) profile = profile_from_message(input);
    g_assert_nonnull(profile);
    g_assert_true(change_profile(directory, profile, FALSE));
    g_assert_true(change_profile(directory, profile, FALSE));

    g_autofree gchar *path = profile_path(directory, profile);
    GStatBuf info;
    g_assert_cmpint(g_stat(path, &info), ==, 0);
    g_assert_cmpint(info.st_mode & 0777, ==, 0600);
    g_autofree gchar *disk = NULL;
    g_assert_true(g_file_get_contents(path, &disk, NULL, &error));
    g_assert_no_error(error);
    g_assert_null(strstr(disk, "password"));
    g_assert_null(strstr(disk, "non-salvare"));

    g_autoptr(JSCContext) reopened = jsc_context_new();
    g_autoptr(JSCValue) reloaded = list_profiles(directory, reopened, &error);
    g_assert_no_error(error);
    g_autoptr(JSCValue) length = jsc_value_object_get_property(reloaded, "length");
    g_assert_cmpint(jsc_value_to_int32(length), ==, 1);
    g_autoptr(JSCValue) only = jsc_value_object_get_property_at_index(reloaded, 0);
    g_autoptr(JSCValue) channel = jsc_value_object_get_property(only, "channel");
    g_autofree gchar *channel_text = jsc_value_to_string(channel);
    g_assert_cmpstr(channel_text, ==, "Centrale città");

    g_autoptr(JSCValue) invalid = jsc_value_new_from_json(context,
        "{\"network\":\"../rete\",\"username\":\"operatore\",\"channel\":\"Centrale\"}");
    g_assert_null(profile_from_message(invalid));
    g_assert_true(change_profile(directory, profile, TRUE));
    g_assert_true(change_profile(directory, profile, TRUE));
    g_autoptr(JSCValue) removed = list_profiles(directory, reopened, &error);
    g_assert_no_error(error);
    g_autofree gchar *removed_json = jsc_value_to_json(removed, 0);
    g_assert_cmpstr(removed_json, ==, "[]");

    const char *web_root = g_getenv("PTT_TEST_WEB_ROOT");
    g_assert_nonnull(web_root);
    g_autoptr(AppLocale) initial_language = app_locale_new(web_root);
    g_assert_cmpstr(app_locale_language(initial_language), ==, "fr");
    g_assert_false(app_locale_set(initial_language, "xx"));
    g_assert_true(app_locale_set(initial_language, "de"));
    g_autoptr(AppLocale) restored_language = app_locale_new(web_root);
    g_assert_cmpstr(app_locale_language(restored_language), ==, "de");
    g_autofree gchar *allow = app_locale_text(restored_language, "nativeAllow", "Allow");
    g_assert_cmpstr(allow, ==, "Erlauben");

    g_print("Native profiles: persisted, password excluded, duplicates avoided and removal verified\n");
    g_print("Native language: system preference, manual override and GTK label verified\n");
    g_print("Native layout: access, radio, mini and maximized transitions verified\n");
    return 0;
}
