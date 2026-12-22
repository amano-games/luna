#pragma once

#include "base/mem.h"
#include "base/str.h"
#include "engine/gfx/gfx-defs.h"

struct sys_screenshot_opts {
	i32 scale;
	str8 save_path;
	struct gfx_col_palette colors;
};

enum sys_recording_format {
	SYS_RECORDING_FORMAT_NONE,

	SYS_RECORDING_FORMAT_MP4,
	SYS_RECORDING_FORMAT_GIF,

	SYS_RECORDING_FORMAT_NUM_COUNT,
};

enum sys_recording_compression {
	SYS_RECORDING_COMPRESSION_NONE,

	SYS_RECORDING_COMPRESSION_LOSSY,
	SYS_RECORDING_COMPRESSION_LOSSLESS,

	SYS_RECORDING_COMPRESSION_NUM_COUNT,
};

struct sys_recording_opts {
	enum sys_recording_format format;
	enum sys_recording_compression compression;
	i32 scale;
	str8 save_path;
	i32 seconds_count;
	struct gfx_col_palette colors;
	b32 audio;
};

enum sys_video_scaling {
	SYS_VIDEO_SCALING_NONE,

	SYS_VIDEO_SCALING_INTEGER,
	SYS_VIDEO_SCALING_FIT,
	SYS_VIDEO_SCALING_OVERSCALE,

	SYS_VIDEO_SCALING_NUM_COUNT,
};

enum sys_video_filter {
	SYS_VIDEO_FILTER_NONE,

	SYS_VIDEO_FILTER_NEAREST,
	SYS_VIDEO_FILTER_BILINEAR,
	SYS_VIDEO_FILTER_SHARP,

	SYS_VIDEO_FILTER_NUM_COUNT,
};

enum sys_video_display {
	SYS_VIDEO_DISPLAY_NONE,

	SYS_VIDEO_DISPLAY_WINDOWED,
	SYS_VIDEO_DISPLAY_FULLSCREEN,

	SYS_VIDEO_DISPLAY_NUM_COUNT,
};

struct sys_video_opts {
	v2_i32 resolution;
	enum sys_video_scaling scaling;
	enum sys_video_filter filter;
	enum sys_video_display display;
	b32 mouse_capture;
};

enum sys_fps_position {
	SYS_FPS_POSITION_NONE,

	SYS_FPS_POSITION_TOP_LEFT,
	SYS_FPS_POSITION_TOP_RIGHT,
	SYS_FPS_POSITION_BOTTOM_LEFT,
	SYS_FPS_POSITION_BOTTOM_RIGHT,

	SYS_FPS_POSITION_NUM_COUNT,
};

struct sys_fps_opts {
	b32 enabled;
	enum sys_fps_position position;
};

static const str8 SYS_FPS_POSITION_LABELS[SYS_FPS_POSITION_NUM_COUNT] = {
	[SYS_FPS_POSITION_NONE]         = str8_lit_comp("none"),
	[SYS_FPS_POSITION_TOP_LEFT]     = str8_lit_comp("top-left"),
	[SYS_FPS_POSITION_TOP_RIGHT]    = str8_lit_comp("top-right"),
	[SYS_FPS_POSITION_BOTTOM_LEFT]  = str8_lit_comp("bottom-left"),
	[SYS_FPS_POSITION_BOTTOM_RIGHT] = str8_lit_comp("bottom-right"),
};

static const str8 SYS_VIDEO_SCALING_LABELS[SYS_VIDEO_SCALING_NUM_COUNT] = {
	[SYS_VIDEO_SCALING_NONE]      = str8_lit_comp("none"),
	[SYS_VIDEO_SCALING_INTEGER]   = str8_lit_comp("integer"),
	[SYS_VIDEO_SCALING_FIT]       = str8_lit_comp("fit"),
	[SYS_VIDEO_SCALING_OVERSCALE] = str8_lit_comp("overscale"),
};

static const str8 SYS_VIDEO_FILTER_LABELS[SYS_VIDEO_FILTER_NUM_COUNT] = {
	[SYS_VIDEO_FILTER_NONE]     = str8_lit_comp("none"),
	[SYS_VIDEO_FILTER_NEAREST]  = str8_lit_comp("nearest"),
	[SYS_VIDEO_FILTER_BILINEAR] = str8_lit_comp("bilinear"),
	[SYS_VIDEO_FILTER_SHARP]    = str8_lit_comp("sharp"),
};

static const str8 SYS_VIDEO_DISPLAY_LABELS[SYS_VIDEO_DISPLAY_NUM_COUNT] = {
	[SYS_VIDEO_DISPLAY_NONE]       = str8_lit_comp("none"),
	[SYS_VIDEO_DISPLAY_WINDOWED]   = str8_lit_comp("windowed"),
	[SYS_VIDEO_DISPLAY_FULLSCREEN] = str8_lit_comp("fullscreen"),
};

static const str8 SYS_RECORDING_FORMAT_LABELS[SYS_RECORDING_FORMAT_NUM_COUNT] = {
	[SYS_RECORDING_FORMAT_NONE] = str8_lit_comp("none"),
	[SYS_RECORDING_FORMAT_MP4]  = str8_lit_comp("mp4"),
	[SYS_RECORDING_FORMAT_GIF]  = str8_lit_comp("gif"),
};

static const str8 SYS_RECORDING_COMPRESSION_LABELS[SYS_RECORDING_COMPRESSION_NUM_COUNT] = {
	[SYS_RECORDING_COMPRESSION_NONE]     = str8_lit_comp("none"),
	[SYS_RECORDING_COMPRESSION_LOSSY]    = str8_lit_comp("lossy"),
	[SYS_RECORDING_COMPRESSION_LOSSLESS] = str8_lit_comp("lossless"),
};

#define SYS_OPTS_DEFAULT_FILENAME "settings-luna.json"
#define SYS_AUDIO_VOLUME_DEFAULT  0.31622777f

struct sys_audio_opts {
	f32 volume;
};

struct sys_opts {
	struct sys_audio_opts audio;
	struct sys_video_opts video;
	struct gfx_col_palette colors;
	struct gfx_col_palette colors_dbg;
	struct sys_screenshot_opts screentshot;
	struct sys_recording_opts recording;
	struct sys_fps_opts fps;
};

b32 sys_opts_write(struct alloc scratch, const struct sys_opts *opts, str8 path, str8 org, str8 name);
struct sys_recording_opts sys_recording_opts_default(void);
struct sys_screenshot_opts sys_screenshot_opts_default(void);
struct sys_video_opts sys_video_opts_default(void);
struct sys_fps_opts sys_fps_opts_default(void);
struct sys_opts sys_opts_load(struct alloc alloc, struct alloc scratch, str8 path, str8 org, str8 name);
