#pragma once

// C++ access to the Rust document core through core.h: owning handles and std::expected errors.
// Qt-free; the view models convert at their boundary.

#include <jupiter/core.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace jupiter::core {

enum class ErrorKind : std::int32_t {
    InvalidArgument = JC_INVALID_ARGUMENT,
    Io = JC_IO,
    Encoding = JC_ENCODING,
    Position = JC_POSITION,
    Stale = JC_STALE,
    Internal = JC_INTERNAL,
};

enum class Encoding : std::int32_t {
    Utf8 = JC_ENCODING_UTF8,
    Utf8Bom = JC_ENCODING_UTF8_BOM,
    Utf16Le = JC_ENCODING_UTF16_LE,
    Utf16Be = JC_ENCODING_UTF16_BE,
    Windows1252 = JC_ENCODING_WINDOWS_1252,
};

enum class LineEnding : std::int32_t {
    CrLf = JC_LINE_ENDING_CRLF,
    Lf = JC_LINE_ENDING_LF,
    Cr = JC_LINE_ENDING_CR,
};

// The document's file compared with what was last read or written.
enum class DiskState : std::int32_t {
    Unchanged = JC_DISK_UNCHANGED,
    Changed = JC_DISK_CHANGED,
    Missing = JC_DISK_MISSING,
};

// A search or replace query.
struct Query {
    std::string pattern;
    bool regex = false;
    bool matchCase = false;
    bool wholeWord = false;

    friend bool operator==(const Query&, const Query&) = default;
};

// A byte range of the text.
struct Range {
    std::size_t start = 0;
    std::size_t end = 0;

    friend bool operator==(const Range&, const Range&) = default;
};

struct Error {
    ErrorKind kind = ErrorKind::Internal;
    std::string message;
};

template <typename T>
using Result = std::expected<T, Error>;

// One replacement in UTF-8 byte positions.
struct Edit {
    std::size_t start = 0;
    std::size_t removed = 0;
    std::string inserted;

    friend bool operator==(const Edit&, const Edit&) = default;
};

struct LineEndings {
    std::uint64_t crlf = 0;
    std::uint64_t lf = 0;
    std::uint64_t cr = 0;

    // The kind to insert for new lines: the most common, CRLF for a text with none.
    [[nodiscard]] LineEnding dominant() const noexcept
    {
        if (lf > crlf && lf >= cr)
            return LineEnding::Lf;
        if (cr > crlf && cr > lf)
            return LineEnding::Cr;
        return LineEnding::CrLf;
    }

    [[nodiscard]] bool mixed() const noexcept { return (crlf > 0) + (lf > 0) + (cr > 0) > 1; }

    // "CRLF", "LF", "CR", "Mixed" or "None", as the status bar shows it.
    [[nodiscard]] std::string_view label() const noexcept
    {
        if (mixed())
            return "Mixed";
        if (crlf + lf + cr == 0)
            return "None";
        switch (dominant()) {
        case LineEnding::Lf:
            return "LF";
        case LineEnding::Cr:
            return "CR";
        case LineEnding::CrLf:
            break;
        }
        return "CRLF";
    }
};

struct DocumentState {
    std::uint64_t revision = 0;
    std::uint64_t length = 0;
    Encoding encoding = Encoding::Utf8;
    bool dirty = false;
    bool canUndo = false;
    bool canRedo = false;
    bool lossy = false;
};

[[nodiscard]] inline std::string_view encodingLabel(Encoding encoding) noexcept
{
    switch (encoding) {
    case Encoding::Utf8:
        return "UTF-8";
    case Encoding::Utf8Bom:
        return "UTF-8 with BOM";
    case Encoding::Utf16Le:
        return "UTF-16 LE";
    case Encoding::Utf16Be:
        return "UTF-16 BE";
    case Encoding::Windows1252:
        return "Windows-1252";
    }
    return "UTF-8";
}

