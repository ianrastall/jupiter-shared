/* Compiles core.h as C: the header must stay usable by a C compiler. */
#include <jupiter/core.h>

size_t jupiter_core_header_check(void)
{
    jc_document_state state = {0};
    jc_edit edit = {0, 0, {0, 0}};
    return sizeof state + sizeof edit + (size_t)JC_ENCODING_WINDOWS_1252;
}
