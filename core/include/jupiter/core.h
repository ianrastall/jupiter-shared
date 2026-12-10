#ifndef JUPITER_CORE_H
#define JUPITER_CORE_H

/* The Jupiter editors' internal interface to the Rust document core (core/bridge), called in
   process by the view models through core.hpp. Not exported and not versioned: it changes with
   the code. An app's core_c is the versioned ABI for other programs.

   - Strings are jc_str: UTF-8 pointer and byte length, not NUL-terminated. Inputs must be UTF-8.
   - Positions are UTF-8 byte offsets, Scintilla's unit. A position inside a character fails.
   - Document text is copied into a buffer the caller owns. An edit list is one allocation that
     owns its edits and their text, freed by jc_edit_list_free.
   - Every function catches panics and returns a status. On failure jc_last_error describes it
     until the next failure on the same thread.
   - A document is used by one thread at a time. Save, search, replace and reload jobs run on any
     thread: begin and finish on the document's thread, run anywhere. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define JC_NOEXCEPT noexcept
extern "C" {
#else
#define JC_NOEXCEPT
#endif

typedef int32_t jc_status;
enum {
    JC_OK = 0,
    JC_INVALID_ARGUMENT = 1,
    JC_IO = 2,
    JC_ENCODING = 3,
    JC_POSITION = 4,
    JC_STALE = 5,
    JC_INTERNAL = 6
};

enum {
    JC_ENCODING_KEEP = -1, /* jc_save_begin: the document's own; jc_reload_begin: detect */
    JC_ENCODING_UTF8 = 0,
    JC_ENCODING_UTF8_BOM = 1,
    JC_ENCODING_UTF16_LE = 2,
    JC_ENCODING_UTF16_BE = 3,
    JC_ENCODING_WINDOWS_1252 = 4
};

enum { JC_DISK_UNCHANGED = 0, JC_DISK_CHANGED = 1, JC_DISK_MISSING = 2 };

enum { JC_LINE_ENDING_CRLF = 0, JC_LINE_ENDING_LF = 1, JC_LINE_ENDING_CR = 2 };

typedef struct jc_str {
    const char* data;
    size_t size;
} jc_str;

/* One replacement: remove `removed` bytes at `start`, then insert `inserted` there. */
typedef struct jc_edit {
    size_t start;
    size_t removed;
    jc_str inserted;
} jc_edit;

/* Edits for the editor control to apply in order. Opaque beyond these two fields. */
typedef struct jc_edit_list {
    const jc_edit* edits;
    size_t count;
} jc_edit_list;

typedef struct jc_line_endings {
    uint64_t crlf;
    uint64_t lf;
    uint64_t cr;
} jc_line_endings;

typedef struct jc_document_state {
    uint64_t revision; /* increases with every change, undo and redo included */
    uint64_t length;   /* UTF-8 bytes */
    int32_t encoding;
    uint8_t dirty;
    uint8_t can_undo;
    uint8_t can_redo;
    uint8_t lossy; /* decoding replaced invalid bytes */
} jc_document_state;

/* A search or replace query. A plain pattern matches literally; a regular expression uses the
   Rust regex crate's syntax. */
typedef struct jc_query {
    jc_str pattern;
    uint8_t regex;
    uint8_t match_case;
    uint8_t whole_word;
} jc_query;

/* A byte range of the text. */
typedef struct jc_range {
    size_t start;
    size_t end;
} jc_range;

typedef struct jc_document jc_document;
typedef struct jc_save jc_save;
typedef struct jc_search jc_search;
typedef struct jc_replace jc_replace;
typedef struct jc_reload jc_reload;

jc_str jc_last_error(void) JC_NOEXCEPT;

/* The core's version: the CMake project version. */
jc_str jc_version(void) JC_NOEXCEPT;

jc_status jc_document_create(jc_str text, jc_document** out) JC_NOEXCEPT;
jc_status jc_document_open(jc_str path, jc_document** out) JC_NOEXCEPT;
void jc_document_destroy(jc_document* document) JC_NOEXCEPT;

jc_status jc_document_get_state(jc_document* document, jc_document_state* out) JC_NOEXCEPT;
/* The document's file, empty for a new one. Valid until the next save finishes. */
jc_str jc_document_path(jc_document* document) JC_NOEXCEPT;
jc_status jc_document_line_endings(jc_document* document, jc_line_endings* out) JC_NOEXCEPT;
/* Copies the text; capacity must be at least the state's length. */
jc_status jc_document_text(jc_document* document, char* buffer, size_t capacity, size_t* written) JC_NOEXCEPT;

