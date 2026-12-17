# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
# The book mode's screen (docs/FDTP_装丁本_設計.md 6, 7): src/bookview.c,
# opened from the filer with C-b (OPEN_BOOK). Uses book_src/book_md
# (mk/book_src.mk), book_layout (mk/book_layout.mk), book_font and book_art
# (mk/book.mk; FreeType and HarfBuzz), statefile (mk/novel.mk).
# tests/check_book_view.py runs it through fdtp --headless.
MODULES += bookview book_export
