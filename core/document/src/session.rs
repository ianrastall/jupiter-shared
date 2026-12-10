//! The authoritative text of one document.
//!
//! Grown from Jupiter Edit's control-harness mock session. Differences: the unit is fixed per
//! session, typing is gathered into word-sized undo steps, and the saved state is tracked so the
//! shell can show it.
//!
//! Positions are in the session's [`Unit`], the editor control's own. Internally the session works
//! in Unicode scalar values (chars). A position inside a character is rejected, never rounded.

use ropey::Rope;

/// The unit a control counts text positions in.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Unit {
    /// UTF-8 bytes, as Scintilla and Rust count.
    Utf8,
    /// UTF-16 code units, as WinUI, CodeMirror and Monaco count.
    Utf16,
    /// Unicode scalar values.
    Char,
}

/// Who made an edit.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Origin {
    User,
    External,
}

/// One replacement: remove `removed` units at `start`, then insert `inserted` there.
#[derive(Clone, PartialEq, Eq, Debug)]
pub struct Edit {
    pub start: usize,
    pub removed: usize,
    pub inserted: String,
}

#[derive(Clone, PartialEq, Eq, Debug)]
pub enum SessionError {
    /// The position is past the end of the document.
    OutOfRange { position: usize, length: usize },
    /// The position falls inside a character in the session's unit.
    NotBoundary { position: usize },
}

impl std::fmt::Display for SessionError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            SessionError::OutOfRange { position, length } => {
                write!(f, "Position {position} is past the end of the document ({length}).")
            }
            SessionError::NotBoundary { position } => write!(f, "Position {position} is inside a character."),
        }
    }
}

impl std::error::Error for SessionError {}

/// An applied edit in char positions, with the text it removed.
#[derive(Clone, Debug)]
struct Recorded {
    start: usize,
    removed: String,
    inserted: String,
}

/// One undo step.
#[derive(Clone, Debug)]
struct Step {
    /// Unique within the session; identifies the saved state.
    id: u64,
    edits: Vec<Recorded>,
    /// Typed text that later typing may still join.
    typing: bool,
}

pub struct Session {
    rope: Rope,
    unit: Unit,
    revision: u64,
    undo: Vec<Step>,
    redo: Vec<Step>,
    next_step: u64,
    /// The id of the top undo step when last saved or loaded; 0 is the empty history.
    saved_step: u64,
}

impl Session {
    pub fn new(text: &str, unit: Unit) -> Session {
        Session {
            rope: Rope::from_str(text),
            unit,
            revision: 0,
            undo: Vec::new(),
            redo: Vec::new(),
            next_step: 1,
            saved_step: 0,
        }
    }

    pub fn unit(&self) -> Unit {
        self.unit
    }

    pub fn text(&self) -> String {
        self.rope.to_string()
    }

    pub fn rope(&self) -> &Rope {
        &self.rope
    }

    /// Increases with every change, including undo and redo.
    pub fn revision(&self) -> u64 {
        self.revision
    }

    pub fn can_undo(&self) -> bool {
        !self.undo.is_empty()
    }

    pub fn can_redo(&self) -> bool {
        !self.redo.is_empty()
    }

    pub fn undo_depth(&self) -> usize {
        self.undo.len()
    }

    /// Whether the text differs from the last saved or loaded state, judged by undo position.
    pub fn is_dirty(&self) -> bool {
        self.top_step() != self.saved_step
    }

    pub fn mark_saved(&mut self) {
        self.saved_step = self.top_step();
        if let Some(top) = self.undo.last_mut() {
            top.typing = false;
        }
    }

    /// Ends the current typing step and returns the point in the history it leaves, for
    /// [`Session::mark_saved_at`] once a copy of this text has been written.
    pub fn checkpoint(&mut self) -> u64 {
        self.break_typing();
        self.top_step()
    }

    /// Records that the text at a [`Session::checkpoint`] is saved. If the history has moved
    /// since, the document is dirty until undo or redo returns to that point.
    pub fn mark_saved_at(&mut self, checkpoint: u64) {
        self.saved_step = checkpoint;
    }

    /// Ends the current typing step, so the next keystroke starts a new undo step.
    pub fn break_typing(&mut self) {
        if let Some(top) = self.undo.last_mut() {
            top.typing = false;
        }
    }