/* The edits of one user action, which the control has already applied. */
jc_status jc_document_apply_user(jc_document* document, const jc_edit* edits, size_t count) JC_NOEXCEPT;
/* Edits the core originates, as one undo step; out receives them for the control. */
jc_status jc_document_apply_external(jc_document* document, const jc_edit* edits, size_t count,
                                     jc_edit_list** out) JC_NOEXCEPT;
jc_status jc_document_undo(jc_document* document, jc_edit_list** out) JC_NOEXCEPT;
jc_status jc_document_redo(jc_document* document, jc_edit_list** out) JC_NOEXCEPT;
/* Ends the current typing step, so the next keystroke starts a new undo step. */
void jc_document_break_typing(jc_document* document) JC_NOEXCEPT;
void jc_edit_list_free(jc_edit_list* list) JC_NOEXCEPT;

/* Saving in three steps, so the writing can leave the GUI thread: begin copies the text (cheaply)
   on the document's thread, run encodes and writes on any thread, finish records the outcome on
   the document's thread. An empty path keeps the document's file. */
jc_status jc_save_begin(jc_document* document, jc_str path, int32_t encoding, jc_save** out) JC_NOEXCEPT;
jc_status jc_save_run(jc_save* save) JC_NOEXCEPT;
jc_status jc_save_finish(jc_document* document, jc_save* save) JC_NOEXCEPT;
void jc_save_destroy(jc_save* save) JC_NOEXCEPT;

/* Whether another program changed or removed the file: a JC_DISK_* value. */
jc_status jc_document_disk_state(jc_document* document, int32_t* out) JC_NOEXCEPT;
/* Keeps the current text after the file changed on disk, so that change is reported once. */
void jc_document_acknowledge_disk(jc_document* document) JC_NOEXCEPT;
/* Changes every line break to a JC_LINE_ENDING_* kind as one undo step. */
jc_status jc_document_convert_line_endings(jc_document* document, int32_t kind, jc_edit_list** out) JC_NOEXCEPT;
/* Replaces the match at start..end, which must still be a whole match of the query. With a regular
   expression, $1 and ${name} in the replacement expand groups. */
jc_status jc_document_replace_match(jc_document* document, const jc_query* query, jc_str replacement, size_t start,
                                    size_t end, jc_edit_list** out) JC_NOEXCEPT;

/* Every match in a copy of the text, at most 100,000. Begin fails at once with
   JC_INVALID_ARGUMENT, and says why, when the pattern is empty or invalid. The matches stay valid
   until the search is destroyed. */
jc_status jc_search_begin(jc_document* document, const jc_query* query, jc_search** out) JC_NOEXCEPT;
jc_status jc_search_run(jc_search* search) JC_NOEXCEPT;
jc_status jc_search_results(jc_search* search, const jc_range** matches, size_t* count, uint8_t* truncated,
                            uint64_t* revision) JC_NOEXCEPT;
void jc_search_destroy(jc_search* search) JC_NOEXCEPT;

/* Replace all, computed on a copy and applied as one undo step; finish returns JC_STALE when the
   document changed meanwhile. */
jc_status jc_replace_begin(jc_document* document, const jc_query* query, jc_str replacement,
                           jc_replace** out) JC_NOEXCEPT;
jc_status jc_replace_run(jc_replace* replace) JC_NOEXCEPT;
jc_status jc_replace_finish(jc_document* document, jc_replace* replace, jc_edit_list** out,
                            size_t* replaced) JC_NOEXCEPT;
void jc_replace_destroy(jc_replace* replace) JC_NOEXCEPT;

/* Reads the file again. Finish applies its text as one undo step and marks it saved; JC_STALE when
   the document changed meanwhile, JC_IO when the file could not be read. */
jc_status jc_reload_begin(jc_document* document, int32_t encoding, jc_reload** out) JC_NOEXCEPT;
jc_status jc_reload_run(jc_reload* reload) JC_NOEXCEPT;
jc_status jc_reload_finish(jc_document* document, jc_reload* reload, jc_edit_list** out) JC_NOEXCEPT;
void jc_reload_destroy(jc_reload* reload) JC_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif
