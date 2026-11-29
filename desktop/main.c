#include <gtk/gtk.h>
#include <libsoup/soup.h>
#include <string.h>
#include <webkit2/webkit2.h>
#include "playback.h"
#include "preferences.h"

#define APP_NAME "Zello PTT Linux"
#define APP_VERSION "0.1.11"

typedef struct {
    GtkWidget *window;
    GtkWidget *loading;
    const char *web_root;
    gchar *authority;
    gchar *page_url;
    AppLocale *locale;
    guint load_timeout;
    gboolean load_error;
    gboolean microphone_allowed;
} Desktop;

static const char *asset_type(const char *name) {
    if (g_str_equal(name, "index.html")) {
        return "text/html; charset=utf-8";
    }
    if (g_str_equal(name, "style.css")) {
        return "text/css; charset=utf-8";
    }
    if (g_str_equal(name, "translations.json")) {
        return "application/json; charset=utf-8";
    }
    if (g_str_equal(name, "app.js") || g_str_equal(name, "desktop-reception.js")) {
        return "text/javascript; charset=utf-8";
    }
    if (!g_str_has_prefix(name, "sdk/")) {
        return NULL;
    }
    const char *script = name + strlen("sdk/");
    if (strspn(script, "abcdefghijklmnopqrstuvwxyz0123456789.") == strlen(script)
        && g_str_has_suffix(script, ".js")) {
        return "text/javascript; charset=utf-8";
    }
    return NULL;
}

static void serve_asset(SoupServer *server, SoupServerMessage *message,
                        const char *path, GHashTable *query, gpointer data) {
    (void) server;
    (void) query;
    const Desktop *desktop = data;
    SoupMessageHeaders *request = soup_server_message_get_request_headers(message);
    if (g_strcmp0(soup_message_headers_get_one(request, "Host"), desktop->authority) != 0) {
        soup_server_message_set_status(message, SOUP_STATUS_FORBIDDEN, NULL);
        return;
    }
    const char *method = soup_server_message_get_method(message);
    if (!g_str_equal(method, "GET") && !g_str_equal(method, "HEAD")) {
        soup_server_message_set_status(message, SOUP_STATUS_METHOD_NOT_ALLOWED, NULL);
        return;
    }

    const char *name = g_str_equal(path, "/") ? "index.html" : path + 1;
    const char *type = asset_type(name);
    if (!type) {
        soup_server_message_set_status(message, SOUP_STATUS_NOT_FOUND, NULL);
        return;
    }
    g_autofree gchar *filename = g_build_filename(desktop->web_root, name, NULL);
    gchar *body = NULL;
    gsize size = 0;
    if (!g_file_get_contents(filename, &body, &size, NULL)) {
        soup_server_message_set_status(message, SOUP_STATUS_NOT_FOUND, NULL);
        return;
    }

    // The bundled Opus workers evaluate generated JS and load inlined Wasm.
    SoupMessageHeaders *response = soup_server_message_get_response_headers(message);
    soup_message_headers_replace(response, "Content-Security-Policy",
        "default-src 'none'; script-src 'self' 'unsafe-eval'; style-src 'self'; "
        "img-src 'self'; media-src 'self' blob:; worker-src 'self' blob:; "
        "connect-src 'self' data: wss://zellowork.io; form-action 'none'; "
        "frame-ancestors 'none'; base-uri 'none'");
    soup_message_headers_replace(response, "Permissions-Policy", "microphone=(self), camera=(), geolocation=()");
    soup_message_headers_replace(response, "Referrer-Policy", "no-referrer");
    soup_message_headers_replace(response, "X-Content-Type-Options", "nosniff");
    soup_server_message_set_status(message, SOUP_STATUS_OK, NULL);
    soup_server_message_set_response(message, type, SOUP_MEMORY_TAKE, body, size);
}

static gboolean start_local_server(SoupServer *server, Desktop *desktop, GError **error) {
    g_autoptr(GInetAddress) address = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
    g_autoptr(GSocketAddress) socket_address = g_inet_socket_address_new(address, 0);
    if (!soup_server_listen(server, socket_address, 0, error)) {
        return FALSE;
    }
    GSList *uris = soup_server_get_uris(server);
    const int port = g_uri_get_port(uris->data);
    g_slist_free_full(uris, (GDestroyNotify) g_uri_unref);
    desktop->authority = g_strdup_printf("127.0.0.1:%d", port);
    desktop->page_url = g_strdup_printf("http://%s/", desktop->authority);
    soup_server_add_handler(server, NULL, serve_asset, desktop, NULL);
    return TRUE;
}

