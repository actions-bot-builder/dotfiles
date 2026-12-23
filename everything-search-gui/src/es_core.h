#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus

// C API types for Everything search engine results.

extern "C" {
#endif

typedef enum EsFileKind {
    ES_KIND_FILE = 0,
    ES_KIND_DIR = 1,
    ES_KIND_SYMLINK = 2,
    ES_KIND_SYMLINK_DIR = 3,
    ES_KIND_BROKEN_SYMLINK = 4,
    ES_KIND_HARDLINK = 5,
    ES_KIND_PIPE = 6,
    ES_KIND_SOCKET = 7,
    ES_KIND_BLOCK_DEV = 8,
    ES_KIND_CHAR_DEV = 9,
    ES_KIND_UNKNOWN = 10
} EsFileKind;

typedef enum EsDolphinStatus {
    ES_DOLPHIN_UNTRACKED = 0,
    ES_DOLPHIN_TRACKED = 1,
    ES_DOLPHIN_PENDING = 2,
    ES_DOLPHIN_CONFLICT = 3,
    ES_DOLPHIN_EXCLUDED = 4
} EsDolphinStatus;

typedef struct EsResultItem {
    const char *full_path;
    const char *name;
    const char *dir;
    const char *symlink_target;
    uint64_t size_bytes;
    int64_t mtime_sec;
    int64_t sort_time_sec;
    int32_t kind;
    int32_t dolphin_status;
    bool is_dir;
    bool deprioritized;
    bool match_priority;
    const uint8_t *full_path_bytes;
    size_t full_path_bytes_len;
} EsResultItem;

typedef struct EsSearchResultPayload {
    const EsResultItem *items;
    size_t count;
    size_t total_matched;
    double elapsed_sec;
    float stale_ratio;
    const char *warning_message;
    bool is_preview;
} EsSearchResultPayload;

typedef struct EsSearchRequest {
    const char *query;
    bool fuzzy;
    bool case_sensitive;
    bool folders_only;
    int32_t backend; // 0 = indexed with live fallback, 1 = live fd over all files, no exclusions
    uint32_t max_results;
} EsSearchRequest;

typedef void (*EsSearchCallback)(const EsSearchResultPayload *payload, void *user_data);

typedef struct EsSearchSession EsSearchSession;

const char *es_core_version(void);
void es_core_init(void);
void es_core_shutdown(void);
/// While false, background upkeep (warm-index stat sweeps, image OCR) parks.
/// The GUI calls this from its window activate/deactivate events so an
/// unfocused window does no background CPU work.
void es_set_ui_active(bool active);
/// Returns freed heap pages to the OS (no-op where unsupported). Cheap; call
/// it once a search has finished handing results to the UI.
void es_core_trim_memory(void);

/// An empty indexed query may deliver a saved snapshot followed by the warm results.
EsSearchSession *es_search_start(const EsSearchRequest *request, EsSearchCallback callback, void *user_data);
void es_search_cancel(EsSearchSession *session);
/// Returns once callbacks have released user_data. Call from outside the callback.
void es_search_free(EsSearchSession *session);

/// Reports paths the caller has already deleted, so the warm index stops
/// offering them instead of serving them back until its background sweep
/// reaches their directory. `paths` holds `count` NUL-terminated strings.
void es_report_removed_paths(const char *const *paths, size_t count);
/// Reports NUL-free POSIX path byte slices that the caller already deleted.
void es_report_removed_paths_bytes(const uint8_t *const *paths, const size_t *lengths, size_t count);

bool es_index_hdd(char **error_out);
/// The one-shot CLI crawl: skips building the query arena, which the exiting
/// process would only drop. The GUI keeps using es_index_hdd().
bool es_index_hdd_without_arena(char **error_out);
bool es_is_hdd_stale(void);
/// Entries held by the warm in-RAM index (0 while it is still loading).
size_t es_in_memory_index_len(void);

char *es_config_get_json(void);
bool es_config_set_json(const char *json_str, char **error_out);
/// Prepends \a query to the stored query history (deduped, newest first).
bool es_remember_query(const char *query, char **error_out);
void es_string_free(char *s);

#ifdef __cplusplus
}
#endif

