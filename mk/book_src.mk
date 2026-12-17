# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
# The book mode's reader (docs/FDTP_装丁本_設計.md 3): Markdown, Kakuyomu's
# export zip and the Pomera's diary into the blocks of src/book_model.h.
# zipfile (mk/sheet.mk), novel_doc (mk/novel.mk) and jis (COMMON) are
# registered elsewhere; zlib comes with mk/sheet.mk. tests/check_book_src.py
# links its harness with these objects only.
MODULES += book_src book_md
