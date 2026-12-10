//! Commands that need a document's whole text: search, replace, reload and line-ending
//! conversion.
//!
//! The slow part of search, replace all and reload runs as a job on a copy of the text (a rope
//! clone is cheap): `begin_*` on the document's thread, `run` on any thread, `finish_*` back on the
//! document's thread. A job's result is refused as stale when the document changed meanwhile.
//!
//! Search results are UTF-8 byte ranges, the unit of the Jupiter editors' sessions. Edits a job
//! produces are converted into the session's unit when they are applied.

use std::io::ErrorKind;
use std::ops::Range;
use std::path::PathBuf;

use regex::Regex;
use ropey::Rope;

use crate::file::{self, Encoding, FileStamp, LineEnding};
use crate::find::{self, Query};
use crate::{Document, DocumentError, Edit, Unit, io_error};

/// More single edits than this are merged into one covering edit, so the editor control applies a
/// large replace or conversion as one replacement instead of many thousands.
pub const EDIT_LIMIT: usize = 10_000;

/// The document's file compared with what was last read or written.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum DiskState {
    Unchanged,
    Changed,
    Missing,
}

/// Every match of a query in a copy of the text.
pub struct SearchJob {
    regex: Regex,
    rope: Rope,
    revision: u64,
    matches: Vec<Range<usize>>,
    truncated: bool,
}

impl SearchJob {
    pub fn run(&mut self) {
        let text = self.rope.to_string();
        let (matches, truncated) = find::find_all(&self.regex, &text, 0..text.len());
        self.matches = matches.into_iter().map(|(s, e)| s..e).collect();
        self.truncated = truncated;
    }

    /// Byte ranges in ascending order, at most [`find::MATCH_LIMIT`].
    pub fn matches(&self) -> &[Range<usize>] {
        &self.matches
    }

    /// Whether there were more matches than [`find::MATCH_LIMIT`].
    pub fn truncated(&self) -> bool {
        self.truncated
    }

    /// The revision of the text that was searched.
    pub fn revision(&self) -> u64 {
        self.revision
    }
}

/// The replacements for every match of a query in a copy of the text.
pub struct ReplaceJob {
    regex: Regex,
    query: Query,
    replacement: String,
    rope: Rope,
    revision: u64,
    /// Byte positions, descending.
    edits: Vec<Edit>,
    count: usize,
}

impl ReplaceJob {
    pub fn run(&mut self) {
        let text = self.rope.to_string();
        let edits: Vec<Edit> = find::replace_all(&self.regex, &self.query, &self.replacement, &text, 0..text.len())
            .into_iter()
            .rev()
            .map(|(start, removed, inserted)| Edit { start, removed, inserted })
            .collect();
        self.count = edits.len();
        self.edits = coalesce(&text, edits);
    }

    /// How many matches are replaced.
    pub fn count(&self) -> usize {
        self.count
    }
}

/// The document's file read again, and the one edit that turns the current text into it.
pub struct ReloadJob {
    path: PathBuf,
    rope: Rope,
    revision: u64,
    encoding: Option<Encoding>,
    outcome: Option<Result<Reloaded, DocumentError>>,
}

struct Reloaded {
    /// Byte positions; None when the text is the same.
    edit: Option<Edit>,
    encoding: Encoding,
    lossy: bool,
    stamp: Option<FileStamp>,
}

impl ReloadJob {
    pub fn run(&mut self) {
        let read = std::fs::read(&self.path).map_err(|e| io_error(&self.path, &e));
        self.outcome = Some(read.map(|bytes| {
            let stamp = FileStamp::read(&self.path).ok();
            let decoded = match self.encoding {
                Some(encoding) => file::decode_as(&bytes, encoding),
                None => file::decode(&bytes),
            };
            let edit = difference(&self.rope.to_string(), &decoded.text);
            Reloaded { edit, encoding: decoded.encoding, lossy: decoded.lossy, stamp }
        }));
    }
}

