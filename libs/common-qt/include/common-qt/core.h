#pragma once

// Umbrella header for common-qt-core (for .cpp files; keep public .h files self-contained).
#include <common-qt/prelude.h>

#include <common-qt/api_error.h>
#include <common-qt/app_config.h>
#include <common-qt/async_asset_cache.h>
#include <common-qt/async_task.h>
#include <common-qt/auto_save_buffer.h>
#include <common-qt/chromium_bookmarks.h>
#include <common-qt/debouncer.h>
#include <common-qt/file_backup.h>
#include <common-qt/file_classification.h>
#include <common-qt/file_lock.h>
#include <common-qt/file_mtime_guard.h>
#include <common-qt/file_scan.h>
#include <common-qt/git_repository.h>
#include <common-qt/heap_footprint.h>
#include <common-qt/job_queue.h>
#include <common-qt/json_store.h>
#include <common-qt/lazy_reloader.h>
#include <common-qt/logging_network_access_manager.h>
#include <common-qt/lru_cache.h>
#include <common-qt/path_utils.h>
#include <common-qt/pending_network_tracker.h>
#include <common-qt/process_runner.h>
#include <common-qt/query_sequence.h>
#include <common-qt/recent_values.h>
#include <common-qt/rest_client.h>
#include <common-qt/shutdown_signal_watcher.h>
#include <common-qt/tag_names.h>
#include <common-qt/text_file_codec.h>
#include <common-qt/tree_utils.h>
