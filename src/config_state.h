// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_CONFIG_STATE_H
#define FDTP_CONFIG_STATE_H
/* Shared between config.c (files) and config_edit.c (the customizer). */
#include "config.h"
#include "commands.h"
#include "novel_format.h"
/* EDITOR ... FILETYPE, NOVEL_WORD_RUBY, then NOVEL_FORMAT_<NAME> (novel_format.h),
 * then LOCALSEND_OFFICIAL, BOOK_FONT, BOOK_DRAFTS, BOOK_SIZE, BOOK_EPISODE_MARK, TTS_VOICE, TTS_SPEED, TTS_OUTPUT, LOCALSEND_ALIAS, LANGUAGE, SCREENSIZE (WIDE_NOTES.md), AWAKE_MINUTES (revision 1 item 28),
 * SPLIT_SIZE (item 37) and UNDO_LEVELS (item 38). LANGUAGE precedes the
 * screen/awake/split/undo group to preserve its END-relative navigation. */
#define CONFIG_BASE_VARIABLES 9
/* LOCALSEND_OFFICIAL (docs/FDTP_MACOS.md): ask / fdtm / official, before
 * LOCALSEND_ALIAS so that the others keep their places in the customizer,
 * from the top and from END alike. */
#define CONFIG_OFFICIAL (CONFIG_BASE_VARIABLES + NOVEL_FORMAT_COUNT)
/* The book mode (docs/FDTP_装丁本_設計.md 4, 3): BOOK_FONT (the font file),
 * BOOK_DRAFTS (0/1, Kakuyomu's draft episodes), BOOK_SIZE (the default font
 * size). After LOCALSEND_OFFICIAL, for the same reason. */
#define CONFIG_BOOK_FONT (CONFIG_OFFICIAL + 1)
#define CONFIG_BOOK_DRAFTS (CONFIG_BOOK_FONT + 1)
#define CONFIG_BOOK_SIZE (CONFIG_BOOK_DRAFTS + 1)
/* BOOK_EPISODE_MARK: a Kakuyomu zip to the publisher's Word, the line between
 * episodes (the default ◇; TITLE keeps the episode titles; empty: a blank line). */
#define CONFIG_BOOK_EPISODE_MARK (CONFIG_BOOK_SIZE + 1)
/* Reading aloud (docs/FDTP_TTS.md 6): TTS_VOICE (MEI / TAKUMI), TTS_SPEED
 * (0.5 .. 2.0), TTS_OUTPUT (AUTO / USB / BLUETOOTH). Before LOCALSEND_ALIAS,
 * so that the rows from LOCALSEND_ALIAS to the end keep their places from
 * END, and those before them from the top. */
#define CONFIG_TTS_VOICE (CONFIG_BOOK_EPISODE_MARK + 1)
#define CONFIG_TTS_SPEED (CONFIG_TTS_VOICE + 1)
#define CONFIG_TTS_OUTPUT (CONFIG_TTS_SPEED + 1)
#define CONFIG_LOCALSEND (CONFIG_TTS_OUTPUT + 1)
#define CONFIG_LANGUAGE (CONFIG_LOCALSEND + 1)
#define CONFIG_SCREENSIZE (CONFIG_LANGUAGE + 1)
#define CONFIG_AWAKE (CONFIG_SCREENSIZE + 1)
#define CONFIG_SPLIT (CONFIG_AWAKE + 1)
#define CONFIG_UNDO (CONFIG_SPLIT + 1)
#define CONFIG_VARIABLES (CONFIG_UNDO + 1)
/* AWAKE_MINUTES: 0 .. this. */
#define CONFIG_AWAKE_MAX 1440
/* BOOK_SIZE: these, in steps of 2 (book_layout.h). */
#define CONFIG_BOOK_SIZE_MIN 16
#define CONFIG_BOOK_SIZE_MAX 24
/* UNDO_LEVELS: 1 .. this. */
#define CONFIG_UNDO_MAX 1000
extern const char *const config_variable_names[CONFIG_VARIABLES];
/* One-line explanation of a variable for the customizer, NULL if none. */
const char *config_variable_help(const char *name);
/* Current value as text ("" when not set). */
void config_variable_text(App *app, const char *name, char *out, size_t size);
/* Changes the user file's setting. value NULL or "" removes the user lines
 * (back to the system file / default). Re-applies everything.
 * Returns 0, or -1 for an unknown name or an invalid value. */
int config_set_variable(App *app, const char *name, const char *value);
/* rhs is the rest of a bind line; NULL or "" removes the user lines for key. */
int config_set_binding(App *app, const Key *key, const char *rhs);
/* line is "KEY rhs". */
int config_add_binding(App *app, const char *line);
/* The rest of a bind line for the table's entry (ID [ID2] [:comment] or
 * "command" [:comment]). */
void config_binding_text(const CommandTable *table, const CommandBinding *binding, char *out, size_t size);
/* Launchers from all the files, later ones overriding the same extension. */
size_t config_launch_count(App *app);
/* ext without its dot; target written as in a launch line. 0, or -1. */
int config_launch_get(App *app, size_t index, const char **ext, char *target, size_t size);
/* target as written in a launch line; NULL or "" removes the user lines. */
int config_set_launch(App *app, const char *ext, const char *target);
/* line is "EXT target". */
int config_add_launch(App *app, const char *line);
/* The user file for messages: $HOME shortened to ~. "" if there is none. */
const char *config_user_label(App *app);
/* Writes the user file (old one kept as FILE.bak). 0, or -1 after a notice. */
int config_write(App *app);
/* Nonzero when the customizer changed something since the last write. */
int config_dirty(App *app);
#endif
