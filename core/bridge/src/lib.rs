//! The Jupiter editors' internal C interface: the functions declared in
//! `core/include/jupiter/core.h`, which the C++ view models call in process.
//!
//! - Not exported from a DLL and not versioned: it changes with the code (stack standard §1.1).
//!   An app's `core_c` is the versioned ABI for other programs.
//! - Strings cross as `jc_str` (UTF-8 pointer and byte length, not NUL-terminated). Input strings
//!   must be valid UTF-8. Document text is copied into a buffer the caller owns.
//! - An edit list is one allocation owning its edits and their text, freed by `jc_edit_list_free`.
//! - Every function catches panics and returns a status; `jc_last_error` describes a failure until
//!   the next failing call on the same thread.
//! - A document is used by one thread at a time. A save job runs on any thread.
//! - Positions are UTF-8 byte offsets, Scintilla's unit.

#![allow(clippy::missing_safety_doc)]

use std::any::Any;
use std::cell::RefCell;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::Path;
use std::ptr;

use jupiter_document::{
    DiskState, Document, DocumentError, Edit, Encoding, LineEnding, Query, ReloadJob, ReplaceJob, SaveJob, SearchJob,
    SessionError, Unit,
};

pub type JcStatus = i32;

pub const JC_OK: JcStatus = 0;
pub const JC_INVALID_ARGUMENT: JcStatus = 1;
pub const JC_IO: JcStatus = 2;
pub const JC_ENCODING: JcStatus = 3;
pub const JC_POSITION: JcStatus = 4;
pub const JC_STALE: JcStatus = 5;
pub const JC_INTERNAL: JcStatus = 6;

pub const JC_ENCODING_UTF8: i32 = 0;
pub const JC_ENCODING_UTF8_BOM: i32 = 1;
pub const JC_ENCODING_UTF16_LE: i32 = 2;
pub const JC_ENCODING_UTF16_BE: i32 = 3;
pub const JC_ENCODING_WINDOWS_1252: i32 = 4;
/// For `jc_save_begin`: keep the document's own encoding. For `jc_reload_begin`: detect it.
pub const JC_ENCODING_KEEP: i32 = -1;

pub const JC_DISK_UNCHANGED: i32 = 0;
pub const JC_DISK_CHANGED: i32 = 1;
pub const JC_DISK_MISSING: i32 = 2;

pub const JC_LINE_ENDING_CRLF: i32 = 0;
pub const JC_LINE_ENDING_LF: i32 = 1;
pub const JC_LINE_ENDING_CR: i32 = 2;

/// A UTF-8 string: pointer and byte length, not NUL-terminated.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct JcStr {
    pub data: *const u8,
    pub size: usize,
}

impl JcStr {
    const EMPTY: JcStr = JcStr { data: ptr::null(), size: 0 };

    fn of(text: &str) -> Self {
        JcStr { data: text.as_ptr(), size: text.len() }
    }

    /// The string the caller passed in.
    unsafe fn read<'a>(self) -> Result<&'a str, Failure> {
        if self.size == 0 {
            return Ok("");
        }
        if self.data.is_null() {
            return Err(Failure::invalid("A string pointer is null."));
        }
        let bytes = unsafe { std::slice::from_raw_parts(self.data, self.size) };
        std::str::from_utf8(bytes).map_err(|_| Failure::invalid("A string is not UTF-8."))
    }
}

/// One replacement in byte positions: remove `removed` bytes at `start`, then insert `inserted`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct JcEdit {
    pub start: usize,
    pub removed: usize,
    pub inserted: JcStr,
}

/// Edits for the editor control to apply in order. `edits` points into this allocation.
#[repr(C)]
pub struct JcEditList {
    pub edits: *const JcEdit,
    pub count: usize,
    owned: Vec<Edit>,
    views: Vec<JcEdit>,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct JcLineEndings {
    pub crlf: u64,
    pub lf: u64,
    pub cr: u64,
}

/// A summary of a document's state for the view models, read in one call.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct JcDocumentState {
    pub revision: u64,
    /// UTF-8 bytes.
    pub length: u64,
    pub encoding: i32,
    pub dirty: u8,
    pub can_undo: u8,
    pub can_redo: u8,
    /// Decoding replaced invalid bytes, so saving would not reproduce the file.
    pub lossy: u8,
}