impl Document {
    /// Whether another program changed or removed the file since it was last read or written.
    pub fn disk_state(&self) -> DiskState {
        let Some(path) = &self.path else { return DiskState::Unchanged };
        match FileStamp::read(path) {
            Ok(now) if self.stamp.is_some_and(|s| s != now) => DiskState::Changed,
            Ok(_) => DiskState::Unchanged,
            Err(e) if e.kind() == ErrorKind::NotFound => DiskState::Missing,
            // Unreadable for a moment (locked while another program writes it): ask again later.
            Err(_) => DiskState::Unchanged,
        }
    }

    /// Keeps the current text after the file changed on disk: the file as it is now becomes the
    /// state [`Document::disk_state`] compares with, so that change is reported once.
    pub fn acknowledge_disk(&mut self) {
        if let Some(stamp) = self.path.as_deref().and_then(|p| FileStamp::read(p).ok()) {
            self.stamp = Some(stamp);
        }
    }

    /// Starts a search. Fails at once, saying why, when the pattern is empty or invalid.
    pub fn begin_search(&self, query: &Query) -> Result<SearchJob, DocumentError> {
        Ok(SearchJob {
            regex: query.compile().map_err(DocumentError::Invalid)?,
            rope: self.session.rope().clone(),
            revision: self.session.revision(),
            matches: Vec::new(),
            truncated: false,
        })
    }

    /// Starts Replace all. With a regular expression, `$1` and `${name}` in `replacement` expand groups.
    pub fn begin_replace_all(&self, query: &Query, replacement: &str) -> Result<ReplaceJob, DocumentError> {
        Ok(ReplaceJob {
            regex: query.compile().map_err(DocumentError::Invalid)?,
            query: query.clone(),
            replacement: replacement.to_owned(),
            rope: self.session.rope().clone(),
            revision: self.session.revision(),
            edits: Vec::new(),
            count: 0,
        })
    }

    /// Applies a finished Replace all as one undo step and returns its edits for the control.
    pub fn finish_replace_all(&mut self, job: &ReplaceJob) -> Result<Vec<Edit>, DocumentError> {
        self.check_revision(job.revision)?;
        let edits = self.to_unit(&job.edits)?;
        Ok(self.session.apply_external(&edits)?)
    }

    /// Replaces the match at `start..end` (session units), which must still be a whole match of
    /// the query there. Returns the edit for the control.
    pub fn replace_match(
        &mut self,
        query: &Query,
        replacement: &str,
        start: usize,
        end: usize,
    ) -> Result<Vec<Edit>, DocumentError> {
        let regex = query.compile().map_err(DocumentError::Invalid)?;
        let (from, to) = (self.session.to_byte(start)?, self.session.to_byte(end)?);
        let text = self.session.rope().to_string();
        let found = regex.captures_at(&text, from).filter(|c| c.get(0).is_some_and(|m| m.range() == (from..to)));
        let Some(captures) = found.filter(|_| from < to) else {
            return Err(DocumentError::Invalid("The selected text is not a match. Find it again first.".into()));
        };
        let inserted = if query.regex {
            let mut expanded = String::new();
            captures.expand(replacement, &mut expanded);
            expanded
        } else {
            replacement.to_owned()
        };
        Ok(self.session.apply_external(&[Edit { start, removed: end - start, inserted }])?)
    }

    /// Starts reading the file again, decoded as `encoding` or, with None, as detected.
    pub fn begin_reload(&self, encoding: Option<Encoding>) -> Result<ReloadJob, DocumentError> {
        let path = self.path.clone().ok_or_else(|| DocumentError::Invalid("The document has no file yet.".into()))?;
        Ok(ReloadJob {
            path,
            rope: self.session.rope().clone(),
            revision: self.session.revision(),
            encoding,
            outcome: None,
        })
    }