    fn top_step(&self) -> u64 {
        self.undo.last().map_or(0, |s| s.id)
    }

    /// Applies the edits of one user action. Consecutive typing within a word joins one undo step.
    pub fn apply_user(&mut self, edits: &[Edit]) -> Result<(), SessionError> {
        let recorded = self.apply_all(edits)?;
        if recorded.is_empty() {
            return Ok(());
        }
        let typed = recorded.len() == 1 && is_typing(&recorded[0]);
        if typed
            && recorded[0].removed.is_empty()
            && let Some(top) = self.undo.last_mut().filter(|t| t.typing)
        {
            let last = top.edits.last().expect("steps are never empty");
            let follows = last.start + last.inserted.chars().count() == recorded[0].start;
            // A word starts a new step after the spaces that end one; spaces typed before any
            // word (" tree") belong with the word that follows them.
            let new_word = last.inserted.ends_with(char::is_whitespace)
                && !last.inserted.trim().is_empty()
                && !recorded[0].inserted.starts_with(char::is_whitespace);
            if follows && !new_word {
                let r = &recorded[0];
                if let Some(last) = top.edits.last_mut() {
                    last.inserted.push_str(&r.inserted);
                }
                if top.id == self.saved_step {
                    // The saved state no longer matches this step's end.
                    top.id = self.next_step;
                    self.next_step += 1;
                }
                self.redo.clear();
                return Ok(());
            }
        }
        self.push_step(recorded, typed);
        Ok(())
    }

    /// Applies edits the session originates as one undo step. Returns them for the control.
    pub fn apply_external(&mut self, edits: &[Edit]) -> Result<Vec<Edit>, SessionError> {
        let recorded = self.apply_all(edits)?;
        if !recorded.is_empty() {
            self.push_step(recorded, false);
        }
        Ok(edits.iter().filter(|e| e.removed > 0 || !e.inserted.is_empty()).cloned().collect())
    }

    fn push_step(&mut self, edits: Vec<Recorded>, typing: bool) {
        if let Some(top) = self.undo.last_mut() {
            top.typing = false;
        }
        self.undo.push(Step { id: self.next_step, edits, typing });
        self.next_step += 1;
        self.redo.clear();
    }

    /// Applies edits in order, each in positions valid after the ones before. On failure the
    /// edits already applied are reversed, so the text is unchanged.
    fn apply_all(&mut self, edits: &[Edit]) -> Result<Vec<Recorded>, SessionError> {
        let mut recorded = Vec::with_capacity(edits.len());
        for edit in edits {
            match self.apply_one(edit) {
                Ok(Some(r)) => recorded.push(r),
                Ok(None) => {}
                Err(e) => {
                    for r in recorded.iter().rev() {
                        self.splice(r.start, &r.inserted, &r.removed);
                    }
                    return Err(e);
                }
            }
        }
        if !recorded.is_empty() {
            self.revision += 1;
        }
        Ok(recorded)
    }

    fn apply_one(&mut self, edit: &Edit) -> Result<Option<Recorded>, SessionError> {
        let start = self.unit_to_char(edit.start)?;
        let end_position = edit
            .start
            .checked_add(edit.removed)
            .ok_or(SessionError::OutOfRange { position: usize::MAX, length: self.len(self.unit) })?;
        let end = self.unit_to_char(end_position)?;
        if start == end && edit.inserted.is_empty() {
            return Ok(None);
        }
        let removed = self.rope.slice(start..end).to_string();
        self.rope.remove(start..end);
        self.rope.insert(start, &edit.inserted);
        Ok(Some(Recorded { start, removed, inserted: edit.inserted.clone() }))
    }

    /// Reverses the last undo step. Returns the edits to apply to the control, in order.
    pub fn undo(&mut self) -> Result<Vec<Edit>, SessionError> {
        let Some(mut step) = self.undo.pop() else { return Ok(Vec::new()) };
        step.typing = false;
        // Typing after an undo starts a new step; it must not join the step now on top.
        self.break_typing();
        let mut edits = Vec::with_capacity(step.edits.len());
        for r in step.edits.iter().rev() {
            edits.push(self.splice(r.start, &r.inserted, &r.removed));
        }
        self.redo.push(step);
        self.revision += 1;
        Ok(edits)
    }

