#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct WorkletsRustDecodedText WorkletsRustDecodedText;
/* Stateless decoders, no BOM stripping. 1=UTF8, 2=UTF16LE, 3=UTF16BE,
 * 4=Windows1252. Input is borrowed for the call; output is independently owned.
 * NULL input allowed iff length zero. Invalid input/encoding returns NULL.
 * All decoder output is valid UTF8; embedded NUL is preserved. */
WorkletsRustDecodedText *worklets_rust_text_decode(const uint8_t *data, size_t len, uint32_t encoding);
/* Trim exactly ASCII TAB/LF/FF/CR/SPACE. The foreign byte-lowercase callback
 * preserves C++'s current C-locale tolower behavior, including non-ASCII bytes.
 * NULL callback selects ASCII lowercase. Callback must not throw/unwind. */
WorkletsRustDecodedText *worklets_rust_text_normalize(const uint8_t *data, size_t len, uint8_t (*lower)(uint8_t));
/* Predicates do not normalize input, just like the C++ entrypoints. */
int32_t worklets_rust_text_is_utf8_label(const uint8_t *data, size_t len);
int32_t worklets_rust_text_is_windows1252_label(const uint8_t *data, size_t len);
/* Borrow data until release. NULL handles yield NULL/0. Release(NULL) no-op. */
const uint8_t *worklets_rust_text_data(const WorkletsRustDecodedText *text);
size_t worklets_rust_text_len(const WorkletsRustDecodedText *text);
void worklets_rust_text_release(WorkletsRustDecodedText *text);
#ifdef __cplusplus
}
#endif