    /// Applies a finished reload as one undo step (so Undo brings back the text before it), marks
    /// the result saved and takes the file's encoding. Returns the edits for the control.
    pub fn finish_reload(&mut self, job: &mut ReloadJob) -> Result<Vec<Edit>, DocumentError> {
        let reloaded = job.outcome.take().ok_or_else(|| DocumentError::Invalid("The reload has not run.".into()))??;
        if self.path.as_ref() != Some(&job.path) {
            return Err(DocumentError::Invalid("The document was saved to another file meanwhile.".into()));
        }
        self.check_revision(job.revision)?;
        let edits = match &reloaded.edit {
            Some(edit) => {
                let edits = self.to_unit(std::slice::from_ref(edit))?;
                self.session.apply_external(&edits)?
            }
            None => Vec::new(),
        };
        self.session.mark_saved();
        self.encoding = reloaded.encoding;
        self.lossy = reloaded.lossy;
        self.stamp = reloaded.stamp;
        Ok(edits)
    }

    /// Changes every line break to `target` as one undo step. Returns the edits for the control.
    pub fn convert_line_endings(&mut self, target: LineEnding) -> Result<Vec<Edit>, DocumentError> {
        let want = match target {
            LineEnding::CrLf => "\r\n",
            LineEnding::Lf => "\n",
            LineEnding::Cr => "\r",
        };
        let text = self.session.rope().to_string();
        let bytes = text.as_bytes();
        let mut edits = Vec::new();
        let mut at = 0;
        while let Some(offset) = bytes[at..].iter().position(|&b| b == b'\r' || b == b'\n') {
            let start = at + offset;
            let length = if bytes[start] == b'\r' && bytes.get(start + 1) == Some(&b'\n') { 2 } else { 1 };
            if &text[start..start + length] != want {
                edits.push(Edit { start, removed: length, inserted: want.to_owned() });
            }
            at = start + length;
        }
        edits.reverse();
        let edits = self.to_unit(&coalesce(&text, edits))?;
        Ok(self.session.apply_external(&edits)?)
    }

    fn check_revision(&self, expected: u64) -> Result<(), DocumentError> {
        let current = self.session.revision();
        if current == expected { Ok(()) } else { Err(DocumentError::Stale { expected, current }) }
    }

    /// Byte-position edits, in descending order, converted to the session's unit.
    fn to_unit(&self, edits: &[Edit]) -> Result<Vec<Edit>, DocumentError> {
        if self.session.unit() == Unit::Utf8 {
            return Ok(edits.to_vec());
        }
        edits
            .iter()
            .map(|e| {
                let start = self.session.from_byte(e.start)?;
                let end = self.session.from_byte(e.start + e.removed)?;
                Ok(Edit { start, removed: end - start, inserted: e.inserted.clone() })
            })
            .collect()
    }
}

/// Merges descending, non-overlapping byte edits of `text` into one when there are more than
/// [`EDIT_LIMIT`].
fn coalesce(text: &str, edits: Vec<Edit>) -> Vec<Edit> {
    let (Some(first), Some(last)) = (edits.last(), edits.first()) else { return edits };
    if edits.len() <= EDIT_LIMIT {
        return edits;
    }
    let (start, end) = (first.start, last.start + last.removed);
    let mut inserted = String::with_capacity(end - start);
    let mut at = start;
    for e in edits.iter().rev() {
        inserted.push_str(&text[at..e.start]);
        inserted.push_str(&e.inserted);
        at = e.start + e.removed;
    }
    inserted.push_str(&text[at..end]);
    vec![Edit { start, removed: end - start, inserted }]
}

