# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
# Reading aloud (docs/FDTP_TTS.md): src/tts.c, used by the novel editor, the
# book mode and the text viewer. No library: open_jtalk and the player are
# outside programs. Uses novel_ruby (mk/novel.mk) for the ruby notation.
MODULES += tts
# Test entrance (tests/tts_harness.c), built by tests/check_tts.py.
.SECONDEXPANSION:
$(BUILD)/tts-harness: $(BUILD)/tts.o $(BUILD)/novel_ruby.o $(BUILD)/i18n.o $(APP_DIR)/tests/tts_harness.c
	$(CC) $(CFLAGS_ALL) $(INCLUDES) -o $@ $(APP_DIR)/tests/tts_harness.c $(BUILD)/tts.o $(BUILD)/novel_ruby.o $(BUILD)/i18n.o $(LDFLAGS)
tts-harness: $(BUILD)/tts-harness
# The output that fails (tests/tts_out_harness.c), built by tests/check_tts_out.py.
$(BUILD)/tts-out-harness: $(BUILD)/tts.o $(BUILD)/novel_ruby.o $(BUILD)/i18n.o $(APP_DIR)/tests/tts_out_harness.c
	$(CC) $(CFLAGS_ALL) $(INCLUDES) -o $@ $(APP_DIR)/tests/tts_out_harness.c $(BUILD)/tts.o $(BUILD)/novel_ruby.o $(BUILD)/i18n.o $(LDFLAGS)
tts-out-harness: $(BUILD)/tts-out-harness
.PHONY: tts-harness tts-out-harness
