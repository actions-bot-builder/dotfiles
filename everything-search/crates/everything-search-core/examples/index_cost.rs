//! Temporary: time refresh ticks and the arena load on the real index.

use everything_search_core::hdd_index::{
    configured_db_path, open_db, refresh_changed_directories, reload_in_memory_index,
};
use std::time::Instant;

fn main() {
    let Some(db_path) = configured_db_path() else {
        eprintln!("no db path");
        return;
    };
    println!("db: {}", db_path.display());

    let t = Instant::now();
    reload_in_memory_index(&db_path);
    println!("arena load: {:?}", t.elapsed());

    let conn = match open_db(&db_path) {
        Ok(conn) => conn,
        Err(e) => {
            eprintln!("open: {e}");
            return;
        }
    };

    for tick in 1..=5 {
        let t = Instant::now();
        let report = refresh_changed_directories(&conn).unwrap();
        println!(
            "tick {tick}: {:?} (added {}, removed {})",
            t.elapsed(),
            report.added.len(),
            report.removed.len()
        );
    }

    // A refresh-shaped lookup: one directory's direct entries through dir_id.
    let conn2 = match everything_search_core::hdd_index::open_db_readonly(&db_path) {
        Some(c) => c,
        None => return,
    };
    for dir in ["/home/testuser", "/home/testuser/.config", "/tmp"] {
        let t = Instant::now();
        let count: i64 = conn2
            .query_row(
                "SELECT COUNT(*) FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id
                  WHERE f.deleted = 0 AND d.path = ?1",
                rusqlite::params![dir],
                |row| row.get(0),
            )
            .unwrap();
        println!("diff query {dir}: {count} rows in {:?}", t.elapsed());
    }
}
