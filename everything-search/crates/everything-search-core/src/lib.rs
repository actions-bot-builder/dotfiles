pub mod dolphin_status;
pub mod ffi;
pub mod hdd_index;
pub mod live_watch;
pub mod matching;
pub mod memory;
pub mod path_identity;
pub mod pipeline;
pub mod process;
pub mod search;

pub use matching::{parse_query, Matcher, ParsedQuery, TypeFilter};
pub use search::Backend;
