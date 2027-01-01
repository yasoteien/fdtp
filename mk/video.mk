# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2027 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
# fdtp-video: plays H.264 and H.265 files on the Pomera DM250's own screen
# (docs/hwaccel/FDTP.md 6; src/video). A program of its own, in C++, started
# by FDTP for .mp4 .mov .m4v. Linux only, and only with a C++ compiler and
# libdrm; without it FDTP is built as before and says so for those files.
ifneq ($(UNAME),Darwin)
CXX_OK := $(shell command -v $(firstword $(if $(CROSS),$(CROSS)g++,$(or $(CXX),c++))) >/dev/null 2>&1 && echo yes)
ifneq ($(CROSS),)
VIDEO_CXX := $(CROSS)g++
else
VIDEO_CXX := $(CXX)
endif
ifeq ($(CXX_OK),yes)
VIDEO_EXE := $(BUILD)/fdtp-video
VIDEO_CPP := player source turn mp4_demux vpu_decoder vpu_device vpu_buffers h264_codec h264_dpb h264_parse h265_codec h265_controls h265_dpb h265_parse
VIDEO_OBJS := $(addprefix $(BUILD)/video/,$(addsuffix .o,$(VIDEO_CPP)))
# The band's text and the display: FDTP's own objects.
VIDEO_C := $(addprefix $(BUILD)/,vop.o canvas.o cells.o novel_glyph.o font24.o font12.o i18n.o platform/rmp_input.o)
all: $(VIDEO_EXE)
$(BUILD)/video/%.o: $(APP_DIR)/src/video/%.cpp
	@mkdir -p $(@D) $(BUILD)/tmp
	$(VIDEO_CXX) -O2 -std=c++17 -D_FILE_OFFSET_BITS=64 -Wall -Wextra -Wno-psabi -MMD -MP $(CFLAGS) $(CXXFLAGS) -I$(APP_DIR)/src $(PLATFORM_CFLAGS) -pthread -c $< -o $@
$(VIDEO_EXE): $(VIDEO_OBJS) $(VIDEO_C)
	$(VIDEO_CXX) -o $@ $^ $(shell $(PKG_CONFIG) --libs libdrm 2>/dev/null || echo -ldrm) $(SYSROOT_LIBS) -lm -pthread $(LDFLAGS)
-include $(VIDEO_OBJS:.o=.d)
else
$(warning no C++ compiler: skipping fdtp-video)
endif
endif
# Test entrance (tests/video_harness.cpp), built by tests/check_video.py.
ifeq ($(CXX_OK),yes)
VIDEO_HARNESS_OBJS := $(filter-out %/player.o %/vpu_device.o,$(VIDEO_OBJS))
$(BUILD)/video-harness: $(VIDEO_HARNESS_OBJS) $(APP_DIR)/tests/video_harness.cpp
	$(VIDEO_CXX) -O2 -std=c++17 -D_FILE_OFFSET_BITS=64 -Wall -Wextra $(CFLAGS) $(CXXFLAGS) -I$(APP_DIR)/src -o $@ $(APP_DIR)/tests/video_harness.cpp $(VIDEO_HARNESS_OBJS) -pthread $(LDFLAGS)
endif
