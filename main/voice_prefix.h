/*
 * Pure C wake-prefix gate for server STT text.
 *
 * The device has no local wake-word engine; the recognized user text is
 * checked here before any assistant text, TTS state or downlink audio is
 * forwarded to the application.  Leading whitespace and common Chinese /
 * English punctuation are ignored, but an alias only matches at the start of
 * the utterance.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Return true when text starts with one of the default aliases after leading
 * whitespace/punctuation is skipped.  NULL, empty, punctuation-only and
 * out-of-position aliases return false.
 */
bool voice_prefix_match(const char *text);

/*
 * Same matching rules with a caller-supplied alias list.  This keeps the
 * default list configurable for future tuning and host tests.  NULL or empty
 * aliases are ignored.
 */
bool voice_prefix_match_with_aliases(const char *text,
                                     const char *const *aliases,
                                     size_t alias_count);

#ifdef __cplusplus
}
#endif