    /// Repeats the last undone step.
    pub fn redo(&mut self) -> Result<Vec<Edit>, SessionError> {
        let Some(step) = self.redo.pop() else { return Ok(Vec::new()) };
        let mut edits = Vec::with_capacity(step.edits.len());
        for r in &step.edits {
            edits.push(self.splice(r.start, &r.removed, &r.inserted));
        }
        if let Some(top) = self.undo.last_mut() {
            top.typing = false;
        }
        self.undo.push(step);
        self.revision += 1;
        Ok(edits)
    }

    /// Replaces `old` at char `start` with `new`, returning the edit in the session's unit.
    fn splice(&mut self, start: usize, old: &str, new: &str) -> Edit {
        let edit =
            Edit { start: self.char_to_unit(start), removed: measure(self.unit, old), inserted: new.to_string() };
        self.rope.remove(start..start + old.chars().count());
        self.rope.insert(start, new);
        edit
    }

    pub fn len(&self, unit: Unit) -> usize {
        match unit {
            Unit::Utf8 => self.rope.len_bytes(),
            Unit::Utf16 => self.rope.len_utf16_cu(),
            Unit::Char => self.rope.len_chars(),
        }
    }

    pub fn is_empty(&self) -> bool {
        self.rope.len_bytes() == 0
    }

    /// The text between two positions in the session's unit.
    pub fn slice(&self, start: usize, end: usize) -> Result<String, SessionError> {
        let (s, e) = (self.unit_to_char(start)?, self.unit_to_char(end)?);
        if s > e {
            return Err(SessionError::OutOfRange { position: start, length: end });
        }
        Ok(self.rope.slice(s..e).to_string())
    }

    /// Converts a UTF-8 byte offset of the text to the session's unit. Used to map results of
    /// parsers, which report byte ranges, into control positions.
    pub fn from_byte(&self, byte: usize) -> Result<usize, SessionError> {
        if byte > self.rope.len_bytes() {
            return Err(SessionError::OutOfRange { position: byte, length: self.rope.len_bytes() });
        }
        let c = self.rope.byte_to_char(byte);
        if self.rope.char_to_byte(c) != byte {
            return Err(SessionError::NotBoundary { position: byte });
        }
        Ok(self.char_to_unit(c))
    }

    /// Converts a position in the session's unit to a UTF-8 byte offset.
    pub fn to_byte(&self, position: usize) -> Result<usize, SessionError> {
        Ok(self.rope.char_to_byte(self.unit_to_char(position)?))
    }

    /// The zero-based line containing a position in the session's unit.
    pub fn line_of(&self, position: usize) -> Result<usize, SessionError> {
        Ok(self.rope.char_to_line(self.unit_to_char(position)?))
    }

    fn unit_to_char(&self, position: usize) -> Result<usize, SessionError> {
        let length = self.len(self.unit);
        if position > length {
            return Err(SessionError::OutOfRange { position, length });
        }
        let c = match self.unit {
            Unit::Utf8 => self.rope.byte_to_char(position),
            Unit::Utf16 => self.rope.utf16_cu_to_char(position),
            Unit::Char => return Ok(position),
        };
        if self.char_to_unit(c) != position {
            return Err(SessionError::NotBoundary { position });
        }
        Ok(c)
    }

    fn char_to_unit(&self, c: usize) -> usize {
        match self.unit {
            Unit::Utf8 => self.rope.char_to_byte(c),
            Unit::Utf16 => self.rope.char_to_utf16_cu(c),
            Unit::Char => c,
        }
    }
}

/// Typing: a few characters with no line break, inserted or typed over a selection. Only a plain
/// insertion joins an existing step; typing over a selection starts one that later typing joins.
fn is_typing(r: &Recorded) -> bool {
    !r.inserted.is_empty() && r.inserted.chars().count() <= 4 && !r.inserted.contains(['\n', '\r'])
}