static gboolean decide_navigation(WebKitWebView *view, WebKitPolicyDecision *decision,
                                  WebKitPolicyDecisionType type, gpointer data) {
    (void) view;
    const Desktop *desktop = data;
    if (type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
        webkit_policy_decision_ignore(decision);
        return TRUE;
    }
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
        WebKitNavigationAction *navigation = webkit_navigation_policy_decision_get_navigation_action(
            WEBKIT_NAVIGATION_POLICY_DECISION(decision));
        const char *uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(navigation));
        if (g_strcmp0(uri, desktop->page_url) != 0) {
            webkit_policy_decision_ignore(decision);
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean request_permission(WebKitWebView *view, WebKitPermissionRequest *request, gpointer data) {
    Desktop *desktop = data;
    if (g_strcmp0(webkit_web_view_get_uri(view), desktop->page_url) != 0
        || !WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(request)) {
        webkit_permission_request_deny(request);
        return TRUE;
    }
    WebKitUserMediaPermissionRequest *media = WEBKIT_USER_MEDIA_PERMISSION_REQUEST(request);
    if (!webkit_user_media_permission_is_for_audio_device(media)
        || webkit_user_media_permission_is_for_video_device(media)) {
        webkit_permission_request_deny(request);
        return TRUE;
    }

    if (!desktop->microphone_allowed) {
        g_autofree gchar *title = app_locale_text(desktop->locale, "nativeMicTitle", "Allow access to the microphone?");
        g_autofree gchar *body = app_locale_text(desktop->locale, "nativeMicBody",
            "The microphone transmits while you hold PTT. Release PTT and press it again after allowing access.");
        g_autofree gchar *cancel = app_locale_text(desktop->locale, "nativeDeny", "Deny");
        g_autofree gchar *allow = app_locale_text(desktop->locale, "nativeAllow", "Allow");
        GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(desktop->window), GTK_DIALOG_MODAL,
            GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", title);
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", body);
        gtk_dialog_add_buttons(GTK_DIALOG(dialog), cancel, GTK_RESPONSE_CANCEL,
                               allow, GTK_RESPONSE_ACCEPT, NULL);
        desktop->microphone_allowed = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT;
        gtk_widget_destroy(dialog);
    }
    if (desktop->microphone_allowed) {
        webkit_permission_request_allow(request);
    } else {
        webkit_permission_request_deny(request);
    }
    return TRUE;
}

static void display_error(GtkWindow *parent, AppLocale *locale, const char *message) {
    g_autofree gchar *close = app_locale_text(locale, "nativeClose", "Close");
    GtkWidget *dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL,
        GTK_MESSAGE_ERROR, GTK_BUTTONS_NONE, "%s", message);
    gtk_dialog_add_button(GTK_DIALOG(dialog), close, GTK_RESPONSE_CLOSE);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

static void show_loading_status(Desktop *desktop, const char *key, const char *fallback) {
    g_autofree gchar *text = app_locale_text(desktop->locale, key, fallback);
    gtk_label_set_text(GTK_LABEL(desktop->loading), text);
    gtk_widget_show(desktop->loading);
}

static gboolean initial_load_slow(gpointer data) {
    Desktop *desktop = data;
    desktop->load_timeout = 0;
    show_loading_status(desktop, "nativeLoadingSlow", "The local interface is taking longer than expected to load.");
    g_warning("Initial WebKit load is still pending.");
    return G_SOURCE_REMOVE;
}

static void load_changed(WebKitWebView *view, WebKitLoadEvent event, gpointer data) {
    (void) view;
    Desktop *desktop = data;
    if (event == WEBKIT_LOAD_STARTED) desktop->load_error = FALSE;
    if (event == WEBKIT_LOAD_FINISHED && !desktop->load_error) {
        g_clear_handle_id(&desktop->load_timeout, g_source_remove);
        gtk_widget_hide(desktop->loading);
    }
}

static gboolean load_failed(WebKitWebView *view, WebKitLoadEvent event,
                             const gchar *uri, GError *error, gpointer data) {
    (void) view;
    (void) event;
    (void) uri;
    Desktop *desktop = data;
    desktop->load_error = TRUE;
    g_clear_handle_id(&desktop->load_timeout, g_source_remove);
    show_loading_status(desktop, "nativeLoadingError", "Could not load the local interface. Reopen the app to try again.");
    g_warning("Local WebKit load failed (%s:%d): %s", g_quark_to_string(error->domain), error->code, error->message);
    return TRUE;
}

static void process_terminated(WebKitWebView *view, WebKitWebProcessTerminationReason reason,
                               gpointer data) {
    (void) view;
    Desktop *desktop = data;
    desktop->load_error = TRUE;
    g_clear_handle_id(&desktop->load_timeout, g_source_remove);
    g_warning("WebKit web process terminated (reason %d).", (int) reason);
    g_autofree gchar *message = app_locale_text(desktop->locale, "nativeTerminated",
        "The PTT window stopped responding. Close and reopen the app.");
    display_error(GTK_WINDOW(desktop->window), desktop->locale, message);
}

int main(int argc, char **argv) {
    if (argc == 2 && g_str_equal(argv[1], "--version")) {
        g_print("%s %s (WebKitGTK %u.%u.%u)\n", APP_NAME, APP_VERSION,
                webkit_get_major_version(), webkit_get_minor_version(), webkit_get_micro_version());
        return 0;
    }
    const gboolean diagnostics = argc == 2 && g_str_equal(argv[1], "--diagnostica-audio");
    if (diagnostics) {
        argc = 1;
        argv[1] = NULL;
    }
    if (!gtk_init_check(&argc, &argv)) {
        g_printerr("Apri l’AppImage dalla sessione grafica di Linux.\n");
        return 1;
    }

    g_set_application_name(APP_NAME);
    const char *web_root = g_getenv("PTT_WEB_ROOT");
    g_autoptr(AppLocale) locale = app_locale_new(web_root);
    if (!web_root || !g_file_test(web_root, G_FILE_TEST_IS_DIR)) {
        g_autofree gchar *message = app_locale_text(locale, "nativeFiles",
            "The interface files are missing. Reopen the complete AppImage.");
        display_error(NULL, locale, message);
        return 1;
    }

    Desktop desktop = { .web_root = web_root, .locale = locale };
    g_autoptr(SoupServer) server = soup_server_new(NULL, NULL);
    g_autoptr(GError) error = NULL;
    if (!start_local_server(server, &desktop, &error)) {
        g_autofree gchar *summary = app_locale_text(locale, "nativeServer", "Could not start the local interface.");
        g_autofree gchar *message = g_strconcat(summary, " ", error->message, NULL);
        display_error(NULL, locale, message);
        return 1;
    }

    desktop.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(desktop.window), APP_NAME " · Zello Work");
    gtk_window_set_default_size(GTK_WINDOW(desktop.window), ACCESS_WIDTH, ACCESS_HEIGHT);
    gtk_widget_set_size_request(desktop.window, ACCESS_MIN_WIDTH, ACCESS_MIN_HEIGHT);
    const char *icon = g_getenv("PTT_APP_ICON");
    if (icon) gtk_window_set_icon_from_file(GTK_WINDOW(desktop.window), icon, NULL);

    g_autoptr(WebKitWebContext) context = webkit_web_context_new_ephemeral();
    WebKitWebView *view = WEBKIT_WEB_VIEW(webkit_web_view_new_with_context(context));
    g_autoptr(Playback) playback = playback_new(view, diagnostics);
    if (!preferences_attach(view, GTK_WINDOW(desktop.window), desktop.page_url, locale)) {
        g_warning("Impossibile attivare i profili e la modalità mini.");
    }
    webkit_settings_set_enable_media_stream(webkit_web_view_get_settings(view), TRUE);
    GtkWidget *overlay = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(overlay), GTK_WIDGET(view));
    desktop.loading = gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(desktop.loading), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(desktop.loading), 38);
    gtk_label_set_justify(GTK_LABEL(desktop.loading), GTK_JUSTIFY_CENTER);
    gtk_widget_set_halign(desktop.loading, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(desktop.loading, GTK_ALIGN_CENTER);
    show_loading_status(&desktop, "loading", "Loading…");
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), desktop.loading);
    gtk_container_add(GTK_CONTAINER(desktop.window), overlay);
    g_signal_connect(desktop.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(view, "permission-request", G_CALLBACK(request_permission), &desktop);
    g_signal_connect(view, "decide-policy", G_CALLBACK(decide_navigation), &desktop);
    g_signal_connect(view, "load-changed", G_CALLBACK(load_changed), &desktop);
    g_signal_connect(view, "load-failed", G_CALLBACK(load_failed), &desktop);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(process_terminated), &desktop);
    gtk_widget_show_all(desktop.window);
    desktop.load_timeout = g_timeout_add_seconds(8, initial_load_slow, &desktop);
    webkit_web_view_load_uri(view, desktop.page_url);
    gtk_main();

    g_clear_handle_id(&desktop.load_timeout, g_source_remove);
    soup_server_disconnect(server);
    g_free(desktop.authority);
    g_free(desktop.page_url);
    return 0;
}
