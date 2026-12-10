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

use jupiter_document::{Document, DocumentError, Edit, Encoding, SaveJob, SessionError, Unit};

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
/// For `jc_save_begin`: keep the document's own encoding.
pub const JC_ENCODING_KEEP: i32 = -1;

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
}
