//! The messages of app.proto and vcolnet.proto, by hand. tests/proto.rs reads those two files and compares: a field that is only in one of the two places is an error there.

/// What a field may hold.
#[derive(Clone, Copy, Debug)]
pub enum Is {
    Bool,
    U32,
    U64,
    /// sint64: every 64 bits are a number.
    S64,
    F64,
    /// The types of a column: 0 to 9.
    Type,
    /// UTF-8 without a zero, of so many bytes at most.
    Text(u64),
    /// UTF-8; a zero may be in it: values of a table.
    Value(u64),
    Bytes(u64),
    /// So many bytes, or none.
    Exact(u64),
    In(&'static Message),
}

#[derive(Clone, Copy, Debug)]
pub struct Field {
    pub no: u32,
    pub name: &'static str,
    pub is: Is,
    /// 0: once at most. Else so many times.
    pub many: u32,
    /// Only between two computers.
    pub net: bool,
    /// One of these at most is there.
    pub one_of: bool,
}

#[derive(Debug)]
pub struct Message {
    pub name: &'static str,
    /// In the order of their numbers.
    pub fields: &'static [Field],
}

const fn f(no: u32, name: &'static str, is: Is) -> Field { Field { no, name, is, many: 0, net: false, one_of: false } }
const fn many(no: u32, name: &'static str, is: Is, many: u32) -> Field { Field { no, name, is, many, net: false, one_of: false } }
const fn net(no: u32, name: &'static str, is: Is) -> Field { Field { no, name, is, many: 0, net: true, one_of: false } }
const fn one(no: u32, name: &'static str, is: Is) -> Field { Field { no, name, is, many: 0, net: false, one_of: true } }

/// Names, codes, passwords.
const NAME: Is = Is::Text(64 << 10);
/// The longest path of Windows in UTF-8, and some.
const PATH: Is = Is::Text(128 << 10);
/// SQL, JSON, notes: as long as the message may be.
const TEXT: Is = Is::Text(u64::MAX);
const DATA: Is = Is::Bytes(u64::MAX);
const MANY: u32 = 1 << 20;
const ALL: u32 = u32::MAX;
use Is::{Bool, Exact, In, Type, F64, S64, U32, U64};

macro_rules! messages { ($($at:ident $name:literal [$($field:expr),* $(,)?])*) => { $(pub static $at: Message = Message { name: $name, fields: &[$($field),*] };)* } }

messages! {
    ASK "Ask" [
        f(1, "id", U64), one(2, "hello", In(&HELLO)), one(3, "list", In(&LIST)), one(4, "open", In(&OPEN)), one(5, "close", In(&CLOSE)), one(6, "query", In(&QUERY)), one(7, "page", In(&PAGE)),
        one(8, "drop", In(&DROP)), one(9, "cancel", In(&CANCEL)), one(10, "do", In(&DO)), one(11, "look", In(&LOOK)), one(12, "login", In(&LOGIN)), one(13, "password", In(&PASSWORD)),
        one(14, "logout", In(&LOGOUT)), one(15, "oauth_start", In(&OAUTH_START)), one(16, "oauth_wait", In(&OAUTH_WAIT)), one(17, "users", In(&USERS)), one(18, "user_set", In(&USER_SET)),
        one(19, "user_remove", In(&USER_REMOVE)), one(20, "take", In(&TAKE)), one(21, "part", In(&PART)), one(22, "work", In(&WORK)), one(23, "jobs", In(&JOBS)), one(24, "follow", In(&FOLLOW)),
        one(25, "servers", In(&SERVERS)), one(26, "server", In(&SERVER)),
        Field { no: 28, name: "ended", is: In(&ENDED), many: 0, net: true, one_of: true },
        one(29, "history", In(&HISTORY)), f(30, "quiet", Bool), one(31, "node", In(&NODE)), one(32, "autosave", In(&AUTOSAVE)), one(33, "view", In(&VIEW)), one(34, "link", In(&LINK)),
        one(35, "extern", In(&EXTERN)), one(36, "use", In(&USE)), one(37, "term", In(&TERM)), one(38, "search", In(&SEARCH)), one(39, "last", In(&LAST)),
    ]
    HELLO "Hello" [f(1, "code", Is::Text(1024)), f(2, "secret", Is::Text(1024))]
    LIST "List" [f(1, "folder", U32), f(2, "path", PATH), f(3, "all", Bool), f(4, "every", Bool)]
    OPEN "Open" [f(1, "folder", U32), f(2, "path", PATH), f(3, "create", Bool), net(4, "as", U32), f(5, "protect", Bool)]
    CLOSE "Close" [f(1, "file", U32)]
    QUERY "Query" [f(1, "file", U32), f(2, "sql", TEXT), many(3, "param", In(&VALUE), MANY), f(4, "change", Bool), f(5, "first", U64), f(6, "keep", Bool), f(7, "database", NAME)]
    PAGE "Page" [f(1, "file", U32), f(2, "result", U64), f(3, "from", U64), f(4, "count", U64)]
    DROP "Drop" [f(1, "file", U32), f(2, "result", U64)]
    CANCEL "Cancel" [f(1, "id", U64)]
    DO "Do" [f(1, "file", U32), f(2, "what", U32), f(3, "a", TEXT), f(4, "b", TEXT), f(5, "change", Bool)]
    LOOK "Look" [f(1, "file", U32), f(2, "on", Bool)]
    LOGIN "Login" [f(1, "name", NAME), f(2, "password", NAME)]
    PASSWORD "Password" [f(1, "was", NAME), f(2, "now", NAME)]
    LOGOUT "Logout" []
    OAUTH_START "OauthStart" [f(1, "provider", NAME), f(2, "link", Bool)]
    OAUTH_WAIT "OauthWait" []
    USERS "Users" []
    USER_SET "UserSet" [
        f(1, "user", U64), f(2, "name", NAME), f(3, "email", NAME), f(4, "password", NAME), f(5, "permissions", TEXT), f(6, "policies", TEXT), f(7, "status", U32), f(8, "must_change", Bool),
        f(9, "oauth_issuer", NAME), f(10, "oauth_subject", NAME), f(11, "net_key", NAME),
    ]
    USER_REMOVE "UserRemove" [f(1, "user", U64)]
    TAKE "Take" [f(1, "file", U32), f(2, "name", PATH), f(3, "size", U64), many(4, "piece", In(&PIECE), MANY), net(5, "mark", Exact(16))]
    PIECE "Piece" [f(1, "path", PATH), f(2, "size", U64)]
    PART "Part" [f(1, "file", U32), f(2, "take", U64), f(3, "data", DATA), net(4, "off", Bool)]
    WORK "Work" [f(1, "file", U32), f(2, "what", NAME), f(3, "take", U64), f(4, "json", TEXT), f(5, "folder", U32), f(6, "path", PATH), f(7, "note", TEXT)]
    JOBS "Jobs" []
    SERVERS "Servers" []
    SERVER "Server" [f(1, "do", U32), f(2, "no", U32), f(3, "name", NAME), f(4, "address", NAME), f(5, "key", PATH), f(6, "password", NAME), f(7, "peer", PATH)]
    ENDED "Ended" [f(1, "token", Exact(16)), f(2, "id", U64), f(3, "run", Exact(16)), f(4, "boot", U64)]
    FOLLOW "Follow" [f(1, "job", U64)]
    NODE "Node" [f(1, "file", U32), f(2, "do", U32), f(3, "folder", U32), f(4, "path", PATH), f(5, "node", NAME), f(6, "name", NAME)]
    LAST "Last" [f(1, "json", TEXT)]
    AUTOSAVE "Autosave" [f(1, "file", U32), f(2, "json", TEXT)]
    VIEW "View" [
        f(1, "view", U32), f(2, "do", U32), f(3, "folder", U32), f(4, "path", PATH), f(5, "place", PATH), f(6, "kind", NAME), f(7, "change", Bool), f(8, "make", Bool), f(9, "as", NAME),
        f(10, "password", NAME), f(11, "json", TEXT), f(12, "copy", PATH),
    ]
    SEARCH "Search" [f(1, "of", U32), f(2, "folder", U32), f(3, "path", PATH), f(4, "json", TEXT)]
    LINK "Link" [
        f(1, "folder", U32), f(2, "do", U32), f(3, "path", PATH), f(4, "place", PATH), f(5, "app", PATH), f(6, "name", PATH), f(7, "edit", Bool), f(8, "copy", PATH), f(9, "force", Bool),
    ]
    EXTERN "Extern" [
        f(1, "program", U32), f(2, "do", U32), f(3, "folder", U32), f(4, "path", PATH), f(5, "to_folder", U32), f(6, "to_path", PATH), f(7, "json", TEXT), f(8, "copy", PATH), f(9, "at", U64),
        f(10, "most", U32),
    ]
    USE "Use" [f(1, "of", NAME), f(2, "folder", U32), f(3, "path", PATH), f(4, "ask", TEXT), f(5, "to_folder", U32), f(6, "to_path", PATH), f(7, "data", DATA)]
    TERM "Term" [f(1, "term", U32), f(2, "do", U32), f(3, "cols", U32), f(4, "rows", U32), f(5, "folder", U32), f(6, "path", PATH), f(7, "data", DATA), f(8, "ask", Bool)]
    HISTORY "History" [f(1, "file", U32), f(2, "do", U32), f(3, "json", TEXT)]

    SAY "Say" [
        f(1, "id", U64), f(2, "end", Bool), one(3, "welcome", In(&WELCOME)), one(4, "entries", In(&ENTRIES)), one(5, "opened", In(&OPENED)), one(6, "head", In(&HEAD)), one(7, "batch", In(&BATCH)),
        one(8, "tail", In(&TAIL)), one(9, "fail", In(&FAIL)), one(10, "done", In(&DONE)), one(11, "changed", In(&CHANGED)), one(12, "signed_in", In(&SIGNED_IN)), one(13, "signed_out", In(&SIGNED_OUT)),
        one(14, "oauth", In(&OAUTH)), one(20, "progress", In(&PROGRESS)), one(21, "works", In(&WORKS)), one(22, "farther", In(&FARTHER)), one(23, "bytes", In(&BYTES)), one(24, "became", In(&BECAME)),
    ]
    WELCOME "Welcome" [f(1, "secret", NAME), f(2, "version", NAME), many(3, "folder", PATH, MANY), f(4, "sign_in", Bool), many(5, "provider", NAME, MANY)]
    SIGNED_IN "SignedIn" [f(1, "user", U64), f(2, "name", NAME), f(3, "permissions", TEXT), f(4, "must_change", Bool), f(5, "manage", Bool), f(6, "idle_ms", U64)]
    SIGNED_OUT "SignedOut" [f(1, "text", TEXT)]
    OAUTH "Oauth" [f(1, "url", TEXT)]
    ENTRY "Entry" [f(1, "path", PATH), f(2, "folder", Bool), f(3, "size", U64), f(4, "mtime_ms", S64)]
    ENTRIES "Entries" [many(1, "entry", In(&ENTRY), ALL)]
    OPENED "Opened" [f(1, "file", U32)]
    FAIL "Fail" [f(1, "code", S64), f(2, "text", TEXT), f(3, "rows", DATA), f(4, "cut", U32)]
    PROGRESS "Progress" [f(1, "phase", NAME), f(2, "done", U64), f(3, "total", U64)]
    WORKS "Works" [many(1, "one", In(&ONE), MANY)]
    ONE "One" [f(1, "job", U64), f(2, "note", TEXT), f(3, "heard", Bool), f(4, "state", U32)]
    DONE "Done" [f(1, "value", S64), f(2, "json", DATA)]
    TABLE "Table" [f(1, "database", NAME), f(2, "table", NAME)]
    CHANGED "Changed" [f(1, "file", U32), many(2, "table", In(&TABLE), ALL), f(3, "other", Bool)]
    FARTHER "Farther" [many(1, "server", In(&FAR), MANY), many(2, "key", In(&KEY), MANY), f(3, "all", Bool)]
    FAR "Far" [
        f(1, "no", U32), f(2, "name", NAME), f(3, "address", NAME), f(4, "hidden", Bool), f(5, "key", PATH), f(6, "state", U32), f(7, "rights", NAME), f(8, "text", TEXT), f(9, "used_ms", S64),
        f(10, "retry_ms", U64), f(12, "key_id", PATH), f(13, "fingerprint", NAME), f(14, "version", U32),
    ]
    KEY "Key" [f(1, "id", PATH), f(2, "name", NAME), f(3, "fingerprint", NAME), f(4, "locked", Bool), f(5, "folder", PATH)]
    BYTES "Bytes" [f(1, "path", PATH), f(2, "size", U64), f(3, "data", DATA)]
    BECAME "Became" [f(1, "state", U32), f(2, "say", DATA), f(3, "rows", Bool), f(4, "known", TEXT)]

    HEAD "Head" [many(1, "name", Is::Value(u64::MAX), ALL), f(2, "rows", U64)]
    TAIL "Tail" [f(1, "changed", U64), f(2, "last_id", S64), f(3, "notice", TEXT)]
    BATCH "Batch" [f(1, "rows", U32), many(2, "column", In(&COLUMN), ALL), f(3, "from", U64)]
    COLUMN "Column" [
        f(1, "type", Type), f(2, "nulls", DATA), one(3, "bools", In(&BOOLS)), one(4, "ints", In(&INTS)), one(5, "floats", In(&FLOATS)), one(6, "texts", In(&TEXTS)), one(7, "blobs", In(&BLOBS)),
        one(8, "mixed", In(&MIXED)),
    ]
    BOOLS "Bools" [many(1, "v", Bool, ALL)]
    INTS "Ints" [many(1, "v", S64, ALL)]
    FLOATS "Floats" [many(1, "v", F64, ALL)]
    TEXTS "Texts" [many(1, "v", Is::Value(u64::MAX), ALL)]
    BLOBS "Blobs" [many(1, "v", DATA, ALL)]
    MIXED "Mixed" [many(1, "v", In(&VALUE), ALL)]
    VALUE "Value" [
        one(1, "b", Bool), one(2, "i", S64), one(3, "f", F64), one(4, "decimal", Is::Value(u64::MAX)), one(5, "date", Is::Value(u64::MAX)), one(6, "text", Is::Value(u64::MAX)), one(7, "bytes", DATA),
        one(8, "json", Is::Value(u64::MAX)),
    ]
}

/// Kinds of questions that app.proto keeps free or no longer has: another version may know them, so they are answered and not taken for noise.
pub const KIND_MOST: u32 = 4095;
