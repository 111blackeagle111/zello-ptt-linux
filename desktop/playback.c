#include "playback.h"

#include <math.h>
#include <string.h>

enum {
    MAX_TRACKS = 8,
    MAX_FRAME_BYTES = 8192 * 4,
    MAX_BASE64_BYTES = 4 * ((MAX_FRAME_BYTES + 2) / 3),
    MAX_QUEUED_BYTES = 1024 * 1024,
    PLAYBACK_STARTUP_BUFFER_MS = 320,
    PLAYBACK_PROGRESS_TIMEOUT_MS = 5000,
};

struct Playback {
    WebKitWebView *view;
    WebKitUserContentManager *manager;
    GHashTable *tracks;
    GHashTable *failed_tracks;
    gboolean diagnostics;
    gboolean output_failed;
};

typedef struct {
    grefcount references;
    Playback *owner;
    guint32 id;
    guint rate;
    GSubprocess *process;
    GCancellable *cancel;
    GQueue queue;
    gsize queued_bytes;
    guint64 received_bytes;
    guint64 written_bytes;
    guint64 dropped_bytes;
    guint64 active_samples;
    float peak;
    guint startup_timer;
    guint progress_timer;
    gboolean writing;
    gboolean end_received;
    gboolean closing;
} Track;

typedef struct {
    Track *track;
    GBytes *bytes;
} PendingWrite;

static void output_error(Playback *playback) {
    playback->output_failed = TRUE;
    webkit_web_view_evaluate_javascript(playback->view,
        "window.dispatchEvent(new Event('ptt-output-error'))", -1, NULL, NULL, NULL, NULL, NULL);
}

static void output_recovered(Playback *playback) {
    if (!playback->output_failed) return;
    playback->output_failed = FALSE;
    webkit_web_view_evaluate_javascript(playback->view,
        "window.dispatchEvent(new Event('ptt-output-recovered'))", -1, NULL, NULL, NULL, NULL, NULL);
}

static void trace_track(Track *track, const char *event) {
    if (!track->owner->diagnostics) return;
    g_printerr("ptt-audio t=%" G_GINT64_FORMAT " rx-output %s track=%u rate=%u received=%" G_GUINT64_FORMAT
        " written=%" G_GUINT64_FORMAT " discarded=%" G_GUINT64_FORMAT " queued=%zu"
        " active_samples=%" G_GUINT64_FORMAT " peak=%.6f\n",
        g_get_monotonic_time(), event, track->id, track->rate, track->received_bytes,
        track->written_bytes, track->dropped_bytes, track->queued_bytes, track->active_samples, track->peak);
}

static void measure_pcm(Track *track, GBytes *pcm) {
    gsize size;
    const guint8 *data = g_bytes_get_data(pcm, &size);
    for (gsize offset = 0; offset < size; offset += sizeof(float)) {
        float sample;
        memcpy(&sample, data + offset, sizeof(sample));
        if (!isfinite(sample)) continue;
        const float amplitude = fabsf(sample);
        if (amplitude > track->peak) track->peak = amplitude;
        if (amplitude > 0.001f) track->active_samples++;
    }
}

static void report_track_failure(Playback *playback, guint32 id) {
    if (g_hash_table_add(playback->failed_tracks, GUINT_TO_POINTER(id))) output_error(playback);
}

static Track *track_ref(Track *track) {
    g_ref_count_inc(&track->references);
    return track;
}

static void track_unref(gpointer data) {
    Track *track = data;
    if (!g_ref_count_dec(&track->references)) return;
    g_queue_clear_full(&track->queue, (GDestroyNotify) g_bytes_unref);
    g_object_unref(track->cancel);
    g_object_unref(track->process);
    g_free(track);
}

static void stop_progress_timer(Track *track) {
    if (!track->progress_timer) return;
    g_source_remove(track->progress_timer);
    track->progress_timer = 0;
}

static void detach_track(Track *track) {
    Playback *owner = track->owner;
    g_clear_handle_id(&track->startup_timer, g_source_remove);
    stop_progress_timer(track);
    g_cancellable_cancel(track->cancel);
    track->owner = NULL;
    g_hash_table_remove(owner->tracks, GUINT_TO_POINTER(track->id));
}

static void report_process_failure(Track *track) {
    if (track->end_received) output_error(track->owner);
    else report_track_failure(track->owner, track->id);
}

static void fail_track(Track *track, const char *event) {
    trace_track(track, event);
    report_process_failure(track);
    g_subprocess_force_exit(track->process);
    detach_track(track);
}

static gboolean progress_timed_out(gpointer data) {
    Track *track = data;
    track->progress_timer = 0;
    fail_track(track, track->closing ? "drain-timeout" : "write-timeout");
    return G_SOURCE_REMOVE;
}

static void watch_progress(Track *track) {
    track->progress_timer = g_timeout_add_full(G_PRIORITY_DEFAULT, PLAYBACK_PROGRESS_TIMEOUT_MS,
        progress_timed_out, track_ref(track), track_unref);
}

