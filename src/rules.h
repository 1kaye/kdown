#ifndef KDOWN_RULES_H
#define KDOWN_RULES_H

#include "kdown.h"
#include <stdbool.h>
#include <stddef.h>

/* Populate default privacy settings and default category directories. */
void rules_default_settings(kdown_settings_t *settings, const char *home);

/* Normalize an extension string: trim spaces, strip leading dots, lowercase.
 * Rejects empty strings, slashes, ".." or invalid chars. */
bool rules_normalize_ext(const char *in, char *out, size_t cap);

/* Sanitize a suggested filename to prevent path traversal and control chars.
 * Always produces a safe non-empty filename (fallback "download.bin"). */
void rules_sanitize_filename(const char *in, char *out, size_t cap);

/* Extract and sanitize a filename from an HTTP(S) URL path. */
void rules_filename_from_url(const char *url, char *out, size_t cap);

/* Split a filename into editable stem and locked extension suffix (including leading '.',
 * e.g. "report.pdf" -> "report" + ".pdf", "src.tar.gz" -> "src" + ".tar.gz"). */
void rules_split_filename_ext(const kdown_settings_t *settings, const char *filename,
                              char *out_stem, size_t stem_cap,
                              char *out_ext, size_t ext_cap);

/* Match a filename against built-in category extension tables (longest suffix wins).
 * Returns CAT_DEFAULT if no category matches. */
kdown_cat_t rules_match_builtin_cat(const char *filename);

/* Return true if filename/url refers to a direct image file (including ?format=gif etc.).
 * Writes normalized lowercase extension without dot into out_ext if non-NULL. */
bool rules_is_image_ref(const char *filename, const char *url,
                        char *out_ext, size_t out_ext_cap);

/* Return true if URL is a GIF or GIF-like pseudo-video (.gif, .gifv, ?format=gif,
 * Tenor, Giphy, Gfycat, or twimg.com/tweet_video/). */
bool rules_is_gif_url(const char *url);

/* Auto-detect DL_KIND_FILE vs DL_KIND_MEDIA from hint ("file"|"media"|"auto"),
 * filename, URL, and user custom rules. */
kdown_dl_kind_t rules_detect_kind(const kdown_settings_t *settings,
                                  const char *url, const char *filename,
                                  const char *kind_hint);

/* Resolve destination directory and human-readable rule label for a download.
 * Precedence for DL_KIND_FILE:
 *   1. Longest suffix match in settings->ext_rules[] (case-insensitive)
 *   2. Longest suffix match in built-in category tables -> settings->cat_dirs[cat]
 *   3. Fallback settings->cat_dirs[CAT_DEFAULT]
 * For DL_KIND_MEDIA:
 *   image/GIF refs -> matching custom ext rule or CAT_IMAGES (~/Pictures),
 *   QUAL_AUDIO -> CAT_AUDIO (~/Music), otherwise -> CAT_VIDEO (~/Videos). */
void rules_resolve_dir(const kdown_settings_t *settings,
                       kdown_dl_kind_t kind, kdown_quality_t quality,
                       const char *filename, const char *url,
                       char *out_dir, size_t out_dir_cap,
                       char *out_label, size_t out_label_cap);

/* Add or update a custom extension rule (case-insensitive normalized ext). */
bool rules_set_ext_rule(kdown_settings_t *settings, const char *ext, const char *dir);

/* Remove a custom extension rule at index idx. */
bool rules_remove_ext_rule(kdown_settings_t *settings, size_t idx);

#endif /* KDOWN_RULES_H */
