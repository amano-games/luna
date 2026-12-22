#pragma once

#include "base/date-time.h"
#include "base/dbg.h"
#include "base/mem.h"
#include "base/types.h"
#include "sys/sys.h"
#include "sys/sys-opts.h"

struct recording_1b {
	ssize idx;
	ssize len;
	ssize cap;
	struct tex *frames;
};

struct recording_aud {
	ssize idx;
	ssize len;
	ssize cap;
	i32 rate;
	b32 frozen;
	i16 *samples;
};

struct sys_recording {
	struct recording_1b gfx;
	struct recording_aud aud;
};

b32
recording_1b_ini(
	struct alloc alloc,
	struct recording_1b *gfx,
	ssize count,
	v2_i32 size)
{
	b32 res     = false;
	gfx->cap    = count;
	gfx->len    = 0;
	gfx->idx    = 0;
	gfx->frames = alloc_arr(alloc, gfx->frames, gfx->cap);
	dbg_check_mem(gfx->frames, "sys-recording");
	for(ssize i = 0; i < gfx->cap; ++i) {
		gfx->frames[i] = tex_create(alloc, size.x, size.y, TEX_FMT_1B_OPAQUE);
		dbg_check_mem(gfx->frames[i].px1b, "sys-recording");
	}
	res = true;
error:;
	return res;
}

b32
recording_aud_ini(
	struct alloc alloc,
	struct recording_aud *aud,
	ssize count)
{
	b32 res      = false;
	aud->cap     = count;
	aud->len     = 0;
	aud->idx     = 0;
	aud->samples = alloc_arr_clr(alloc, aud->samples, aud->cap);
	dbg_check_mem(aud->samples, "sys-recording");
	res = true;
error:;
	return res;
}

static inline void
recording_aud_record(struct recording_aud *rec, const i16 *src, ssize n)
{
	if(!rec->samples || rec->cap <= 0 || rec->frozen) return;
	if(n > rec->cap) {
		src += n - rec->cap;
		n = rec->cap;
	}
	ssize first = MIN(n, rec->cap - rec->idx);
	mcpy(rec->samples + rec->idx, src, first * sizeof(i16));
	mcpy(rec->samples, src + first, (n - first) * sizeof(i16));
	rec->idx = (rec->idx + n) % rec->cap;
	rec->len = MIN(rec->len + n, rec->cap);
}

static inline b32
recording_aud_write_tail(struct recording_aud *rec, ssize n, FILE *file)
{
	n           = MIN(n, rec->len);
	ssize start = (rec->idx + rec->cap - n) % rec->cap;
	ssize first = MIN(n, rec->cap - start);
	b32 res     = fwrite(rec->samples + start, sizeof(i16), (size_t)first, file) == (size_t)first;
	res         = res && fwrite(rec->samples, sizeof(i16), (size_t)(n - first), file) == (size_t)(n - first);
	return res;
}

static inline void
recording_1b_record(struct recording_1b *rec, struct tex *src)
{
	struct tex *dst = rec->frames + rec->idx;
	tex_cpy(dst, src);
	rec->idx = (rec->idx + 1) % rec->cap;
	rec->len = MIN(rec->len + 1, rec->cap);
}