static void process_exited(GObject *object, GAsyncResult *result, gpointer data) {
    Track *track = data;
    gboolean success = g_subprocess_wait_check_finish(G_SUBPROCESS(object), result, NULL);
    if (track->owner) {
        trace_track(track, success && track->closing ? "drained" : "process-error");
        if (!success || !track->closing) report_process_failure(track);
        else if (track->written_bytes > 0) output_recovered(track->owner);
        detach_track(track);
    }
    track_unref(track);
}

static void pump_track(Track *track);

static void write_finished(GObject *object, GAsyncResult *result, gpointer data) {
    PendingWrite *write = data;
    Track *track = write->track;
    gboolean success = g_output_stream_write_all_finish(G_OUTPUT_STREAM(object), result, NULL, NULL);
    track->writing = FALSE;
    if (track->owner) {
        stop_progress_timer(track);
        if (success) {
            track->written_bytes += g_bytes_get_size(write->bytes);
            pump_track(track);
        } else {
            fail_track(track, "write-error");
        }
    }
    g_bytes_unref(write->bytes);
    track_unref(track);
    g_free(write);
}

static void pump_track(Track *track) {
    if (track->writing || track->closing) return;
    if (track->startup_timer) {
        if (!track->end_received) return;
        g_clear_handle_id(&track->startup_timer, g_source_remove);
    }
    GOutputStream *pipe = g_subprocess_get_stdin_pipe(track->process);
    GBytes *bytes = g_queue_pop_head(&track->queue);
    if (!bytes) {
        if (track->end_received) {
            trace_track(track, "pipe-eof");
            track->closing = TRUE;
            watch_progress(track);
            g_output_stream_close_async(pipe, G_PRIORITY_DEFAULT, track->cancel, NULL, NULL);
        }
        return;
    }
    PendingWrite *write = g_new(PendingWrite, 1);
    *write = (PendingWrite) { track_ref(track), bytes };
    gsize size;
    gconstpointer buffer = g_bytes_get_data(bytes, &size);
    track->queued_bytes -= size;
    track->writing = TRUE;
    watch_progress(track);
    g_output_stream_write_all_async(pipe, buffer, size, G_PRIORITY_DEFAULT, track->cancel, write_finished, write);
}

static gboolean startup_buffer_ready(gpointer data) {
    Track *track = data;
    track->startup_timer = 0;
    trace_track(track, "startup-buffer-ready");
    pump_track(track);
    return G_SOURCE_REMOVE;
}

static Track *start_track(Playback *playback, guint32 id, guint rate) {
    if (g_hash_table_size(playback->tracks) >= MAX_TRACKS) {
        report_track_failure(playback, id);
        return NULL;
    }
    g_autofree char *rate_arg = g_strdup_printf("--rate=%u", rate);
    const GSubprocessFlags flags = playback->diagnostics ? G_SUBPROCESS_FLAGS_STDIN_PIPE
        : G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE;
    GSubprocess *process = g_subprocess_new(flags, NULL,
        "pacat", "--playback", "--raw", "--format=float32le", rate_arg, "--channels=1",
        "--latency-msec=120", "--client-name=Zello PTT Linux", "--stream-name=Ricezione Zello Work",
        playback->diagnostics ? "--verbose" : NULL, NULL);
    if (!process) {
        report_track_failure(playback, id);
        return NULL;
    }
    Track *track = g_new0(Track, 1);
    g_ref_count_init(&track->references);
    track->owner = playback;
    track->id = id;
    track->rate = rate;
    track->process = process;
    track->cancel = g_cancellable_new();
    g_hash_table_insert(playback->tracks, GUINT_TO_POINTER(id), track);
    g_subprocess_wait_check_async(process, NULL, process_exited, track_ref(track));
    // Packet bursts can start before the following frames catch up.
    track->startup_timer = g_timeout_add_full(G_PRIORITY_DEFAULT, PLAYBACK_STARTUP_BUFFER_MS,
        startup_buffer_ready, track_ref(track), track_unref);
    return track;
}

static void clear_tracks(Playback *playback) {
    GHashTableIter iterator;
    gpointer value;
    g_hash_table_iter_init(&iterator, playback->tracks);
    while (g_hash_table_iter_next(&iterator, NULL, &value)) {
        Track *track = value;
        trace_track(track, "cleared");
        g_clear_handle_id(&track->startup_timer, g_source_remove);
        stop_progress_timer(track);
        track->owner = NULL;
        g_cancellable_cancel(track->cancel);
        g_subprocess_force_exit(track->process);
        g_hash_table_iter_remove(&iterator);
    }
    g_hash_table_remove_all(playback->failed_tracks);
}