/// A search or replace query.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct JcQuery {
    pub pattern: JcStr,
    pub regex: u8,
    pub match_case: u8,
    pub whole_word: u8,
}

/// A byte range of the text.
#[repr(C)]
#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
pub struct JcRange {
    pub start: usize,
    pub end: usize,
}

pub struct JcSearch {
    job: SearchJob,
    ranges: Vec<JcRange>,
}

pub struct JcReplace {
    job: ReplaceJob,
}

pub struct JcReload {
    job: ReloadJob,
}

pub struct JcDocument {
    document: Document,
    /// The path as UTF-8, kept so `jc_document_path` can lend it.
    path: String,
}

pub struct JcSave {
    job: SaveJob,
}

// ---- Errors -------------------------------------------------------------------------------

#[derive(Debug)]
struct Failure {
    status: JcStatus,
    message: String,
}

impl Failure {
    fn invalid(message: &str) -> Failure {
        Failure { status: JC_INVALID_ARGUMENT, message: message.to_owned() }
    }
}

impl From<DocumentError> for Failure {
    fn from(e: DocumentError) -> Failure {
        let status = match &e {
            DocumentError::Session(_) => JC_POSITION,
            DocumentError::Io { .. } => JC_IO,
            DocumentError::Encoding(_) => JC_ENCODING,
            DocumentError::Stale { .. } => JC_STALE,
            DocumentError::Invalid(_) => JC_INVALID_ARGUMENT,
        };
        Failure { status, message: e.to_string() }
    }
}

impl From<SessionError> for Failure {
    fn from(e: SessionError) -> Failure {
        Failure { status: JC_POSITION, message: e.to_string() }
    }
}

thread_local! {
    static LAST_ERROR: RefCell<String> = const { RefCell::new(String::new()) };
}

fn panic_message(payload: &(dyn Any + Send)) -> String {
    if let Some(s) = payload.downcast_ref::<&str>() {
        (*s).to_owned()
    } else if let Some(s) = payload.downcast_ref::<String>() {
        s.clone()
    } else {
        "unknown panic".to_owned()
    }
}

/// Runs `body`, turning an error or a panic into a status and the thread's last error.
fn guard(body: impl FnOnce() -> Result<(), Failure>) -> JcStatus {
    let failure = match catch_unwind(AssertUnwindSafe(body)) {
        Ok(Ok(())) => return JC_OK,
        Ok(Err(f)) => f,
        Err(payload) => Failure {
            status: JC_INTERNAL,
            message: format!("Internal error in the document core: {}", panic_message(payload.as_ref())),
        },
    };
    LAST_ERROR.with(|e| *e.borrow_mut() = failure.message);
    failure.status
}

unsafe fn document<'a>(handle: *mut JcDocument) -> Result<&'a mut JcDocument, Failure> {
    unsafe { handle.as_mut() }.ok_or_else(|| Failure::invalid("The document is null."))
}

unsafe fn write_out<T>(out: *mut T, value: T) -> Result<(), Failure> {
    if out.is_null() {
        return Err(Failure::invalid("An output pointer is null."));
    }
    unsafe { out.write(value) };
    Ok(())
}

unsafe fn read_edits(edits: *const JcEdit, count: usize) -> Result<Vec<Edit>, Failure> {
    if count == 0 {
        return Ok(Vec::new());
    }
    if edits.is_null() {
        return Err(Failure::invalid("The edit array is null."));
    }
    unsafe { std::slice::from_raw_parts(edits, count) }
        .iter()
        .map(|e| Ok(Edit { start: e.start, removed: e.removed, inserted: unsafe { e.inserted.read() }?.to_owned() }))
        .collect()
}

fn edit_list(owned: Vec<Edit>) -> *mut JcEditList {
    let views: Vec<JcEdit> =
        owned.iter().map(|e| JcEdit { start: e.start, removed: e.removed, inserted: JcStr::of(&e.inserted) }).collect();
    let list = Box::new(JcEditList { edits: views.as_ptr(), count: views.len(), owned, views });
    Box::into_raw(list)
}

