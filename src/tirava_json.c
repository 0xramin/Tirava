#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include "yyjson.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#include "tirava_internal.h"

static char *dup_str_n(const char *s, size_t len) {
    char *copy = (char *)malloc(len + 1);
    if (!copy) return NULL;
    if (len > 0 && s) {
        memcpy(copy, s, len);
    }
    copy[len] = '\0';
    return copy;
}

void tirava_word_list_free(tirava_word_list_t *list) {
    if (!list) return;
    if (list->items) {
        for (size_t i = 0; i < list->count; i++) {
            free(list->items[i].text);
        }
        free(list->items);
    }
    list->items = NULL;
    list->count = 0;
}

void tirava_event_free(tirava_event_t *ev) {
    if (!ev) return;
    tirava_word_list_free(&ev->words);
    tirava_word_list_free(&ev->open);
    tirava_word_list_free(&ev->tail);
    free(ev->batch_path);
    free(ev->message);
    memset(ev, 0, sizeof(*ev));
}

static bool parse_words_array(yyjson_val *arr, tirava_word_list_t *out) {
    out->items = NULL;
    out->count = 0;
    if (!arr || !yyjson_is_arr(arr)) return true;

    size_t n = yyjson_arr_size(arr);
    if (n == 0) return true;

    tirava_word_t *items = (tirava_word_t *)calloc(n, sizeof(tirava_word_t));
    if (!items) return false;

    size_t idx = 0;
    size_t max = 0;
    yyjson_val *val = NULL;
    size_t written = 0;
    yyjson_arr_foreach(arr, idx, max, val) {
        if (!yyjson_is_obj(val)) continue;
        yyjson_val *v_text = yyjson_obj_get(val, "text");
        yyjson_val *v_start = yyjson_obj_get(val, "start");
        yyjson_val *v_end = yyjson_obj_get(val, "end");
        yyjson_val *v_join = yyjson_obj_get(val, "join");

        const char *txt = yyjson_is_str(v_text) ? yyjson_get_str(v_text) : "";
        size_t txt_len = yyjson_is_str(v_text) ? yyjson_get_len(v_text) : 0;
        items[written].text = dup_str_n(txt, txt_len);
        if (!items[written].text) {
            out->items = items;
            out->count = written;
            tirava_word_list_free(out);
            return false;
        }
        items[written].start = yyjson_is_num(v_start) ? (float)yyjson_get_num(v_start) : 0.0f;
        items[written].end = yyjson_is_num(v_end) ? (float)yyjson_get_num(v_end) : 0.0f;
        items[written].join = yyjson_is_bool(v_join) ? yyjson_get_bool(v_join) : false;
        written++;
    }

    out->items = items;
    out->count = written;
    return true;
}

bool tirava_parse_session_events(const char *json, tirava_event_t **out_events, size_t *out_count) {
    *out_events = NULL;
    *out_count = 0;
    if (!json || json[0] == '\0') return true;

    yyjson_doc *doc = yyjson_read(json, strlen(json), 0);
    if (!doc) return false;

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_arr(root)) {
        yyjson_doc_free(doc);
        return false;
    }

    size_t n = yyjson_arr_size(root);
    if (n == 0) {
        yyjson_doc_free(doc);
        return true;
    }

    tirava_event_t *events = (tirava_event_t *)calloc(n, sizeof(tirava_event_t));
    if (!events) {
        yyjson_doc_free(doc);
        return false;
    }

    size_t idx = 0;
    size_t max = 0;
    yyjson_val *obj = NULL;
    size_t written = 0;
    yyjson_arr_foreach(root, idx, max, obj) {
        if (!yyjson_is_obj(obj)) continue;
        yyjson_val *v_type = yyjson_obj_get(obj, "type");
        if (!yyjson_is_str(v_type)) continue;
        const char *type_str = yyjson_get_str(v_type);

        tirava_event_t *ev = &events[written];
        if (strcmp(type_str, "commit") == 0) {
            ev->type = TIRAVA_EVENT_COMMIT;
            if (!parse_words_array(yyjson_obj_get(obj, "words"), &ev->words)) goto oom;
            written++;
        } else if (strcmp(type_str, "replace") == 0) {
            ev->type = TIRAVA_EVENT_REPLACE;
            if (!parse_words_array(yyjson_obj_get(obj, "words"), &ev->words)) goto oom;
            written++;
        } else if (strcmp(type_str, "partial") == 0) {
            ev->type = TIRAVA_EVENT_PARTIAL;
            if (!parse_words_array(yyjson_obj_get(obj, "open"), &ev->open)) goto oom;
            if (!parse_words_array(yyjson_obj_get(obj, "tail"), &ev->tail)) goto oom;
            written++;
        } else if (strcmp(type_str, "eou") == 0) {
            ev->type = TIRAVA_EVENT_EOU;
            yyjson_val *v_at = yyjson_obj_get(obj, "at");
            yyjson_val *v_p = yyjson_obj_get(obj, "p");
            ev->at = yyjson_is_num(v_at) ? (float)yyjson_get_num(v_at) : 0.0f;
            ev->prob = yyjson_is_num(v_p) ? (float)yyjson_get_num(v_p) : 0.0f;
            written++;
        }
    }

    yyjson_doc_free(doc);
    *out_events = events;
    *out_count = written;
    return true;

oom:
    for (size_t i = 0; i <= written; i++) {
        tirava_event_free(&events[i]);
    }
    free(events);
    yyjson_doc_free(doc);
    return false;
}

bool tirava_parse_file_words(const char *json, tirava_word_list_t *out_words) {
    out_words->items = NULL;
    out_words->count = 0;
    if (!json || json[0] == '\0') return true;

    yyjson_doc *doc = yyjson_read(json, strlen(json), 0);
    if (!doc) return false;

    yyjson_val *root = yyjson_doc_get_root(doc);
    bool ok = parse_words_array(root, out_words);
    yyjson_doc_free(doc);
    return ok;
}
