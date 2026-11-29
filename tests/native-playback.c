#define webkit_web_view_evaluate_javascript capture_notification
#include "../desktop/playback.c"
#undef webkit_web_view_evaluate_javascript

static unsigned notifications;
static unsigned recoveries;

void capture_notification(WebKitWebView *view, const char *script, gssize length,
                          const char *world, const char *uri, GCancellable *cancel,
                          GAsyncReadyCallback callback, gpointer data) {
    (void) view;
    (void) length;
    (void) world;
    (void) uri;
    (void) cancel;
    (void) callback;
    (void) data;
    if (strstr(script, "ptt-output-recovered")) recoveries++;
    else {
        g_assert_nonnull(strstr(script, "ptt-output-error"));
        notifications++;
    }
}

static void submit(Playback *playback, JSCContext *context, const char *json) {
    g_autoptr(JSCValue) value = jsc_value_new_from_json(context, json);
    g_assert_nonnull(value);
    receive_audio_value(playback, value);
}

static void feed(Playback *playback, JSCContext *context, unsigned id, unsigned rate,
                 const float *samples, gsize count) {
    g_autofree char *pcm = g_base64_encode((const guchar *) samples, count * sizeof(float));
    g_autofree char *json = g_strdup_printf("{\"track\":%u,\"rate\":%u,\"pcmBase64\":\"%s\"}", id, rate, pcm);
    submit(playback, context, json);
}

static void end(Playback *playback, JSCContext *context, unsigned id) {
    g_autofree char *json = g_strdup_printf("{\"track\":%u,\"end\":true}", id);
    submit(playback, context, json);
}

static void wait_for_idle(Playback *playback) {
    const gint64 deadline = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
    while (g_hash_table_size(playback->tracks) && g_get_monotonic_time() < deadline) {
        if (!g_main_context_iteration(NULL, FALSE)) g_usleep(1000);
    }
    g_assert_cmpuint(g_hash_table_size(playback->tracks), ==, 0);
}

static void assert_capture(unsigned rate, const float *expected, gsize size) {
    g_autofree char *name = g_strdup_printf("%u.pcm", rate);
    g_autofree char *path = g_build_filename(g_getenv("PTT_TEST_DIR"), name, NULL);
    g_autofree char *bytes = NULL;
    gsize length;
    g_assert_true(g_file_get_contents(path, &bytes, &length, NULL));
    g_assert_cmpuint(length, ==, size);
    g_assert_cmpmem(bytes, length, expected, size);
}

static void healthy(Playback *playback, JSCContext *context) {
    const float low[] = { 0.25f, 0.5f, 0.75f };
    const float high[] = { -0.25f, -0.5f, -0.75f };
    submit(playback, context, "{\"track\":0,\"rate\":24000,\"pcmBase64\":\"????\"}");
    submit(playback, context, "{\"track\":0,\"rate\":24000,\"pcmBase64\":\"AAAA\"}");
    g_assert_cmpuint(g_hash_table_size(playback->tracks), ==, 0);

    feed(playback, context, 1, 24000, low, 1);
    feed(playback, context, 2, 48000, high, G_N_ELEMENTS(high));
    feed(playback, context, 1, 24000, low + 1, 2);
    Track *first = g_hash_table_lookup(playback->tracks, GUINT_TO_POINTER(1));
    g_assert_cmpuint(first->startup_timer, !=, 0);
    g_assert_cmpuint(first->queued_bytes, ==, sizeof low);
    g_assert_false(first->writing);
    end(playback, context, 1);
    g_assert_cmpuint(first->startup_timer, ==, 0);
    end(playback, context, 1);
    end(playback, context, 2);
    wait_for_idle(playback);
    assert_capture(24000, low, sizeof low);
    assert_capture(48000, high, sizeof high);
    g_assert_cmpuint(notifications, ==, 0);
    g_assert_cmpuint(recoveries, ==, 0);
}