namespace detail {

inline jc_str in(std::string_view text) noexcept
{
    return {text.data(), text.size()};
}

inline std::string out(jc_str text)
{
    return text.size ? std::string(text.data, text.size) : std::string();
}

inline Error lastError(jc_status status)
{
    return {static_cast<ErrorKind>(status), out(jc_last_error())};
}

struct DocumentDeleter {
    void operator()(jc_document* d) const noexcept { jc_document_destroy(d); }
};

struct SaveDeleter {
    void operator()(jc_save* s) const noexcept { jc_save_destroy(s); }
};

struct SearchDeleter {
    void operator()(jc_search* s) const noexcept { jc_search_destroy(s); }
};

struct ReplaceDeleter {
    void operator()(jc_replace* r) const noexcept { jc_replace_destroy(r); }
};

struct ReloadDeleter {
    void operator()(jc_reload* r) const noexcept { jc_reload_destroy(r); }
};

struct EditListDeleter {
    void operator()(jc_edit_list* l) const noexcept { jc_edit_list_free(l); }
};

inline std::vector<Edit> takeEdits(jc_edit_list* raw)
{
    std::unique_ptr<jc_edit_list, EditListDeleter> list(raw);
    std::vector<Edit> edits;
    if (!list || list->count == 0)
        return edits;
    edits.reserve(list->count);
    for (const jc_edit& e : std::span(list->edits, list->count))
        edits.push_back({e.start, e.removed, out(e.inserted)});
    return edits;
}

inline jc_query query(const Query& q) noexcept
{
    return {in(q.pattern), static_cast<std::uint8_t>(q.regex), static_cast<std::uint8_t>(q.matchCase),
            static_cast<std::uint8_t>(q.wholeWord)};
}

inline std::vector<jc_edit> views(std::span<const Edit> edits)
{
    std::vector<jc_edit> raw;
    raw.reserve(edits.size());
    for (const Edit& e : edits)
        raw.push_back({e.start, e.removed, in(e.inserted)});
    return raw;
}

} // namespace detail

[[nodiscard]] inline std::string version()
{
    return detail::out(jc_version());
}

class Document;

// A copy of a document's text on its way to a file. run() may be called on any thread.
class SaveJob {
public:
    SaveJob() = default;

    [[nodiscard]] bool valid() const noexcept { return m_handle != nullptr; }

    // Encodes and writes. The outcome is reported by Document::finishSave.
    void run() noexcept { jc_save_run(m_handle.get()); }

private:
    friend class Document;
    explicit SaveJob(jc_save* handle) noexcept : m_handle(handle) {}
    std::unique_ptr<jc_save, detail::SaveDeleter> m_handle;
};

// Every match of a query in a copy of the text. run() may be called on any thread.
class SearchJob {
public:
    SearchJob() = default;

    [[nodiscard]] bool valid() const noexcept { return m_handle != nullptr; }
    void run() noexcept { jc_search_run(m_handle.get()); }

    // Byte ranges in ascending order, at most 100,000.
    [[nodiscard]] std::vector<Range> matches() const
    {
        const jc_range* raw = nullptr;
        std::size_t count = 0;
        std::uint8_t truncated = 0;
        std::uint64_t revision = 0;
        jc_search_results(m_handle.get(), &raw, &count, &truncated, &revision);
        std::vector<Range> out;
        out.reserve(count);
        for (const jc_range& r : std::span(raw, count))
            out.push_back({r.start, r.end});
        return out;
    }

    // Whether there were more matches than were returned.
    [[nodiscard]] bool truncated() const noexcept
    {
        const jc_range* raw = nullptr;
        std::size_t count = 0;
        std::uint8_t truncated = 0;
        std::uint64_t revision = 0;
        jc_search_results(m_handle.get(), &raw, &count, &truncated, &revision);
        return truncated != 0;
    }

private:
    friend class Document;
    explicit SearchJob(jc_search* handle) noexcept : m_handle(handle) {}
    std::unique_ptr<jc_search, detail::SearchDeleter> m_handle;
};

// Replace all, computed on a copy of the text. run() may be called on any thread.
class ReplaceJob {
public:
    ReplaceJob() = default;