fn encoding_code(encoding: Encoding) -> i32 {
    match encoding {
        Encoding::Utf8 => JC_ENCODING_UTF8,
        Encoding::Utf8Bom => JC_ENCODING_UTF8_BOM,
        Encoding::Utf16Le => JC_ENCODING_UTF16_LE,
        Encoding::Utf16Be => JC_ENCODING_UTF16_BE,
        Encoding::Windows1252 => JC_ENCODING_WINDOWS_1252,
    }
}

fn encoding_of(code: i32) -> Result<Option<Encoding>, Failure> {
    Ok(Some(match code {
        JC_ENCODING_KEEP => return Ok(None),
        JC_ENCODING_UTF8 => Encoding::Utf8,
        JC_ENCODING_UTF8_BOM => Encoding::Utf8Bom,
        JC_ENCODING_UTF16_LE => Encoding::Utf16Le,
        JC_ENCODING_UTF16_BE => Encoding::Utf16Be,
        JC_ENCODING_WINDOWS_1252 => Encoding::Windows1252,
        _ => return Err(Failure::invalid("Unknown encoding.")),
    }))
}

unsafe fn read_query(query: *const JcQuery) -> Result<Query, Failure> {
    let q = unsafe { query.as_ref() }.ok_or_else(|| Failure::invalid("The query is null."))?;
    Ok(Query {
        pattern: unsafe { q.pattern.read() }?.to_owned(),
        regex: q.regex != 0,
        match_case: q.match_case != 0,
        whole_word: q.whole_word != 0,
    })
}

unsafe fn job<'a, T>(handle: *mut T, what: &str) -> Result<&'a mut T, Failure> {
    unsafe { handle.as_mut() }.ok_or_else(|| Failure::invalid(&format!("The {what} is null.")))
}

unsafe fn destroy<T>(handle: *mut T) {
    if !handle.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(handle) })));
    }
}

fn wrap(document: Document) -> *mut JcDocument {
    let path = document.path.as_ref().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default();
    Box::into_raw(Box::new(JcDocument { document, path }))
}

// ---- Exports ------------------------------------------------------------------------------