/// The one edit, in bytes, that turns `old` into `new`: everything between their common prefix
/// and common suffix. None when they are equal.
fn difference(old: &str, new: &str) -> Option<Edit> {
    if old == new {
        return None;
    }
    let (a, b) = (old.as_bytes(), new.as_bytes());
    let mut prefix = a.iter().zip(b).take_while(|(x, y)| x == y).count();
    // The bytes before `prefix` are the same in both, so a boundary in one is a boundary in both.
    while !new.is_char_boundary(prefix) {
        prefix -= 1;
    }
    let room = a.len().min(b.len()) - prefix;
    let mut suffix = a.iter().rev().zip(b.iter().rev()).take(room).take_while(|(x, y)| x == y).count();
    while !new.is_char_boundary(b.len() - suffix) {
        suffix -= 1;
    }
    Some(Edit { start: prefix, removed: a.len() - prefix - suffix, inserted: new[prefix..b.len() - suffix].to_owned() })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn query(pattern: &str, regex: bool) -> Query {
        Query { pattern: pattern.into(), regex, match_case: true, whole_word: false }
    }

    fn text(doc: &Document) -> String {
        doc.session.text()
    }

    #[test]
    fn search_finds_byte_ranges_of_a_copy() {
        let mut doc = Document::new("caf\u{E9} cafe caf\u{E9}", Unit::Utf8);
        let mut job = doc.begin_search(&query("caf\u{E9}", false)).unwrap();
        // Typing after the search began does not disturb it.
        doc.session.apply_user(&[Edit { start: 0, removed: 0, inserted: "x".into() }]).unwrap();
        job.run();
        assert_eq!(job.matches(), &[0..5, 11..16]);
        assert!(!job.truncated());
        assert_ne!(job.revision(), doc.session.revision());
        assert!(matches!(doc.begin_search(&query("(", true)), Err(DocumentError::Invalid(_))));
    }

    #[test]
    fn replace_all_is_one_undo_step_and_refuses_stale_results() {
        let mut doc = Document::new("a1 b2 c3", Unit::Utf8);
        let q = query(r"([a-z])(\d)", true);
        let mut job = doc.begin_replace_all(&q, "$2$1").unwrap();
        job.run();
        assert_eq!(job.count(), 3);
        let edits = doc.finish_replace_all(&job).unwrap();
        assert_eq!(edits.len(), 3);
        assert!(edits.windows(2).all(|w| w[0].start > w[1].start), "descending");
        assert_eq!(text(&doc), "1a 2b 3c");
        doc.session.undo().unwrap();
        assert_eq!(text(&doc), "a1 b2 c3");

        let mut job = doc.begin_replace_all(&q, "-").unwrap();
        doc.session.apply_user(&[Edit { start: 0, removed: 0, inserted: "z".into() }]).unwrap();
        job.run();
        assert!(matches!(doc.finish_replace_all(&job), Err(DocumentError::Stale { .. })));
        assert_eq!(text(&doc), "za1 b2 c3");
    }

    #[test]
    fn many_replacements_become_one_edit() {
        let source = "ab".repeat(EDIT_LIMIT + 5);
        let mut doc = Document::new(&source, Unit::Utf8);
        let mut job = doc.begin_replace_all(&query("b", false), "c").unwrap();
        job.run();
        assert_eq!(job.count(), EDIT_LIMIT + 5);
        let edits = doc.finish_replace_all(&job).unwrap();
        assert_eq!(edits.len(), 1);
        assert_eq!((edits[0].start, edits[0].removed), (1, source.len() - 1));
        assert_eq!(text(&doc), "ac".repeat(EDIT_LIMIT + 5));
    }

    #[test]
    fn replace_match_checks_the_selection_and_expands_groups() {
        let mut doc = Document::new("x=1; y=22;", Unit::Utf8);
        let q = query(r"(\w)=(\d+)", true);
        assert!(doc.replace_match(&q, "$2=$1", 1, 4).is_err(), "not a match");
        assert!(doc.replace_match(&q, "$2=$1", 5, 8).is_err(), "only part of a match");
        let edits = doc.replace_match(&q, "$2=$1", 5, 9).unwrap();
        assert_eq!(edits, vec![Edit { start: 5, removed: 4, inserted: "22=y".into() }]);
        assert_eq!(text(&doc), "x=1; 22=y;");
        let plain = query("x=1", false);
        doc.replace_match(&plain, "$1", 0, 3).unwrap();
        assert_eq!(text(&doc), "$1; 22=y;");
    }

    #[test]
    fn reload_applies_the_difference_as_one_undo_step() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("r.txt");
        std::fs::write(&path, "one\ntwo\nthree\n").unwrap();
        let mut doc = Document::open(&path, Unit::Utf8).unwrap();
        assert_eq!(doc.disk_state(), DiskState::Unchanged);
        doc.session.apply_user(&[Edit { start: 0, removed: 0, inserted: "mine ".into() }]).unwrap();

        std::fs::write(&path, "one\n2\nthree\nfour\n").unwrap();
        assert_eq!(doc.disk_state(), DiskState::Changed);
        let stamp = doc.stamp;
        doc.acknowledge_disk();
        assert_eq!(doc.disk_state(), DiskState::Unchanged);
        doc.stamp = stamp;
        let mut job = doc.begin_reload(None).unwrap();
        job.run();
        let edits = doc.finish_reload(&mut job).unwrap();
        assert_eq!(edits.len(), 1);
        assert_eq!(text(&doc), "one\n2\nthree\nfour\n");
        assert!(!doc.session.is_dirty());
        assert_eq!(doc.disk_state(), DiskState::Unchanged);
        doc.session.undo().unwrap();
        assert_eq!(text(&doc), "mine one\ntwo\nthree\n");
        assert!(doc.session.is_dirty());

        std::fs::remove_file(&path).unwrap();
        assert_eq!(doc.disk_state(), DiskState::Missing);
        let mut job = doc.begin_reload(None).unwrap();
        job.run();
        assert!(matches!(doc.finish_reload(&mut job), Err(DocumentError::Io { .. })));
    }

    #[test]
    fn reload_with_an_encoding_reinterprets_the_bytes() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("e.txt");
        std::fs::write(&path, "caf\u{E9}").unwrap();
        let mut doc = Document::open(&path, Unit::Utf8).unwrap();
        let mut job = doc.begin_reload(Some(Encoding::Windows1252)).unwrap();
        job.run();
        doc.finish_reload(&mut job).unwrap();
        assert_eq!(text(&doc), "caf\u{C3}\u{A9}");
        assert_eq!(doc.encoding, Encoding::Windows1252);
        assert!(!doc.session.is_dirty());

        let mut job = doc.begin_reload(Some(Encoding::Utf16Le)).unwrap();
        job.run();
        doc.finish_reload(&mut job).unwrap();
        assert!(doc.lossy, "five bytes are not whole UTF-16 units");
    }

    #[test]
    fn line_endings_convert_as_one_step() {
        let mut doc = Document::new("a\r\nb\nc\rd\n", Unit::Utf8);
        let edits = doc.convert_line_endings(LineEnding::Lf).unwrap();
        assert_eq!(edits.len(), 2);
        assert_eq!(text(&doc), "a\nb\nc\nd\n");
        assert!(doc.convert_line_endings(LineEnding::Lf).unwrap().is_empty());
        doc.convert_line_endings(LineEnding::CrLf).unwrap();
        assert_eq!(text(&doc), "a\r\nb\r\nc\r\nd\r\n");
        doc.session.undo().unwrap();
        doc.session.undo().unwrap();
        assert_eq!(text(&doc), "a\r\nb\nc\rd\n");
    }

    #[test]
    fn difference_keeps_whole_characters() {
        assert_eq!(difference("same", "same"), None);
        // \u{E9} and \u{E8} share their first byte; the edit must not split it.
        let edit = difference("caf\u{E9}!", "caf\u{E8}!").unwrap();
        assert_eq!((edit.start, edit.removed, edit.inserted.as_str()), (3, 2, "\u{E8}"));
        let edit = difference("aaa", "aa").unwrap();
        assert_eq!((edit.start, edit.removed, edit.inserted.as_str()), (2, 1, ""));
    }

    #[test]
    fn utf16_sessions_get_edits_in_their_unit() {
        let mut doc = Document::new("\u{1F600} a\r\nb", Unit::Utf16);
        let edits = doc.convert_line_endings(LineEnding::Lf).unwrap();
        assert_eq!((edits[0].start, edits[0].removed), (4, 2));
        assert_eq!(text(&doc), "\u{1F600} a\nb");
    }
}
