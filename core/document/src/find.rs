//! Search and replace within one text.
//!
//! Regular expressions use the Rust `regex` crate's syntax (no look-around or backreferences;
//! the find bar says so). Plain searches are escaped into the same engine, so both kinds share
//! one code path. Matches and replacements are byte ranges of the searched text.

use regex::{Regex, RegexBuilder};

#[derive(Clone, Debug, Default)]
pub struct Query {
    pub pattern: String,
    pub regex: bool,
    pub match_case: bool,
    pub whole_word: bool,
}

/// The most matches one search reports; the count says when there were more.
pub const MATCH_LIMIT: usize = 100_000;

impl Query {
    pub fn compile(&self) -> Result<Regex, String> {
        if self.pattern.is_empty() {
            return Err("Enter something to find.".into());
        }
        let body = if self.regex { self.pattern.clone() } else { regex::escape(&self.pattern) };
        let body = if self.whole_word { format!(r"\b(?:{body})\b") } else { body };
        RegexBuilder::new(&body)
            .case_insensitive(!self.match_case)
            .multi_line(true)
            .size_limit(64 << 20)
            .build()
            .map_err(|e| match e {
                regex::Error::Syntax(s) => format!("The pattern is not a valid regular expression: {s}"),
                other => other.to_string(),
            })
    }
}

/// Byte ranges of the matches in `text[range]`, as offsets into `text`, and whether the limit cut them short.
pub fn find_all(regex: &Regex, text: &str, range: std::ops::Range<usize>) -> (Vec<(usize, usize)>, bool) {
    let mut matches = Vec::new();
    for m in regex.find_iter(&text[range.clone()]) {
        if matches.len() == MATCH_LIMIT {
            return (matches, true);
        }
        // Empty matches (such as `^`) cannot be selected or replaced usefully.
        if m.start() < m.end() {
            matches.push((range.start + m.start(), range.start + m.end()));
        }
    }
    (matches, false)
}

/// Replacements for every match in `text[range]`, as (byte start, byte length, new text), in
/// order, each in offsets of the original text. With a regex, `$1` and `${name}` expand groups;
/// a plain replacement is inserted literally.
pub fn replace_all(
    regex: &Regex,
    query: &Query,
    replacement: &str,
    text: &str,
    range: std::ops::Range<usize>,
) -> Vec<(usize, usize, String)> {
    let slice = &text[range.clone()];
    let mut out = Vec::new();
    for caps in regex.captures_iter(slice) {
        let m = caps.get(0).expect("group 0 always matches");
        if m.start() == m.end() {
            continue;
        }
        let new = if query.regex {
            let mut s = String::new();
            caps.expand(replacement, &mut s);
            s
        } else {
            replacement.to_string()
        };
        out.push((range.start + m.start(), m.end() - m.start(), new));
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn q(pattern: &str, regex: bool, match_case: bool, whole_word: bool) -> Query {
        Query { pattern: pattern.into(), regex, match_case, whole_word }
    }

    #[test]
    fn plain_search_escapes_and_ignores_case_by_default() {
        let r = q("a.b", false, false, false).compile().unwrap();
        let (m, more) = find_all(&r, "A.B axb a.b", 0..11);
        assert_eq!(m, vec![(0, 3), (8, 11)]);
        assert!(!more);
    }

    #[test]
    fn whole_word_and_range() {
        let r = q("cat", false, true, true).compile().unwrap();
        let text = "cat concat cat";
        assert_eq!(find_all(&r, text, 0..text.len()).0, vec![(0, 3), (11, 14)]);
        assert_eq!(find_all(&r, text, 4..text.len()).0, vec![(11, 14)]);
    }

    #[test]
    fn regex_replacement_expands_groups_plain_does_not() {
        let query = q(r"(\w+)@(\w+)", true, true, false);
        let r = query.compile().unwrap();
        let text = "me@home you@work";
        let edits = replace_all(&r, &query, "$2:$1", text, 0..text.len());
        assert_eq!(edits, vec![(0, 7, "home:me".into()), (8, 8, "work:you".into())]);

        let plain = q("@", false, true, false);
        let edits = replace_all(&plain.compile().unwrap(), &plain, "$1", text, 0..text.len());
        assert_eq!(edits[0], (2, 1, "$1".into()));
    }

    #[test]
    fn bad_patterns_say_why() {
        assert!(q("(", true, true, false).compile().unwrap_err().contains("not a valid regular expression"));
        assert!(q("", false, true, false).compile().is_err());
    }
}