static void buffered(Playback *playback, JSCContext *context) {
    const float audio[] = { 0.25f, 0.5f, -0.75f };
    const gint64 start = g_get_monotonic_time();
    feed(playback, context, 1, 24000, audio, 2);
    Track *track = g_hash_table_lookup(playback->tracks, GUINT_TO_POINTER(1));
    g_assert_nonnull(track);
    g_assert_cmpuint(track->startup_timer, !=, 0);
    g_assert_cmpuint(track->written_bytes, ==, 0);
    while (track->startup_timer && g_get_monotonic_time() - start < 2 * G_TIME_SPAN_SECOND) {
        if (!g_main_context_iteration(NULL, FALSE)) g_usleep(1000);
    }
    g_assert_cmpuint(track->startup_timer, ==, 0);
    g_assert_cmpint(g_get_monotonic_time() - start, >=, PLAYBACK_STARTUP_BUFFER_MS * 1000);
    feed(playback, context, 1, 24000, audio + 2, 1);
    end(playback, context, 1);
    wait_for_idle(playback);
    assert_capture(24000, audio, sizeof audio);
    g_assert_cmpuint(notifications, ==, 0);
}

static void failure(Playback *playback, JSCContext *context) {
    const float audio[] = { 0.25f };
    for (unsigned i = 0; i < 25; i++) {
        feed(playback, context, 7, 24000, audio, 1);
        wait_for_idle(playback);
    }
    g_assert_cmpuint(notifications, ==, 1);
    end(playback, context, 7);
    g_assert_cmpuint(g_hash_table_size(playback->failed_tracks), ==, 0);
    feed(playback, context, 8, 24000, audio, 1);
    wait_for_idle(playback);
    g_assert_cmpuint(notifications, ==, 2);
}

static void stalled(Playback *playback, JSCContext *context) {
    const float audio[] = { 0.25f, -0.5f };
    for (unsigned id = 0; id < MAX_TRACKS - 1; id++) {
        feed(playback, context, id, 48000, audio, G_N_ELEMENTS(audio));
        end(playback, context, id);
    }
    static float large_frame[MAX_FRAME_BYTES / sizeof(float)];
    for (unsigned i = 0; i < 24; i++) {
        feed(playback, context, MAX_TRACKS - 1, 48000, large_frame, G_N_ELEMENTS(large_frame));
    }
    feed(playback, context, MAX_TRACKS, 48000, audio, G_N_ELEMENTS(audio));
    feed(playback, context, MAX_TRACKS, 48000, audio, G_N_ELEMENTS(audio));
    g_assert_cmpuint(notifications, ==, 1);
    wait_for_idle(playback);
    g_assert_cmpuint(notifications, ==, MAX_TRACKS + 1);
    g_assert_cmpuint(recoveries, ==, 0);
    feed(playback, context, MAX_TRACKS + 1, 24000, audio, G_N_ELEMENTS(audio));
    end(playback, context, MAX_TRACKS + 1);
    wait_for_idle(playback);
    assert_capture(24000, audio, sizeof audio);
    g_assert_cmpuint(recoveries, ==, 1);
    feed(playback, context, MAX_TRACKS + 2, 24000, audio, G_N_ELEMENTS(audio));
    end(playback, context, MAX_TRACKS + 2);
    wait_for_idle(playback);
    g_assert_cmpuint(recoveries, ==, 1);
}

int main(int argc, char **argv) {
    g_assert_cmpint(argc, ==, 2);
    Playback playback = {
        .tracks = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, track_unref),
        .failed_tracks = g_hash_table_new(g_direct_hash, g_direct_equal),
        .diagnostics = g_getenv("PTT_TEST_LEVELS") != NULL,
    };
    g_autoptr(JSCContext) context = jsc_context_new();
    if (g_str_equal(argv[1], "healthy")) healthy(&playback, context);
    else if (g_str_equal(argv[1], "buffered")) buffered(&playback, context);
    else if (g_str_equal(argv[1], "stalled")) stalled(&playback, context);
    else failure(&playback, context);
    clear_tracks(&playback);
    g_hash_table_unref(playback.tracks);
    g_hash_table_unref(playback.failed_tracks);
    g_print("Native playback: %s passed\n", argv[1]);
    return 0;
}