// https://github.com/tsoding/rendering-video-in-c-with-ffmpeg/blob/master/ffmpeg_linux.c
void
sys_recording_write(
	struct alloc scratch,
	struct recording_1b *recording,
	enum sys_recording_format format,
	enum sys_recording_compression compression,
	i32 scale,
	struct gfx_col_palette colors,
	struct recording_aud *aud,
	str8 path)
{
	if(!recording || recording->len == 0) return;
	if(format == SYS_RECORDING_FORMAT_GIF || (aud && (aud->rate <= 0 || aud->len == 0))) {
		aud = NULL;
	}

	int w = recording->frames[0].w;
	int h = recording->frames[0].h;

	FILE *pipe     = NULL;
	str8 aud_path  = {0};
	b32 has_audio  = false;

	// Construct ffmpeg command
	i32 fps                   = sys_ups_target_get();
	struct str8_list cmd_list = {0};
	str8_list_pushf(scratch, &cmd_list, "ffmpeg");
#if BUILD_DEBUG
	str8_list_pushf(scratch, &cmd_list, "-loglevel verbose");
	// str8_list_pushf(scratch, &cmd_list, "-report");
#endif
	str8_list_pushf(scratch, &cmd_list, "-y");

	str8_list_pushf(scratch, &cmd_list, "-f rawvideo");
	str8_list_pushf(scratch, &cmd_list, "-pix_fmt rgba");
	str8_list_pushf(scratch, &cmd_list, "-s %dx%d", w, h);
	str8_list_pushf(scratch, &cmd_list, "-r %d", fps);
	str8_list_pushf(scratch, &cmd_list, "-i -");

	if(aud) {
		aud_path       = str8_fmt_push(scratch, "%.*s.raw", str8_spread(path));
		FILE *aud_file = fopen((char *)aud_path.str, "wb");
		if(aud_file) {
			ssize count = recording->len * aud->rate / MAX(fps, 1);
			has_audio   = recording_aud_write_tail(aud, count, aud_file);
			fclose(aud_file);
		}
		if(has_audio) {
			str8_list_pushf(scratch, &cmd_list, "-f s16le -ar %d -ac 1", (int)aud->rate);
			str8_list_pushf(scratch, &cmd_list, "-i \"%.*s\"", str8_spread(aud_path));
			str8_list_pushf(scratch, &cmd_list, "-map 0:v -map 1:a");
		} else {
			log_warn("sys-recording", "Failed to write audio: %.*s", str8_spread(aud_path));
		}
	}

	if(format == SYS_RECORDING_FORMAT_GIF) {
		u32 col_black = colors.colors[GFX_COL_BLACK] >> 8;
		u32 col_white = colors.colors[GFX_COL_WHITE] >> 8;
		str8_list_pushf(scratch,
			&cmd_list,
			"-filter_complex \""
			"color=c=0x%06x:s=1x1:d=1,format=rgb24[c0];"
			"color=c=0x%06x:s=1x1:d=1,format=rgb24[c1];"
			"[c0][c1]hstack,palettegen=max_colors=2:reserve_transparent=0:stats_mode=full[p];"
			"[0:v]%sscale=iw*%d:ih*%d:flags=neighbor[v];"
			"[v][p]paletteuse=dither=none\"",
			col_black,
			col_white,
			fps > 50 ? "fps=50," : "",
			scale,
			scale);
		str8_list_pushf(scratch, &cmd_list, "-loop 0");
	} else if(compression == SYS_RECORDING_COMPRESSION_LOSSLESS) {
		str8_list_pushf(scratch, &cmd_list, "-s %dx%d", w * scale, h * scale);
		str8_list_pushf(scratch, &cmd_list, "-sws_flags neighbor");
		str8_list_pushf(scratch, &cmd_list, "-c:v libx264rgb");
		str8_list_pushf(scratch, &cmd_list, "-preset slow");
		str8_list_pushf(scratch, &cmd_list, "-qp 0");
		str8_list_pushf(scratch, &cmd_list, "-pix_fmt rgb24");
		if(has_audio) { str8_list_pushf(scratch, &cmd_list, "-c:a alac"); }
		str8_list_pushf(scratch, &cmd_list, "-movflags +faststart");
	} else {
		str8_list_pushf(scratch, &cmd_list, "-s %dx%d", w * scale, h * scale);
		str8_list_pushf(scratch, &cmd_list, "-sws_flags neighbor");
		str8_list_pushf(scratch, &cmd_list, "-c:v libx264");
		str8_list_pushf(scratch, &cmd_list, "-preset slow");
		str8_list_pushf(scratch, &cmd_list, "-tune animation");
		str8_list_pushf(scratch, &cmd_list, "-crf 12");
		str8_list_pushf(scratch, &cmd_list, "-pix_fmt yuv420p");
		if(has_audio) { str8_list_pushf(scratch, &cmd_list, "-c:a aac -b:a 256k"); }
		str8_list_pushf(scratch, &cmd_list, "-movflags +faststart");
	}

	str8_list_pushf(scratch, &cmd_list, "\"%s\"", path.str);

	struct str_join params = {.sep = str8_lit(" ")};
	str8 cmd               = str8_list_join(scratch, &cmd_list, &params);
	ssize dst_size         = w * h * sizeof(u32);
	u32 *dst               = alloc_arr(scratch, dst, w * h);
	log_info("sokol-sys", "ffmpeg command: %.*s", str8_spread(cmd));

	pipe = popen((char *)cmd.str, "w");
	dbg_check_warn(pipe, "sokol", "Failed to open pipe to ffmpeg cmd: %.*s", str8_spread(cmd));

	// Write frames in chronological order (handles circular buffer)
	ssize oldest = (recording->idx + recording->cap - (recording->len - 1)) % recording->cap;
	for(ssize i = 0; i < (ssize)recording->len; i++) {
		ssize f        = (oldest + i) % recording->cap;
		struct tex src = recording->frames[f];
		tex_opaque_to_rgba(src, dst, dst_size, colors);
		fwrite(dst, sizeof(u32), w * h, pipe);
	}

error:;
	if(pipe) {
		pclose(pipe);
	}
	if(aud_path.str) {
		remove((char *)aud_path.str);
	}
}
