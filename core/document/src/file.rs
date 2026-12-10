//! Reading and writing document files.
//!
//! Detection: a byte-order mark selects UTF-8, UTF-16 LE or UTF-16 BE. Without one, text that is
//! valid UTF-8 is UTF-8; anything else is read as Windows-1252, the declared legacy fallback. The
//! encoding is kept and used again on save: nothing is re-encoded silently.
//!
//! Line endings are not converted. The text keeps exactly the breaks the file had, and the
//! editor control is told which one to insert for Enter ([`LineEndings::dominant`]).

use std::fs::File;
use std::io::Write;
use std::path::Path;
use std::time::SystemTime;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Encoding {
    Utf8,
    Utf8Bom,
    Utf16Le,
    Utf16Be,
    Windows1252,
}

impl Encoding {
    pub fn label(self) -> &'static str {
        match self {
            Encoding::Utf8 => "UTF-8",
            Encoding::Utf8Bom => "UTF-8 with BOM",
            Encoding::Utf16Le => "UTF-16 LE",
            Encoding::Utf16Be => "UTF-16 BE",
            Encoding::Windows1252 => "Windows-1252",
        }
    }
}

pub struct Decoded {
    pub text: String,
    pub encoding: Encoding,
    /// Invalid sequences were replaced with U+FFFD, so the original bytes cannot be reproduced.
    pub lossy: bool,
}

pub fn decode(bytes: &[u8]) -> Decoded {
    if let Some(rest) = bytes.strip_prefix(&[0xEF, 0xBB, 0xBF]) {
        let (text, lossy) = encoding_rs::UTF_8.decode_without_bom_handling(rest);
        return Decoded { text: text.into_owned(), encoding: Encoding::Utf8Bom, lossy };
    }
    if let Some(rest) = bytes.strip_prefix(&[0xFF, 0xFE]) {
        let (text, lossy) = encoding_rs::UTF_16LE.decode_without_bom_handling(rest);
        return Decoded { text: text.into_owned(), encoding: Encoding::Utf16Le, lossy };
    }
    if let Some(rest) = bytes.strip_prefix(&[0xFE, 0xFF]) {
        let (text, lossy) = encoding_rs::UTF_16BE.decode_without_bom_handling(rest);
        return Decoded { text: text.into_owned(), encoding: Encoding::Utf16Be, lossy };
    }
    match std::str::from_utf8(bytes) {
        Ok(text) => Decoded { text: text.to_owned(), encoding: Encoding::Utf8, lossy: false },
        Err(_) => {
            let (text, _) = encoding_rs::WINDOWS_1252.decode_without_bom_handling(bytes);
            Decoded { text: text.into_owned(), encoding: Encoding::Windows1252, lossy: false }
        }
    }
}

/// Decodes bytes as one chosen encoding (Reopen with encoding), skipping that encoding's byte
/// order mark if the file has one. Invalid sequences become U+FFFD and make the result lossy.
pub fn decode_as(bytes: &[u8], encoding: Encoding) -> Decoded {
    let (decoder, rest) = match encoding {
        Encoding::Utf8 | Encoding::Utf8Bom => {
            (encoding_rs::UTF_8, bytes.strip_prefix(&[0xEF, 0xBB, 0xBF]).unwrap_or(bytes))
        }
        Encoding::Utf16Le => (encoding_rs::UTF_16LE, bytes.strip_prefix(&[0xFF, 0xFE]).unwrap_or(bytes)),
        Encoding::Utf16Be => (encoding_rs::UTF_16BE, bytes.strip_prefix(&[0xFE, 0xFF]).unwrap_or(bytes)),
        Encoding::Windows1252 => (encoding_rs::WINDOWS_1252, bytes),
    };
    let (text, lossy) = decoder.decode_without_bom_handling(rest);
    Decoded { text: text.into_owned(), encoding, lossy }
}

/// Encodes text for saving. Fails, naming the first character, when the encoding cannot hold it.
pub fn encode(text: &str, encoding: Encoding) -> Result<Vec<u8>, String> {
    encode_chunks(std::iter::once(text), encoding)
}

