# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
# The book mode's layout (docs/FDTP_装丁本_設計.md 5): pages, lines, kinsoku,
# ruby, headings, pictures (src/book_layout.c). Uses book_font and book_art
# (mk/book.mk) and book_src/book_md (mk/book_src.mk).
MODULES += book_layout
# Test entrance (tests/book_layout_harness.c, which includes the source to
# reach the line breaker), built by tests/check_book_layout.py.
.SECONDEXPANSION:
$(BUILD)/book-layout-harness: $$(COMMON_OBJS) $(APP_DIR)/tests/book_layout_harness.c $(APP_DIR)/src/book_layout.c
	$(CC) $(CFLAGS_ALL) $(INCLUDES) $(SYSROOT_CFLAGS) $(MODULE_CFLAGS) -o $@ $(APP_DIR)/tests/book_layout_harness.c $(filter-out $(BUILD)/book_layout.o,$(COMMON_OBJS)) $(SYSROOT_LIBS) $(MODULE_LIBS) $(LDFLAGS)
book-layout-harness: $(BUILD)/book-layout-harness
.PHONY: book-layout-harness
