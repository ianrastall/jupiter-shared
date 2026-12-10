//! The document behaviour every Jupiter editor shares. Moved from Jupiter Edit
//! (`D:\jupiter\edit\core\document`), where it was `edit_document`.
//!
//! - [`session`]: the authoritative text of one open document, its revision, undo history and
//!   saved state. The editor control reports user edits to it; edits it originates (undo, redo,
//!   transforms, structure commands) are applied here first and then sent to the control.
//! - [`file`]: decoding and encoding (UTF-8 with or without BOM, UTF-16 LE/BE, Windows-1252),
//!   line-ending detection and saving through a temporary file.
//! - [`find`]: plain and regular-expression search and replace-all within one text.
//! - [`folder`]: find in files across a folder.
//! - [`commands`]: search, replace, reload and line-ending conversion of a whole document, the
//!   slow parts as jobs that run on another thread.
//! - [`Document`]: one open document, and [`SaveJob`], which writes a copy of it on another thread.

pub mod commands;
pub mod file;
pub mod find;
pub mod folder;
pub mod session;

use std::path::{Path, PathBuf};

use ropey::Rope;

pub use commands::{DiskState, ReloadJob, ReplaceJob, SearchJob};
pub use file::{Encoding, FileStamp, LineEnding, LineEndings};
pub use find::Query;
pub use session::{Edit, Origin, Session, SessionError, Unit};

/// One open document: its session and where it came from.
pub struct Document {
    pub session: Session,
    pub path: Option<PathBuf>,
    pub encoding: Encoding,
    /// Size and modification time when last read or written; None for a new document.
    pub stamp: Option<FileStamp>,
    /// True when decoding replaced invalid bytes, so saving would not reproduce the file.
    pub lossy: bool,
}

/// What went wrong with a document operation, in words a person can act on.
#[derive(Debug)]
pub enum DocumentError {
    Session(SessionError),
    Io {
        path: PathBuf,
        message: String,
    },
    Encoding(String),
    /// A command was based on a revision that is no longer current.
    Stale {
        expected: u64,
        current: u64,
    },
    Invalid(String),
}

impl std::fmt::Display for DocumentError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            DocumentError::Session(e) => e.fmt(f),
            DocumentError::Io { path, message } => write!(f, "{}: {message}", path.display()),
            DocumentError::Encoding(m) | DocumentError::Invalid(m) => f.write_str(m),
            DocumentError::Stale { expected, current } => {
                write!(f, "The document changed (revision {current}, expected {expected}); the result was not applied.")
            }
        }
    }
}

impl std::error::Error for DocumentError {}

impl From<SessionError> for DocumentError {
    fn from(e: SessionError) -> Self {
        DocumentError::Session(e)
    }
}

pub fn io_error(path: &Path, e: &std::io::Error) -> DocumentError {
    DocumentError::Io { path: path.to_path_buf(), message: e.to_string() }
}

impl Document {
    /// A new, unsaved document.
    pub fn new(text: &str, unit: Unit) -> Document {
        Document { session: Session::new(text, unit), path: None, encoding: Encoding::Utf8, stamp: None, lossy: false }
    }

    /// Reads and decodes a file.
    pub fn open(path: &Path, unit: Unit) -> Result<Document, DocumentError> {
        let bytes = std::fs::read(path).map_err(|e| io_error(path, &e))?;
        let stamp = FileStamp::read(path).ok();
        let decoded = file::decode(&bytes);
        Ok(Document {
            session: Session::new(&decoded.text, unit),
            path: Some(path.to_path_buf()),
            encoding: decoded.encoding,
            stamp,
            lossy: decoded.lossy,
        })
    }

    /// Takes what saving needs: a copy of the text (cheap: the rope's chunks are shared), the
    /// target and the encoding. `path` and `encoding` default to the document's own. Typing that
    /// follows starts a new undo step, so the saved state stays one exact point in the history.
    pub fn begin_save(&mut self, path: Option<&Path>, encoding: Option<Encoding>) -> Result<SaveJob, DocumentError> {
        let target = match path {
            Some(p) => p.to_path_buf(),
            None => self.path.clone().ok_or_else(|| DocumentError::Invalid("The document has no file yet.".into()))?,
        };
        Ok(SaveJob {
            rope: self.session.rope().clone(),
            target,
            encoding: encoding.unwrap_or(self.encoding),
            step: self.session.checkpoint(),
            outcome: None,
        })
    }