/// Encodes text given in pieces (a rope's chunks) without joining it first.
pub fn encode_chunks<'a>(chunks: impl Iterator<Item = &'a str> + Clone, encoding: Encoding) -> Result<Vec<u8>, String> {
    let capacity = chunks.clone().map(str::len).sum::<usize>();
    let mut out = Vec::with_capacity(capacity + 3);
    match encoding {
        Encoding::Utf8 => chunks.for_each(|c| out.extend_from_slice(c.as_bytes())),
        Encoding::Utf8Bom => {
            out.extend_from_slice(&[0xEF, 0xBB, 0xBF]);
            chunks.for_each(|c| out.extend_from_slice(c.as_bytes()));
        }
        Encoding::Utf16Le => {
            out.extend_from_slice(&[0xFF, 0xFE]);
            chunks.for_each(|c| c.encode_utf16().for_each(|u| out.extend(u.to_le_bytes())));
        }
        Encoding::Utf16Be => {
            out.extend_from_slice(&[0xFE, 0xFF]);
            chunks.for_each(|c| c.encode_utf16().for_each(|u| out.extend(u.to_be_bytes())));
        }
        Encoding::Windows1252 => {
            let mut encoder = encoding_rs::WINDOWS_1252.new_encoder();
            let mut buffer = [0u8; 8192];
            for chunk in chunks.map(Some).chain(std::iter::once(None)) {
                let (mut rest, last) = match chunk {
                    Some(c) => (c, false),
                    None => ("", true),
                };
                loop {
                    let (result, read, written) = encoder.encode_from_utf8_without_replacement(rest, &mut buffer, last);
                    out.extend_from_slice(&buffer[..written]);
                    rest = &rest[read..];
                    match result {
                        encoding_rs::EncoderResult::InputEmpty => break,
                        encoding_rs::EncoderResult::OutputFull => {}
                        encoding_rs::EncoderResult::Unmappable(c) => {
                            return Err(format!(
                                "Windows-1252 cannot hold U+{:04X} ({c}). Save in UTF-8 instead.",
                                u32::from(c)
                            ));
                        }
                    }
                }
            }
        }
    }
    Ok(out)
}

/// How many line breaks of each kind a text has.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub struct LineEndings {
    pub crlf: u64,
    pub lf: u64,
    pub cr: u64,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum LineEnding {
    CrLf,
    Lf,
    Cr,
}

impl LineEndings {
    pub fn count(text: &str) -> LineEndings {
        LineEndings::count_chunks(std::iter::once(text))
    }

    /// Counts text given in pieces; a CR LF split between two pieces counts once.
    pub fn count_chunks<'a>(chunks: impl Iterator<Item = &'a str>) -> LineEndings {
        let mut counts = LineEndings::default();
        let mut after_cr = false;
        for chunk in chunks {
            for &byte in chunk.as_bytes() {
                match byte {
                    b'\n' if after_cr => {
                        counts.cr -= 1;
                        counts.crlf += 1;
                    }
                    b'\n' => counts.lf += 1,
                    b'\r' => counts.cr += 1,
                    _ => {}
                }
                after_cr = byte == b'\r';
            }
        }
        counts
    }

    /// The kind to insert for new lines: the most common one, CRLF for a text with none (Windows).
    pub fn dominant(&self) -> LineEnding {
        if self.lf > self.crlf && self.lf >= self.cr {
            LineEnding::Lf
        } else if self.cr > self.crlf && self.cr > self.lf {
            LineEnding::Cr
        } else {
            LineEnding::CrLf
        }
    }

    pub fn is_mixed(&self) -> bool {
        [self.crlf, self.lf, self.cr].iter().filter(|&&n| n > 0).count() > 1
    }

    pub fn label(&self) -> &'static str {
        if self.is_mixed() {
            return "Mixed";
        }
        if self.crlf + self.lf + self.cr == 0 {
            return "None";
        }
        match self.dominant() {
            LineEnding::CrLf => "CRLF",
            LineEnding::Lf => "LF",
            LineEnding::Cr => "CR",
        }
    }
}