    [[nodiscard]] bool valid() const noexcept { return m_handle != nullptr; }
    void run() noexcept { jc_replace_run(m_handle.get()); }

private:
    friend class Document;
    explicit ReplaceJob(jc_replace* handle) noexcept : m_handle(handle) {}
    std::unique_ptr<jc_replace, detail::ReplaceDeleter> m_handle;
};

// The document's file read again. run() may be called on any thread.
class ReloadJob {
public:
    ReloadJob() = default;

    [[nodiscard]] bool valid() const noexcept { return m_handle != nullptr; }
    void run() noexcept { jc_reload_run(m_handle.get()); }

private:
    friend class Document;
    explicit ReloadJob(jc_reload* handle) noexcept : m_handle(handle) {}
    std::unique_ptr<jc_reload, detail::ReloadDeleter> m_handle;
};

// The edits a Replace all applied and how many matches it replaced.
struct Replaced {
    std::vector<Edit> edits;
    std::size_t count = 0;
};

// One open document. Used by one thread at a time; it may move between threads.
class Document {
public:
    Document() = default;

    [[nodiscard]] static Result<Document> create(std::string_view text = {})
    {
        jc_document* raw = nullptr;
        if (const jc_status s = jc_document_create(detail::in(text), &raw); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return Document(raw);
    }

    // Reads and decodes a file. Blocking: call it off the GUI thread.
    [[nodiscard]] static Result<Document> open(std::string_view utf8Path)
    {
        jc_document* raw = nullptr;
        if (const jc_status s = jc_document_open(detail::in(utf8Path), &raw); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return Document(raw);
    }

    [[nodiscard]] bool valid() const noexcept { return m_handle != nullptr; }

    [[nodiscard]] DocumentState state() const noexcept
    {
        jc_document_state raw{};
        jc_document_get_state(m_handle.get(), &raw);
        return {raw.revision, raw.length, static_cast<Encoding>(raw.encoding), raw.dirty != 0,
                raw.can_undo != 0, raw.can_redo != 0, raw.lossy != 0};
    }

    // UTF-8; empty for a new document.
    [[nodiscard]] std::string path() const { return detail::out(jc_document_path(m_handle.get())); }

    [[nodiscard]] LineEndings lineEndings() const noexcept
    {
        jc_line_endings raw{};
        jc_document_line_endings(m_handle.get(), &raw);
        return {raw.crlf, raw.lf, raw.cr};
    }

    [[nodiscard]] std::string text() const
    {
        std::string text(static_cast<std::size_t>(state().length), '\0');
        std::size_t written = 0;
        jc_document_text(m_handle.get(), text.data(), text.size(), &written);
        text.resize(written);
        return text;
    }

    // The edits of one user action, already applied by the control.
    Result<void> applyUser(std::span<const Edit> edits)
    {
        const auto raw = detail::views(edits);
        if (const jc_status s = jc_document_apply_user(m_handle.get(), raw.data(), raw.size()); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return {};
    }

    // Edits the core originates, as one undo step; returns them for the control.
    Result<std::vector<Edit>> applyExternal(std::span<const Edit> edits)
    {
        const auto raw = detail::views(edits);
        jc_edit_list* list = nullptr;
        if (const jc_status s = jc_document_apply_external(m_handle.get(), raw.data(), raw.size(), &list); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return detail::takeEdits(list);
    }

    Result<std::vector<Edit>> undo()
    {
        jc_edit_list* list = nullptr;
        if (const jc_status s = jc_document_undo(m_handle.get(), &list); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return detail::takeEdits(list);
    }

    Result<std::vector<Edit>> redo()
    {
        jc_edit_list* list = nullptr;
        if (const jc_status s = jc_document_redo(m_handle.get(), &list); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return detail::takeEdits(list);
    }

    void breakTyping() noexcept { jc_document_break_typing(m_handle.get()); }

    // An empty path keeps the document's file; no encoding keeps its encoding.
    Result<SaveJob> beginSave(std::string_view utf8Path = {}, std::optional<Encoding> encoding = {})
    {
        jc_save* raw = nullptr;
        const std::int32_t code = encoding ? static_cast<std::int32_t>(*encoding) : JC_ENCODING_KEEP;
        if (const jc_status s = jc_save_begin(m_handle.get(), detail::in(utf8Path), code, &raw); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return SaveJob(raw);
    }

    Result<void> finishSave(SaveJob& job)
    {
        if (const jc_status s = jc_save_finish(m_handle.get(), job.m_handle.get()); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return {};
    }

    // Saves on the calling thread.
    Result<void> save(std::string_view utf8Path = {}, std::optional<Encoding> encoding = {})
    {
        auto job = beginSave(utf8Path, encoding);
        if (!job)
            return std::unexpected(job.error());
        job->run();
        return finishSave(*job);
    }

    [[nodiscard]] DiskState diskState() const noexcept
    {
        std::int32_t raw = JC_DISK_UNCHANGED;
        jc_document_disk_state(m_handle.get(), &raw);
        return static_cast<DiskState>(raw);
    }

    // Keeps the current text after the file changed on disk, so that change is reported once.
    void acknowledgeDisk() noexcept { jc_document_acknowledge_disk(m_handle.get()); }

    // Changes every line break to `kind` as one undo step; returns the edits for the control.
    Result<std::vector<Edit>> convertLineEndings(LineEnding kind)
    {
        jc_edit_list* list = nullptr;
        if (const jc_status s =
                jc_document_convert_line_endings(m_handle.get(), static_cast<std::int32_t>(kind), &list);
            s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return detail::takeEdits(list);
    }

    // Replaces the match at start..end, which must still be a whole match of the query.
    Result<std::vector<Edit>> replaceMatch(const Query& query, std::string_view replacement, std::size_t start,
                                           std::size_t end)
    {
        const jc_query raw = detail::query(query);
        jc_edit_list* list = nullptr;
        if (const jc_status s =
                jc_document_replace_match(m_handle.get(), &raw, detail::in(replacement), start, end, &list);
            s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return detail::takeEdits(list);
    }

    // Fails at once, saying why, when the pattern is empty or invalid.
    Result<SearchJob> beginSearch(const Query& query)
    {
        const jc_query raw = detail::query(query);
        jc_search* job = nullptr;
        if (const jc_status s = jc_search_begin(m_handle.get(), &raw, &job); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return SearchJob(job);
    }

    Result<ReplaceJob> beginReplaceAll(const Query& query, std::string_view replacement)
    {
        const jc_query raw = detail::query(query);
        jc_replace* job = nullptr;
        if (const jc_status s = jc_replace_begin(m_handle.get(), &raw, detail::in(replacement), &job); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return ReplaceJob(job);
    }

    // Applies the replacements as one undo step; ErrorKind::Stale when the text changed meanwhile.
    Result<Replaced> finishReplaceAll(ReplaceJob& job)
    {
        jc_edit_list* list = nullptr;
        std::size_t count = 0;
        if (const jc_status s = jc_replace_finish(m_handle.get(), job.m_handle.get(), &list, &count); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return Replaced{detail::takeEdits(list), count};
    }

    // Reads the file again, decoded as `encoding` or, with none, as detected.
    Result<ReloadJob> beginReload(std::optional<Encoding> encoding = {})
    {
        jc_reload* job = nullptr;
        const std::int32_t code = encoding ? static_cast<std::int32_t>(*encoding) : JC_ENCODING_KEEP;
        if (const jc_status s = jc_reload_begin(m_handle.get(), code, &job); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return ReloadJob(job);
    }

    // Applies the file's text as one undo step and marks it saved; ErrorKind::Stale when the text
    // changed meanwhile.
    Result<std::vector<Edit>> finishReload(ReloadJob& job)
    {
        jc_edit_list* list = nullptr;
        if (const jc_status s = jc_reload_finish(m_handle.get(), job.m_handle.get(), &list); s != JC_OK)
            return std::unexpected(detail::lastError(s));
        return detail::takeEdits(list);
    }

private:
    explicit Document(jc_document* handle) noexcept : m_handle(handle) {}
    std::unique_ptr<jc_document, detail::DocumentDeleter> m_handle;
};

} // namespace jupiter::core