#[unsafe(no_mangle)]
pub extern "C" fn jc_last_error() -> JcStr {
    // The string lives in the thread-local until the next failure on this thread.
    LAST_ERROR.with(|e| {
        let e = e.borrow();
        JcStr { data: e.as_ptr(), size: e.len() }
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn jc_version() -> JcStr {
    JcStr::of(env!("CARGO_PKG_VERSION"))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_create(text: JcStr, out: *mut *mut JcDocument) -> JcStatus {
    guard(|| {
        let text = unsafe { text.read() }?;
        unsafe { write_out(out, wrap(Document::new(text, Unit::Utf8))) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_open(path: JcStr, out: *mut *mut JcDocument) -> JcStatus {
    guard(|| {
        let path = unsafe { path.read() }?;
        if path.is_empty() {
            return Err(Failure::invalid("No file was given."));
        }
        let document = Document::open(Path::new(path), Unit::Utf8)?;
        unsafe { write_out(out, wrap(document)) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_destroy(handle: *mut JcDocument) {
    if !handle.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(handle) })));
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_get_state(handle: *mut JcDocument, out: *mut JcDocumentState) -> JcStatus {
    guard(|| {
        let d = &unsafe { document(handle) }?.document;
        let s = &d.session;
        let state = JcDocumentState {
            revision: s.revision(),
            length: s.len(Unit::Utf8) as u64,
            encoding: encoding_code(d.encoding),
            dirty: s.is_dirty().into(),
            can_undo: s.can_undo().into(),
            can_redo: s.can_redo().into(),
            lossy: d.lossy.into(),
        };
        unsafe { write_out(out, state) }
    })
}

/// The document's file, empty for a new document. Valid until the next save finishes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_path(handle: *mut JcDocument) -> JcStr {
    match unsafe { handle.as_ref() } {
        Some(d) => JcStr::of(&d.path),
        None => JcStr::EMPTY,
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_line_endings(handle: *mut JcDocument, out: *mut JcLineEndings) -> JcStatus {
    guard(|| {
        let counts = unsafe { document(handle) }?.document.line_endings();
        unsafe { write_out(out, JcLineEndings { crlf: counts.crlf, lf: counts.lf, cr: counts.cr }) }
    })
}

/// Copies the text into `buffer`, which must hold the document's length in bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_text(
    handle: *mut JcDocument,
    buffer: *mut u8,
    capacity: usize,
    written: *mut usize,
) -> JcStatus {
    guard(|| {
        let rope = unsafe { document(handle) }?.document.session.rope();
        let length = rope.len_bytes();
        if capacity < length {
            return Err(Failure::invalid("The text buffer is too small."));
        }
        if length > 0 && buffer.is_null() {
            return Err(Failure::invalid("The text buffer is null."));
        }
        let mut at = 0;
        for chunk in rope.chunks() {
            unsafe { ptr::copy_nonoverlapping(chunk.as_ptr(), buffer.add(at), chunk.len()) };
            at += chunk.len();
        }
        unsafe { write_out(written, length) }
    })
}

/// The edits of one user action, already applied by the editor control.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_apply_user(
    handle: *mut JcDocument,
    edits: *const JcEdit,
    count: usize,
) -> JcStatus {
    guard(|| {
        let d = unsafe { document(handle) }?;
        let edits = unsafe { read_edits(edits, count) }?;
        Ok(d.document.session.apply_user(&edits)?)
    })
}

/// Edits the core originates, applied as one undo step. `out` receives them for the control.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_apply_external(
    handle: *mut JcDocument,
    edits: *const JcEdit,
    count: usize,
    out: *mut *mut JcEditList,
) -> JcStatus {
    guard(|| {
        let d = unsafe { document(handle) }?;
        let edits = unsafe { read_edits(edits, count) }?;
        let applied = d.document.session.apply_external(&edits)?;
        unsafe { write_out(out, edit_list(applied)) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_undo(handle: *mut JcDocument, out: *mut *mut JcEditList) -> JcStatus {
    guard(|| {
        let edits = unsafe { document(handle) }?.document.session.undo()?;
        unsafe { write_out(out, edit_list(edits)) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_redo(handle: *mut JcDocument, out: *mut *mut JcEditList) -> JcStatus {
    guard(|| {
        let edits = unsafe { document(handle) }?.document.session.redo()?;
        unsafe { write_out(out, edit_list(edits)) }
    })
}

/// Ends the current typing step (the caret moved, focus left), so typing starts a new undo step.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_break_typing(handle: *mut JcDocument) {
    if let Some(d) = unsafe { handle.as_mut() } {
        d.document.session.break_typing();
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_edit_list_free(list: *mut JcEditList) {
    if !list.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(list) })));
    }
}

/// Copies what saving needs. `path` empty keeps the document's file; `encoding` JC_ENCODING_KEEP
/// keeps its encoding.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_save_begin(
    handle: *mut JcDocument,
    path: JcStr,
    encoding: i32,
    out: *mut *mut JcSave,
) -> JcStatus {
    guard(|| {
        let d = unsafe { document(handle) }?;
        let path = unsafe { path.read() }?;
        let path = (!path.is_empty()).then(|| Path::new(path));
        let job = d.document.begin_save(path, encoding_of(encoding)?)?;
        unsafe { write_out(out, Box::into_raw(Box::new(JcSave { job }))) }
    })
}

/// Encodes and writes the copy. Any thread; the outcome is reported by `jc_save_finish`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_save_run(save: *mut JcSave) -> JcStatus {
    guard(|| {
        let save = unsafe { save.as_mut() }.ok_or_else(|| Failure::invalid("The save is null."))?;
        save.job.run();
        Ok(())
    })
}

/// Records the outcome on the document: on success it is saved, on failure nothing changes and
/// the status and last error say why.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_save_finish(handle: *mut JcDocument, save: *mut JcSave) -> JcStatus {
    guard(|| {
        let d = unsafe { document(handle) }?;
        let save = unsafe { save.as_mut() }.ok_or_else(|| Failure::invalid("The save is null."))?;
        d.document.finish_save(&mut save.job)?;
        d.path = save.job.target().to_string_lossy().into_owned();
        Ok(())
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_save_destroy(save: *mut JcSave) {
    if !save.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(save) })));
    }
}

/// Whether another program changed or removed the document's file: a `JC_DISK_*` value.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_disk_state(handle: *mut JcDocument, out: *mut i32) -> JcStatus {
    guard(|| {
        let state = match unsafe { document(handle) }?.document.disk_state() {
            DiskState::Unchanged => JC_DISK_UNCHANGED,
            DiskState::Changed => JC_DISK_CHANGED,
            DiskState::Missing => JC_DISK_MISSING,
        };
        unsafe { write_out(out, state) }
    })
}

/// Keeps the current text after the file changed on disk, so that change is reported once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_acknowledge_disk(handle: *mut JcDocument) {
    if let Some(d) = unsafe { handle.as_mut() } {
        let _ = catch_unwind(AssertUnwindSafe(|| d.document.acknowledge_disk()));
    }
}

/// Changes every line break to a `JC_LINE_ENDING_*` kind as one undo step.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_convert_line_endings(
    handle: *mut JcDocument,
    kind: i32,
    out: *mut *mut JcEditList,
) -> JcStatus {
    guard(|| {
        let target = match kind {
            JC_LINE_ENDING_CRLF => LineEnding::CrLf,
            JC_LINE_ENDING_LF => LineEnding::Lf,
            JC_LINE_ENDING_CR => LineEnding::Cr,
            _ => return Err(Failure::invalid("Unknown line ending.")),
        };
        let edits = unsafe { document(handle) }?.document.convert_line_endings(target)?;
        unsafe { write_out(out, edit_list(edits)) }
    })
}

/// Replaces the match at `start..end`, which must still be a whole match of the query.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_document_replace_match(
    handle: *mut JcDocument,
    query: *const JcQuery,
    replacement: JcStr,
    start: usize,
    end: usize,
    out: *mut *mut JcEditList,
) -> JcStatus {
    guard(|| {
        let d = unsafe { document(handle) }?;
        let query = unsafe { read_query(query) }?;
        let replacement = unsafe { replacement.read() }?;
        let edits = d.document.replace_match(&query, replacement, start, end)?;
        unsafe { write_out(out, edit_list(edits)) }
    })
}

/// Starts a search of a copy of the text. Fails at once when the pattern is empty or invalid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_search_begin(
    handle: *mut JcDocument,
    query: *const JcQuery,
    out: *mut *mut JcSearch,
) -> JcStatus {
    guard(|| {
        let d = unsafe { document(handle) }?;
        let job = d.document.begin_search(&unsafe { read_query(query) }?)?;
        unsafe { write_out(out, Box::into_raw(Box::new(JcSearch { job, ranges: Vec::new() }))) }
    })
}

/// Searches. Any thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_search_run(search: *mut JcSearch) -> JcStatus {
    guard(|| {
        let s = unsafe { job(search, "search") }?;
        s.job.run();
        s.ranges = s.job.matches().iter().map(|r| JcRange { start: r.start, end: r.end }).collect();
        Ok(())
    })
}