static GBytes *decode_pcm(JSCValue *message) {
    g_autoptr(JSCValue) audio = jsc_value_object_get_property(message, "pcmBase64");
    if (!jsc_value_is_string(audio)) return NULL;
    g_autofree char *encoded = jsc_value_to_string(audio);
    const gsize length = strlen(encoded);
    if (length == 0 || length > MAX_BASE64_BYTES || length % 4 != 0) return NULL;
    const gsize data_length = strspn(encoded, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");
    if (length - data_length > 2 || strspn(encoded + data_length, "=") != length - data_length) return NULL;
    gsize size;
    g_autofree guchar *pcm = g_base64_decode(encoded, &size);
    if (!pcm || size == 0 || size > MAX_FRAME_BYTES || size % 4 != 0) return NULL;
    return g_bytes_new_take(g_steal_pointer(&pcm), size);
}

static void receive_audio_value(Playback *playback, JSCValue *message) {
    if (!jsc_value_is_object(message)) return;

    if (playback->diagnostics) {
        g_autoptr(JSCValue) trace = jsc_value_object_get_property(message, "trace");
        if (jsc_value_is_string(trace)) {
            g_autofree char *line = jsc_value_to_string(trace);
            const gsize size = strlen(line);
            if (size <= 240 && strspn(line, "abcdefghijklmnopqrstuvwxyz0123456789-_= ") == size) {
                g_printerr("ptt-audio t=%" G_GINT64_FORMAT " %s\n", g_get_monotonic_time(), line);
            }
            return;
        }
    }

    g_autoptr(JSCValue) clear = jsc_value_object_get_property(message, "clear");
    if (jsc_value_is_boolean(clear) && jsc_value_to_boolean(clear)) {
        clear_tracks(playback);
        return;
    }
    g_autoptr(JSCValue) track_value = jsc_value_object_get_property(message, "track");
    if (!jsc_value_is_number(track_value)) return;
    double number = jsc_value_to_double(track_value);
    if (!(number >= 0 && number <= G_MAXUINT32) || (guint32) number != number) return;
    guint32 id = (guint32) number;
    Track *track = g_hash_table_lookup(playback->tracks, GUINT_TO_POINTER(id));

    g_autoptr(JSCValue) end = jsc_value_object_get_property(message, "end");
    if (jsc_value_is_boolean(end) && jsc_value_to_boolean(end)) {
        g_hash_table_remove(playback->failed_tracks, GUINT_TO_POINTER(id));
        if (track && !track->end_received) {
            track->end_received = TRUE;
            pump_track(track);
        }
        return;
    }
    if ((track && track->end_received) || g_hash_table_contains(playback->failed_tracks, GUINT_TO_POINTER(id))) return;

    g_autoptr(JSCValue) rate_value = jsc_value_object_get_property(message, "rate");
    if (!jsc_value_is_number(rate_value)) return;
    double rate = jsc_value_to_double(rate_value);
    if (rate != 24000 && rate != 48000) return;
    if (track && track->rate != (guint) rate) return;
    g_autoptr(GBytes) pcm = decode_pcm(message);
    if (!pcm) return;
    if (!track) track = start_track(playback, id, (guint) rate);
    if (!track) return;

    const gsize size = g_bytes_get_size(pcm);
    track->received_bytes += size;
    if (playback->diagnostics) measure_pcm(track, pcm);
    while (track->queued_bytes + size > MAX_QUEUED_BYTES) {
        GBytes *old = g_queue_pop_head(&track->queue);
        const gsize dropped = g_bytes_get_size(old);
        track->queued_bytes -= dropped;
        track->dropped_bytes += dropped;
        g_bytes_unref(old);
    }
    g_queue_push_tail(&track->queue, g_steal_pointer(&pcm));
    track->queued_bytes += size;
    pump_track(track);
}

static void receive_audio(WebKitUserContentManager *manager, WebKitJavascriptResult *result, gpointer data) {
    (void) manager;
    receive_audio_value(data, webkit_javascript_result_get_js_value(result));
}

Playback *playback_new(WebKitWebView *view, gboolean diagnostics) {
    WebKitUserContentManager *manager = webkit_web_view_get_user_content_manager(view);
    Playback *playback = g_new(Playback, 1);
    *playback = (Playback) {
        .view = view,
        .manager = g_object_ref(manager),
        .tracks = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, track_unref),
        .failed_tracks = g_hash_table_new(g_direct_hash, g_direct_equal),
        .diagnostics = diagnostics,
    };
    g_signal_connect(manager, "script-message-received::pttAudio", G_CALLBACK(receive_audio), playback);
    webkit_user_content_manager_register_script_message_handler(manager, "pttAudio");
    if (diagnostics) {
        WebKitUserScript *script = webkit_user_script_new("globalThis.pttAudioDiagnostics = true;",
            WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL);
        webkit_user_content_manager_add_script(manager, script);
        webkit_user_script_unref(script);
    }
    return playback;
}

void playback_free(Playback *playback) {
    g_signal_handlers_disconnect_by_data(playback->manager, playback);
    webkit_user_content_manager_unregister_script_message_handler(playback->manager, "pttAudio");
    g_object_unref(playback->manager);
    clear_tracks(playback);
    g_hash_table_unref(playback->tracks);
    g_hash_table_unref(playback->failed_tracks);
    g_free(playback);
}
