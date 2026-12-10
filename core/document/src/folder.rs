//! Find in files: search every matching file under a folder.
//!
//! The result lists each searched file with its match count and first matching lines, and keeps
//! the files with no match, so a page that did not take a change shows up (first-workflows plan,
//! shared foundation).

use std::path::{Path, PathBuf};

use regex::Regex;

use crate::file;

/// File-name patterns such as `*.html` or `index.*`; `*` matches any run, `?` one character.
#[derive(Clone, Debug, Default)]
pub struct Patterns(Vec<String>);

impl Patterns {
    /// Splits on `;`, `,` and spaces. An empty list matches everything.
    pub fn parse(text: &str) -> Patterns {
        Patterns(
            text.split([';', ',', ' ']).map(str::trim).filter(|p| !p.is_empty()).map(str::to_ascii_lowercase).collect(),
        )
    }

    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }

    pub fn matches(&self, name: &str) -> bool {
        let name = name.to_ascii_lowercase();
        self.0.iter().any(|p| wildcard(p.as_bytes(), name.as_bytes()))
    }
}

fn wildcard(pattern: &[u8], name: &[u8]) -> bool {
    match pattern.split_first() {
        None => name.is_empty(),
        Some((b'*', rest)) => (0..=name.len()).any(|i| wildcard(rest, &name[i..])),
        Some((b'?', rest)) => !name.is_empty() && wildcard(rest, &name[1..]),
        Some((c, rest)) => name.first() == Some(c) && wildcard(rest, &name[1..]),
    }
}

/// One matching line.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LineMatch {
    /// One-based.
    pub line: u64,
    pub text: String,
}

#[derive(Clone, Debug)]
pub struct FileResult {
    pub path: PathBuf,
    pub matches: u64,
    /// Up to [`LINES_PER_FILE`] lines.
    pub lines: Vec<LineMatch>,
    /// The file could not be read; the reason.
    pub error: Option<String>,
}

pub const LINES_PER_FILE: usize = 200;
/// Files above this size are listed with an error rather than searched.
pub const FILE_SIZE_LIMIT: u64 = 64 << 20;
const SKIPPED_FOLDERS: [&str; 3] = [".git", "node_modules", ".vs"];

/// Searches every file under `root` whose name matches `include` and not `exclude`, in path order.
pub fn search(root: &Path, include: &Patterns, exclude: &Patterns, regex: &Regex) -> Vec<FileResult> {
    let mut files = Vec::new();
    collect(root, include, exclude, &mut files);
    files.sort();
    files.into_iter().map(|path| search_file(path, regex)).collect()
}

fn collect(dir: &Path, include: &Patterns, exclude: &Patterns, out: &mut Vec<PathBuf>) {
    let Ok(entries) = std::fs::read_dir(dir) else { return };
    for entry in entries.flatten() {
        let name = entry.file_name().to_string_lossy().into_owned();
        let Ok(kind) = entry.file_type() else { continue };
        if kind.is_dir() {
            if !SKIPPED_FOLDERS.contains(&name.as_str()) && !exclude.matches(&name) {
                collect(&entry.path(), include, exclude, out);
            }
        } else if kind.is_file() && (include.is_empty() || include.matches(&name)) && !exclude.matches(&name) {
            out.push(entry.path());
        }
    }
}

fn search_file(path: PathBuf, regex: &Regex) -> FileResult {
    let mut result = FileResult { path, matches: 0, lines: Vec::new(), error: None };
    match std::fs::metadata(&result.path) {
        Ok(m) if m.len() > FILE_SIZE_LIMIT => {
            result.error = Some(format!("Not searched: larger than {} MB.", FILE_SIZE_LIMIT >> 20));
            return result;
        }
        Err(e) => {
            result.error = Some(e.to_string());
            return result;
        }
        Ok(_) => {}
    }
    let bytes = match std::fs::read(&result.path) {
        Ok(b) => b,
        Err(e) => {
            result.error = Some(e.to_string());
            return result;
        }
    };
    let text = file::decode(&bytes).text;
    let mut last_line = 0;
    let mut line_starts = vec![0usize];
    line_starts.extend(text.match_indices('\n').map(|(i, _)| i + 1));
    for m in regex.find_iter(&text) {
        if m.start() == m.end() {
            continue;
        }
        result.matches += 1;
        let line = line_starts.partition_point(|&s| s <= m.start());
        if line != last_line && result.lines.len() < LINES_PER_FILE {
            last_line = line;
            let start = line_starts[line - 1];
            let end = line_starts.get(line).map_or(text.len(), |&e| e - 1);
            let content: String = text[start..end].trim_end_matches('\r').chars().take(300).collect();
            result.lines.push(LineMatch { line: line as u64, text: content });
        }
    }
    result
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::find::Query;

    #[test]
    fn patterns() {
        let p = Patterns::parse("*.html; *.CSS index.?s");
        assert!(p.matches("a.html") && p.matches("site.css") && p.matches("index.js"));
        assert!(!p.matches("a.htm") && !p.matches("index.json"));
        assert!(Patterns::parse("").is_empty());
    }

    #[test]
    fn lists_files_with_and_without_matches() {
        let dir = tempfile::tempdir().unwrap();
        std::fs::write(dir.path().join("a.html"), "<nav>\nx</nav>\n<nav>").unwrap();
        std::fs::write(dir.path().join("b.html"), "no menu").unwrap();
        std::fs::write(dir.path().join("c.txt"), "<nav>").unwrap();
        std::fs::create_dir(dir.path().join(".git")).unwrap();
        std::fs::write(dir.path().join(".git").join("d.html"), "<nav>").unwrap();
        let regex = Query { pattern: "<nav>".into(), match_case: true, ..Query::default() }.compile().unwrap();
        let results = search(dir.path(), &Patterns::parse("*.html"), &Patterns::default(), &regex);
        assert_eq!(results.len(), 2);
        assert_eq!(results[0].matches, 2);
        assert_eq!(
            results[0].lines,
            vec![LineMatch { line: 1, text: "<nav>".into() }, LineMatch { line: 3, text: "<nav>".into() }]
        );
        assert_eq!(results[1].matches, 0);
    }
}