/// The matches, valid until the search is destroyed, whether there were more than the limit, and
/// the revision of the text searched.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_search_results(
    search: *mut JcSearch,
    matches: *mut *const JcRange,
    count: *mut usize,
    truncated: *mut u8,
    revision: *mut u64,
) -> JcStatus {
    guard(|| {
        let s = unsafe { job(search, "search") }?;
        unsafe {
            write_out(matches, s.ranges.as_ptr())?;
            write_out(count, s.ranges.len())?;
            write_out(truncated, s.job.truncated().into())?;
            write_out(revision, s.job.revision())
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_search_destroy(search: *mut JcSearch) {
    unsafe { destroy(search) }
}

/// Starts Replace all on a copy of the text.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_replace_begin(
    handle: *mut JcDocument,
    query: *const JcQuery,
    replacement: JcStr,
    out: *mut *mut JcReplace,
) -> JcStatus {
    guard(|| {
        let d = unsafe { document(handle) }?;
        let query = unsafe { read_query(query) }?;
        let job = d.document.begin_replace_all(&query, unsafe { replacement.read() }?)?;
        unsafe { write_out(out, Box::into_raw(Box::new(JcReplace { job }))) }
    })
}

/// Computes the replacements. Any thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_replace_run(replace: *mut JcReplace) -> JcStatus {
    guard(|| {
        unsafe { job(replace, "replace") }?.job.run();
        Ok(())
    })
}

/// Applies the replacements as one undo step; JC_STALE when the document changed meanwhile.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_replace_finish(
    handle: *mut JcDocument,
    replace: *mut JcReplace,
    out: *mut *mut JcEditList,
    replaced: *mut usize,
) -> JcStatus {
    guard(|| {
        let d = unsafe { document(handle) }?;
        let r = unsafe { job(replace, "replace") }?;
        let edits = d.document.finish_replace_all(&r.job)?;
        unsafe {
            write_out(replaced, r.job.count())?;
            write_out(out, edit_list(edits))
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_replace_destroy(replace: *mut JcReplace) {
    unsafe { destroy(replace) }
}

/// Starts reading the file again, as `encoding` or, with JC_ENCODING_KEEP, as detected.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_reload_begin(handle: *mut JcDocument, encoding: i32, out: *mut *mut JcReload) -> JcStatus {
    guard(|| {
        let job = unsafe { document(handle) }?.document.begin_reload(encoding_of(encoding)?)?;
        unsafe { write_out(out, Box::into_raw(Box::new(JcReload { job }))) }
    })
}

/// Reads and decodes the file. Any thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_reload_run(reload: *mut JcReload) -> JcStatus {
    guard(|| {
        unsafe { job(reload, "reload") }?.job.run();
        Ok(())
    })
}

/// Applies the file's text as one undo step and marks it saved; JC_STALE when the document
/// changed meanwhile, JC_IO when the file could not be read.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_reload_finish(
    handle: *mut JcDocument,
    reload: *mut JcReload,
    out: *mut *mut JcEditList,
) -> JcStatus {
    guard(|| {
        let d = unsafe { document(handle) }?;
        let edits = d.document.finish_reload(&mut unsafe { job(reload, "reload") }?.job)?;
        unsafe { write_out(out, edit_list(edits)) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn jc_reload_destroy(reload: *mut JcReload) {
    unsafe { destroy(reload) }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn text(handle: *mut JcDocument) -> String {
        let mut state = JcDocumentState::default();
        assert_eq!(unsafe { jc_document_get_state(handle, &mut state) }, JC_OK);
        let mut buffer = vec![0u8; state.length as usize];
        let mut written = 0;
        assert_eq!(unsafe { jc_document_text(handle, buffer.as_mut_ptr(), buffer.len(), &mut written) }, JC_OK);
        buffer.truncate(written);
        String::from_utf8(buffer).unwrap()
    }

    #[test]
    fn edits_undo_and_save_through_the_interface() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("a.txt").to_string_lossy().into_owned();
        let mut handle = ptr::null_mut();
        assert_eq!(unsafe { jc_document_create(JcStr::of("ab"), &mut handle) }, JC_OK);
        let edit = JcEdit { start: 1, removed: 0, inserted: JcStr::of("\u{E9}") };
        assert_eq!(unsafe { jc_document_apply_user(handle, &edit, 1) }, JC_OK);
        assert_eq!(text(handle), "a\u{E9}b");

        let mut save = ptr::null_mut();
        assert_eq!(unsafe { jc_save_begin(handle, JcStr::of(&path), JC_ENCODING_KEEP, &mut save) }, JC_OK);
        assert_eq!(unsafe { jc_save_run(save) }, JC_OK);
        assert_eq!(unsafe { jc_save_finish(handle, save) }, JC_OK);
        unsafe { jc_save_destroy(save) };
        assert_eq!(std::fs::read_to_string(&path).unwrap(), "a\u{E9}b");
        let shown = unsafe { jc_document_path(handle) };
        assert_eq!(unsafe { shown.read() }.ok(), Some(path.as_str()));

        let mut list = ptr::null_mut();
        assert_eq!(unsafe { jc_document_undo(handle, &mut list) }, JC_OK);
        let edits = unsafe { std::slice::from_raw_parts((*list).edits, (*list).count) };
        assert_eq!((edits[0].start, edits[0].removed, edits[0].inserted.size), (1, 2, 0));
        unsafe { jc_edit_list_free(list) };
        let mut state = JcDocumentState::default();
        unsafe { jc_document_get_state(handle, &mut state) };
        assert_eq!((state.dirty, state.can_undo, state.can_redo), (1, 0, 1));
        unsafe { jc_document_destroy(handle) };
    }

    #[test]
    fn failures_report_a_status_and_a_message() {
        let mut handle = ptr::null_mut();
        assert_eq!(unsafe { jc_document_create(JcStr::of("a\u{1F600}"), &mut handle) }, JC_OK);
        let inside = JcEdit { start: 2, removed: 0, inserted: JcStr::of("x") };
        assert_eq!(unsafe { jc_document_apply_user(handle, &inside, 1) }, JC_POSITION);
        assert!(unsafe { jc_last_error().read() }.unwrap().contains("inside a character"));
        let mut save = ptr::null_mut();
        assert_eq!(unsafe { jc_save_begin(handle, JcStr::EMPTY, JC_ENCODING_KEEP, &mut save) }, JC_INVALID_ARGUMENT);
        let mut opened = ptr::null_mut();
        assert_eq!(unsafe { jc_document_open(JcStr::of("Z:\\missing\\none.txt"), &mut opened) }, JC_IO);
        unsafe { jc_document_destroy(handle) };
    }

    #[test]
    fn search_replace_and_convert_through_the_interface() {
        let mut handle = ptr::null_mut();
        assert_eq!(unsafe { jc_document_create(JcStr::of("one two one\r\n"), &mut handle) }, JC_OK);
        let query = JcQuery { pattern: JcStr::of("one"), regex: 0, match_case: 1, whole_word: 1 };

        let mut search = ptr::null_mut();
        assert_eq!(unsafe { jc_search_begin(handle, &query, &mut search) }, JC_OK);
        assert_eq!(unsafe { jc_search_run(search) }, JC_OK);
        let (mut matches, mut count, mut truncated, mut revision) = (ptr::null(), 0, 1, 99);
        assert_eq!(
            unsafe { jc_search_results(search, &mut matches, &mut count, &mut truncated, &mut revision) },
            JC_OK
        );
        let found = unsafe { std::slice::from_raw_parts(matches, count) };
        assert_eq!(found, &[JcRange { start: 0, end: 3 }, JcRange { start: 8, end: 11 }]);
        assert_eq!((truncated, revision), (0, 0));
        unsafe { jc_search_destroy(search) };

        let mut list = ptr::null_mut();
        assert_eq!(unsafe { jc_document_replace_match(handle, &query, JcStr::of("1"), 8, 11, &mut list) }, JC_OK);
        unsafe { jc_edit_list_free(list) };
        let mut replace = ptr::null_mut();
        assert_eq!(unsafe { jc_replace_begin(handle, &query, JcStr::of("uno"), &mut replace) }, JC_OK);
        assert_eq!(unsafe { jc_replace_run(replace) }, JC_OK);
        let mut replaced = 0;
        assert_eq!(unsafe { jc_replace_finish(handle, replace, &mut list, &mut replaced) }, JC_OK);
        unsafe { jc_edit_list_free(list) };
        unsafe { jc_replace_destroy(replace) };
        assert_eq!(replaced, 1);
        assert_eq!(unsafe { jc_document_convert_line_endings(handle, JC_LINE_ENDING_LF, &mut list) }, JC_OK);
        unsafe { jc_edit_list_free(list) };
        assert_eq!(text(handle), "uno two 1\n");

        let bad = JcQuery { pattern: JcStr::of("("), regex: 1, match_case: 0, whole_word: 0 };
        assert_eq!(unsafe { jc_search_begin(handle, &bad, &mut search) }, JC_INVALID_ARGUMENT);
        let mut state = -1;
        assert_eq!(unsafe { jc_document_disk_state(handle, &mut state) }, JC_OK);
        assert_eq!(state, JC_DISK_UNCHANGED);
        let mut reload = ptr::null_mut();
        assert_eq!(unsafe { jc_reload_begin(handle, JC_ENCODING_KEEP, &mut reload) }, JC_INVALID_ARGUMENT);
        unsafe { jc_document_destroy(handle) };
    }
}
