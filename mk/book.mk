# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
# Book mode (docs/FDTP_装丁本_設計.md): the pictures (book_art) and the
# outline font (book_font: FreeType draws, HarfBuzz shapes). Module .mk
# convention: source names (src/NAME.c) go to MODULES, flags to
# MODULE_CFLAGS / MODULE_LIBS. The pictures themselves (book/art/*.rgba)
# are made on the Mac by tools/gen_book_art.py.
MODULES += book_art book_font
ifeq ($(UNAME),Darwin)
# No pkg-config on the Mac: Homebrew's freetype and harfbuzz directly.
MODULE_CFLAGS += -I/opt/homebrew/opt/freetype/include/freetype2 -I/opt/homebrew/opt/harfbuzz/include/harfbuzz
MODULE_LIBS += -L/opt/homebrew/opt/freetype/lib -L/opt/homebrew/opt/harfbuzz/lib -lharfbuzz -lfreetype
else ifneq ($(CROSS),)
# The cross sysroot (tools/make_sysroot.sh) has no .pc for what
# freetype2.pc and harfbuzz.pc require (libbrotlidec, graphite2, glib-2.0),
# so pkg-config fails there: name the headers and libraries directly.
MODULE_CFLAGS += -I$(SYSROOT)/usr/include/freetype2 -I$(SYSROOT)/usr/include/harfbuzz
MODULE_LIBS += -lharfbuzz -lfreetype -lm
else
MODULE_CFLAGS += $(shell $(PKG_CONFIG) --cflags freetype2 harfbuzz)
MODULE_LIBS += $(shell $(PKG_CONFIG) --libs freetype2 harfbuzz) -lm
endif
# Test entrance (tests/book_font_harness.c), built by tests/check_book_font.py.
.SECONDEXPANSION:
$(BUILD)/book-font-harness: $$(COMMON_OBJS) $(APP_DIR)/tests/book_font_harness.c
	$(CC) $(CFLAGS_ALL) $(INCLUDES) $(SYSROOT_CFLAGS) $(MODULE_CFLAGS) -o $@ $(APP_DIR)/tests/book_font_harness.c $(COMMON_OBJS) $(SYSROOT_LIBS) $(MODULE_LIBS) $(LDFLAGS)
book-font-harness: $(BUILD)/book-font-harness
.PHONY: book-font-harness