/// Size and modification time, to notice a file changed by another program.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct FileStamp {
    pub len: u64,
    pub modified: Option<SystemTime>,
}

impl FileStamp {
    pub fn read(path: &Path) -> std::io::Result<FileStamp> {
        let meta = std::fs::metadata(path)?;
        Ok(FileStamp { len: meta.len(), modified: meta.modified().ok() })
    }
}

/// Writes `bytes` to a temporary file beside `path`, flushes it to disk, then renames it over
/// `path`. A failure at any point leaves the original file as it was.
pub fn write_atomic(path: &Path, bytes: &[u8]) -> std::io::Result<()> {
    let dir = path.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or(Path::new("."));
    let name = path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let temporary = dir.join(format!(".{name}.{}.jupiter-save", std::process::id()));
    let result = (|| {
        let mut file = File::create(&temporary)?;
        file.write_all(bytes)?;
        file.sync_all()?;
        drop(file);
        std::fs::rename(&temporary, path)
    })();
    if result.is_err() {
        let _ = std::fs::remove_file(&temporary);
    }
    result
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn detects_and_round_trips_each_encoding() {
        let text = "caf\u{E9} \u{201C}quoted\u{201D}\r\n";
        for encoding in [Encoding::Utf8, Encoding::Utf8Bom, Encoding::Utf16Le, Encoding::Utf16Be, Encoding::Windows1252]
        {
            let bytes = encode(text, encoding).unwrap();
            let decoded = decode(&bytes);
            assert_eq!(decoded.encoding, encoding, "{encoding:?}");
            assert_eq!(decoded.text, text);
            assert!(!decoded.lossy);
        }
    }

    #[test]
    fn invalid_utf8_falls_back_to_windows_1252() {
        let decoded = decode(b"na\xEFve \x93x\x94");
        assert_eq!(decoded.encoding, Encoding::Windows1252);
        assert_eq!(decoded.text, "na\u{EF}ve \u{201C}x\u{201D}");
    }

    #[test]
    fn windows_1252_refuses_characters_it_cannot_hold() {
        let error = encode("snow \u{2603}", Encoding::Windows1252).unwrap_err();
        assert!(error.contains("U+2603"), "{error}");
    }

    #[test]
    fn line_endings_are_counted_and_labelled() {
        let mixed = LineEndings::count("a\r\nb\nc\rd\r\n");
        assert_eq!((mixed.crlf, mixed.lf, mixed.cr), (2, 1, 1));
        assert_eq!(mixed.label(), "Mixed");
        assert_eq!(mixed.dominant(), LineEnding::CrLf);
        assert_eq!(LineEndings::count("a\nb\n").label(), "LF");
        assert_eq!(LineEndings::count("a").label(), "None");
        assert_eq!(LineEndings::count("").dominant(), LineEnding::CrLf);
    }

    #[test]
    fn pieces_count_and_encode_as_the_whole() {
        let pieces = ["a\r", "\nb\u{E9}\r", "c\n"];
        let whole = pieces.concat();
        assert_eq!(LineEndings::count_chunks(pieces.iter().copied()), LineEndings::count(&whole));
        assert_eq!(LineEndings::count(&whole), LineEndings { crlf: 1, lf: 1, cr: 1 });
        for encoding in [Encoding::Utf8Bom, Encoding::Utf16Be, Encoding::Windows1252] {
            assert_eq!(encode_chunks(pieces.iter().copied(), encoding).unwrap(), encode(&whole, encoding).unwrap());
        }
    }

    #[test]
    fn atomic_write_replaces_and_leaves_no_temporary() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("x.txt");
        std::fs::write(&path, "old").unwrap();
        write_atomic(&path, b"new").unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), b"new");
        assert_eq!(std::fs::read_dir(dir.path()).unwrap().count(), 1);
    }
}