/// The length of `text` in `unit`.
pub fn measure(unit: Unit, text: &str) -> usize {
    match unit {
        Unit::Utf8 => text.len(),
        Unit::Utf16 => text.encode_utf16().count(),
        Unit::Char => text.chars().count(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn edit(start: usize, removed: usize, inserted: &str) -> Edit {
        Edit { start, removed, inserted: inserted.to_string() }
    }

    fn type_text(s: &mut Session, mut at: usize, text: &str) {
        for c in text.chars() {
            s.apply_user(&[edit(at, 0, &c.to_string())]).unwrap();
            at += c.len_utf8();
        }
    }

    #[test]
    fn typing_joins_one_step_per_word() {
        let mut s = Session::new("", Unit::Utf8);
        type_text(&mut s, 0, "hello big world");
        assert_eq!(s.undo_depth(), 3);
        s.undo().unwrap();
        assert_eq!(s.text(), "hello big ");
        s.undo().unwrap();
        assert_eq!(s.text(), "hello ");
        s.redo().unwrap();
        s.redo().unwrap();
        assert_eq!(s.text(), "hello big world");
    }

    #[test]
    fn typing_over_a_selection_is_one_step_with_what_follows() {
        let mut s = Session::new("2. Nf3 d6", Unit::Utf8);
        s.apply_user(&[edit(3, 3, "K")]).unwrap();
        type_text(&mut s, 4, "e3");
        assert_eq!(s.text(), "2. Ke3 d6");
        assert_eq!(s.undo_depth(), 1);
        s.undo().unwrap();
        assert_eq!(s.text(), "2. Nf3 d6");
    }

    #[test]
    fn spaces_typed_after_a_word_join_the_next_word() {
        let mut s = Session::new("pear", Unit::Utf8);
        s.mark_saved();
        type_text(&mut s, 4, " tree house");
        assert_eq!(s.undo_depth(), 2);
        s.undo().unwrap();
        assert_eq!(s.text(), "pear tree ");
        s.undo().unwrap();
        assert_eq!(s.text(), "pear");
        assert!(!s.is_dirty());
    }

    #[test]
    fn typing_elsewhere_or_a_line_break_starts_a_step() {
        let mut s = Session::new("ab", Unit::Utf8);
        s.apply_user(&[edit(2, 0, "c")]).unwrap();
        s.apply_user(&[edit(0, 0, "x")]).unwrap();
        s.apply_user(&[edit(4, 0, "\n")]).unwrap();
        s.apply_user(&[edit(5, 0, "d")]).unwrap();
        assert_eq!(s.text(), "xabc\nd");
        assert_eq!(s.undo_depth(), 4);
    }

    #[test]
    fn dirty_follows_undo_position() {
        let mut s = Session::new("a", Unit::Utf8);
        assert!(!s.is_dirty());
        type_text(&mut s, 1, "bc");
        assert!(s.is_dirty());
        s.mark_saved();
        assert!(!s.is_dirty());
        // Typing after a save starts a new step rather than extending the saved one.
        type_text(&mut s, 3, "d");
        assert!(s.is_dirty());
        s.undo().unwrap();
        assert!(!s.is_dirty());
        s.undo().unwrap();
        assert!(s.is_dirty());
        s.redo().unwrap();
        assert!(!s.is_dirty());
    }

    #[test]
    fn external_edits_are_one_step_and_undo_in_reverse() {
        let mut s = Session::new("a b c", Unit::Char);
        s.apply_external(&[edit(0, 1, "AA"), edit(3, 1, "BB"), edit(6, 1, "CC")]).unwrap();
        assert_eq!(s.text(), "AA BB CC");
        assert_eq!(s.undo_depth(), 1);
        assert_eq!(s.undo().unwrap(), vec![edit(6, 2, "c"), edit(3, 2, "b"), edit(0, 2, "a")]);
        assert_eq!(s.text(), "a b c");
    }

    #[test]
    fn a_failed_action_changes_nothing() {
        let mut s = Session::new("abc", Unit::Utf8);
        assert!(s.apply_user(&[edit(0, 1, "x"), edit(9, 0, "y")]).is_err());
        assert_eq!(s.text(), "abc");
        assert_eq!((s.revision(), s.undo_depth()), (0, 0));
    }

    #[test]
    fn positions_inside_characters_are_rejected() {
        let mut s = Session::new("a\u{1F600}b", Unit::Utf8);
        assert_eq!(s.apply_user(&[edit(2, 0, "x")]), Err(SessionError::NotBoundary { position: 2 }));
        assert_eq!(s.from_byte(5).unwrap(), 5);
        let u = Session::new("a\u{1F600}b", Unit::Utf16);
        assert_eq!(u.from_byte(5).unwrap(), 3);
        assert_eq!(u.to_byte(3).unwrap(), 5);
        assert!(u.from_byte(3).is_err());
    }
}