    /// Records a finished save: the document now belongs to the job's file and encoding, and the
    /// history point the job copied is the saved state. Returns the job's error if it failed.
    pub fn finish_save(&mut self, job: &mut SaveJob) -> Result<(), DocumentError> {
        match job.outcome.take() {
            None => Err(DocumentError::Invalid("The save has not run.".into())),
            Some(Err(e)) => Err(e),
            Some(Ok(stamp)) => {
                self.stamp = stamp;
                self.path = Some(job.target.clone());
                self.encoding = job.encoding;
                self.lossy = false;
                self.session.mark_saved_at(job.step);
                Ok(())
            }
        }
    }

    /// Saves on the calling thread: [`Document::begin_save`], [`SaveJob::run`] and [`Document::finish_save`].
    pub fn save(&mut self, path: Option<&Path>, encoding: Option<Encoding>) -> Result<(), DocumentError> {
        let mut job = self.begin_save(path, encoding)?;
        job.run();
        self.finish_save(&mut job)
    }

    /// Whether the file on disk differs from what was last read or written.
    pub fn changed_on_disk(&self) -> bool {
        let (Some(path), Some(stamp)) = (&self.path, &self.stamp) else { return false };
        match FileStamp::read(path) {
            Ok(now) => now != *stamp,
            Err(_) => true,
        }
    }

    /// Counts the line breaks of the current text.
    pub fn line_endings(&self) -> LineEndings {
        LineEndings::count_chunks(self.session.rope().chunks())
    }
}

/// A copy of a document's text on its way to a file. [`SaveJob::run`] may be called on any
/// thread; the document stays editable meanwhile.
pub struct SaveJob {
    rope: Rope,
    target: PathBuf,
    encoding: Encoding,
    step: u64,
    outcome: Option<Result<Option<FileStamp>, DocumentError>>,
}

impl SaveJob {
    pub fn target(&self) -> &Path {
        &self.target
    }

    /// Encodes the text and writes it through a temporary file beside the target.
    pub fn run(&mut self) {
        let result = file::encode_chunks(self.rope.chunks(), self.encoding)
            .map_err(DocumentError::Encoding)
            .and_then(|bytes| file::write_atomic(&self.target, &bytes).map_err(|e| io_error(&self.target, &e)))
            .map(|()| FileStamp::read(&self.target).ok());
        self.outcome = Some(result);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn open_edit_save_round_trip_keeps_encoding_and_endings() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("a.txt");
        let mut original = vec![0xFF, 0xFE];
        for unit in "one\r\ntwo\r\n".encode_utf16() {
            original.extend(unit.to_le_bytes());
        }
        std::fs::write(&path, &original).unwrap();

        let mut doc = Document::open(&path, Unit::Utf8).unwrap();
        assert_eq!(doc.encoding, Encoding::Utf16Le);
        assert!(!doc.session.is_dirty());
        doc.session.apply_user(&[Edit { start: 3, removed: 0, inserted: "!".into() }]).unwrap();
        assert!(doc.session.is_dirty());
        doc.save(None, None).unwrap();
        assert!(!doc.session.is_dirty());
        assert!(!doc.changed_on_disk());

        let mut expected = vec![0xFF, 0xFE];
        for unit in "one!\r\ntwo\r\n".encode_utf16() {
            expected.extend(unit.to_le_bytes());
        }
        assert_eq!(std::fs::read(&path).unwrap(), expected);
        assert_eq!(doc.line_endings().label(), "CRLF");
    }

    #[test]
    fn typing_during_a_save_leaves_the_document_dirty() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("b.txt");
        let mut doc = Document::new("", Unit::Utf8);
        doc.session.apply_user(&[Edit { start: 0, removed: 0, inserted: "a".into() }]).unwrap();
        let mut job = doc.begin_save(Some(&path), None).unwrap();
        // Would have joined the step being saved, had the save not ended it.
        doc.session.apply_user(&[Edit { start: 1, removed: 0, inserted: "b".into() }]).unwrap();
        job.run();
        doc.finish_save(&mut job).unwrap();
        assert_eq!(std::fs::read_to_string(&path).unwrap(), "a");
        assert!(doc.session.is_dirty());
        doc.session.undo().unwrap();
        assert!(!doc.session.is_dirty());
        assert_eq!(doc.path.as_deref(), Some(path.as_path()));
    }

    #[test]
    fn a_failed_save_changes_nothing() {
        let dir = tempfile::tempdir().unwrap();
        let mut doc = Document::new("snow \u{2603}", Unit::Utf8);
        let error = doc.save(Some(&dir.path().join("c.txt")), Some(Encoding::Windows1252)).unwrap_err();
        assert!(matches!(error, DocumentError::Encoding(_)));
        assert!(doc.path.is_none());
        assert_eq!(doc.encoding, Encoding::Utf8);
        assert!(doc.save(None, None).is_err());
    }
}
