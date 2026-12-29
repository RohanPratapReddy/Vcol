//! The numbers of vcol/src/backend/fs/fs.h: change both together.
pub const NAME_MOST: usize = 1024;
pub const TARGET_MOST: usize = 32_767;
/// Bytes of a file that stands in the tree itself.
pub const SMALL_MOST: usize = 256;
/// Folders above an entry.
pub const DEEP_MOST: usize = 1024;
/// Nodes of a branch, and pieces of a row.
pub const NODES_MOST: usize = 1024;
pub const LEVELS_MOST: u32 = 6;
pub const BLOB_MOST: u32 = 16 << 20;
pub const SIZE_MOST: u64 = 1 << 60;
pub const ID_MOST: u64 = 1 << 62;
/// Bytes of the name of an extended attribute, of its value, and of all at one entry together; and how many.
pub const ATTR_NAME_MOST: usize = 255;
pub const ATTR_MOST: usize = 64 << 10;
pub const ATTRS_MOST: usize = 1 << 20;
pub const ATTRS_COUNT: usize = 4096;
/// Older versions of a file, and names of one.
pub const VERSIONS_MOST: usize = 1000;
pub const NAMES_MOST: u64 = 65_000;
/// A group in a group in a group ..
pub const GROUPS_DEEP: u32 = 16;
/// The branch with the entries of "/".
pub const ROOT: u64 = 1;
/// Ids below this one have a meaning of their own.
pub const FIRST: u64 = 16;
pub const ADMIN: u64 = 1;
pub const EVERYBODY: u64 = 2;
/// Rows of one table of users or rules.
pub const PEOPLE_MOST: u32 = 1_000_000;
/// Bytes of a copy that C may hand over: a branch full of the longest names and targets is smaller.
pub const COPY_MOST: usize = 256 << 20;
