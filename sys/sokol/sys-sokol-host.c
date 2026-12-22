#include "engine/gfx/gfx-colors.h"
#include "sys/sokol/sys-sokol.h"
#include "sys/sys-gamepad.h"
#include "sys/sys-keyboard.h"
#include "sys/sys-menu.h"
#include "sys/sys-os.h"
#include "base/mathfunc.h"
#include "base/marena.h"
#include "base/mem.h"
#include "base/rec.h"
#include "engine/gfx/gfx-spr.h"
#include "engine/gfx/gfx-txt.h"
#include "lib/color.h"
#include "lib/fnt/fnt.h"
#include "lib/tex/tex.h"
#include "base/types.h"
#include "sys/sys-opts.h"
#include "sys/sys-pause.h"
#include "sys/sys-record.h"

#include <jsmn.h>
#include <stdio.h>
#include <math.h>
#include <tinydir.h>

#include "engine/gfx/gfx.h"
#include "engine/gfx/gfx-defs.h"
#include "base/path.h"
#include "base/str.h"
#include "base/utils.h"
#include "sys/sys-input.h"
#include "engine/dbg-drw/dbg-drw.h"
#include "sys/sys-io.h"
#include "sys/sys-img.h"
#include "sys/sys-log.h"
#include "sys/sys.h"
#include "base/prof.h"
#include "base/dbg.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#if COMPILER_TCC
#define STBI_NO_SIMD
#endif
#include "stb_image.h"

#define SOKOL_IMPL
#define SOKOL_dbg_assert(c) dbg_assert(c);

#include "sokol/sokol_gfx.h"
#include "sokol/sokol_app.h"
#include "sokol/sokol_glue.h"
#include "sokol/sokol_audio.h"
#include "shaders/sokol_shader.h"
#include "base/mem-prof.h"

#define SOKOL_TOUCH_INVALID U8_MAX
#if OS_WINDOWS
// #define SOKOL_DISABLE_AUDIO
#endif

// #define SOKOL_AUDIO_FRAMES        256
#define SOKOL_AUDIO_CHANNEL_COUNT 1
#define SOKOL_AUDIO_BUFFER_CAP    0x1000

#define SOKOL_RECORDING_AUDIO_RATE_MAX 48000

#if BUILD_DEBUG
#define SOKOL_RECORDING_ENABLED
#endif
#if OS_WINDOWS
#undef SOKOL_RECORDING_ENABLED
#endif

struct touch_point_mouse_emu {
	uintptr_t id;
	sapp_mousebutton btn;
};

enum sokol_status {
	SOKOL_STATUS_NONE,

	SOKOL_STATUS_INI,
	SOKOL_STATUS_PAUSED,
	SOKOL_STATUS_RELOAD,

	SOKOL_STATUS_NUM_COUNT,
};

struct sokol_state {
	enum sokol_status status;
	b32 restart_requested;

	struct marena scratch_marena;
	struct alloc scratch;

	struct marena marena;
	struct alloc alloc;

	struct marena frame_marena;
	struct alloc frame_alloc;

#if defined(SOKOL_RECORDING_ENABLED)
	struct marena recording_marena;
#endif

	sg_pipeline pip;
	sg_bindings bind;
	sg_pass_action pass_action;
	sg_sampler smp_nearest;
	sg_sampler smp_linear;

	f32 mouse_scroll_sensitivity;

	struct sys_pause_state pause;
	i32 menu_palette_id;
	i32 menu_volume_id;

	struct gfx_ctx frame_ctx;
	struct gfx_ctx dbg_ctx;
	u8 *frame_upload;
	u8 *dbg_upload;
#if defined(SOKOL_RECORDING_ENABLED)
	struct tex recording_frame;
#endif

	b32 crank_docked;
	f32 crank;

	f32 mouse_x;
	f32 mouse_y;
	u32 mouse_btns;
	b32 mouse_capture_applied;

	struct sys_opts opts;
	v2_i32 resolution;
	v2_i32 resolution_pending;

	struct touch_point_mouse_emu touches_mouse[SAPP_MAX_TOUCHPOINTS];
};

static struct sys_recording SYS_RECORDING_STATE;
static struct sokol_state SOKOL_STATE = {
	.opts.audio.volume = SYS_AUDIO_VOLUME_DEFAULT,
};

void sokol_init(void);
void sokol_frame(void);
void sokol_event(const sapp_event *ev);
void sokol_stream_cb(f32 *buffer, int num_frames, int num_channels);
void sokol_cleanup(void);

void sokol_pause_handle_sokol_event(const sapp_event *ev);
void sokol_pause_handle_gamepad_event(enum sys_os_gamepad_ev ev);

void sokol_pause_start(void);
void sokol_pause_end(void);
void sokol_resume(void);
static inline void sokol_menu_quit(void *args);
static void sokol_menu_ini(void);
static b32 sokol_res_cpu_ini(v2_i32 size);
static void sokol_res_gpu_ini(v2_i32 size);
static void sokol_menu_filter(void *args);
static void sokol_menu_scaling(void *args);
static void sokol_menu_display(void *args);
static void sokol_opts_save(void);

static void sokol_set_icon(void);
static inline b32 sokol_touch_add(sapp_touchpoint point, sapp_mousebutton button);
static inline b32 sokol_touch_remove(sapp_touchpoint point);
static void sokol_prof_csv_save(void);
str8 sokol_path_to_res_path(struct str8 path);
static inline s_buffer_params_t sokol_get_buffer_params(f32 win_w, f32 win_h);

// TODO: move to sys?
static void sokol_screenshot_save(struct tex tex);
static void sokol_gamepad_ev(void);

sapp_desc
sokol_main(i32 argc, char **argv)
{
	sys_os_init();
	{
		usize mem_size = MMEGABYTE(2);
		void *mem      = sys_alloc(NULL, mem_size, MEM_ALIGN_DEFAULT);
		marena_ini_track(&SOKOL_STATE.scratch_marena, mem, mem_size, "sokol-scratch");
		SOKOL_STATE.scratch = marena_allocator(&SOKOL_STATE.scratch_marena);
	}

	{
		str8 path = sys_path_to_log_path(
			SOKOL_STATE.scratch,
			str8_lit(SYS_APP_NAME ".log"),
			str8_lit(SYS_ORG_NAME),
			str8_lit(SYS_APP_NAME));
		sys_log_ini(SOKOL_STATE.scratch, path);
	}

	{
		usize mem_size = MMEGABYTE(1);
		void *mem      = sys_alloc(NULL, mem_size, MEM_ALIGN_PD_CACHE);
		if(!mem) {
			log_error("sokol", "Failed to allocate host arena");
			return (sapp_desc){0};
		}
		marena_ini_track(&SOKOL_STATE.marena, mem, mem_size, "sokol");
		SOKOL_STATE.alloc = marena_allocator(&SOKOL_STATE.marena);
	}

	struct str8 exe_path = sys_exe_path();
	str8 base_name       = str8_chop_last_slash(exe_path);
	log_info("SYS", "dirname:  %.*s", str8_spread(exe_path));
	log_info("SYS", "basename:  %.*s", str8_spread(base_name));

	{
		struct sys_opts *opts = &SOKOL_STATE.opts;
		*opts                 = sys_opts_load(SOKOL_STATE.alloc, SOKOL_STATE.scratch, str8_lit(SYS_OPTS_DEFAULT_FILENAME), str8_lit(SYS_ORG_NAME), str8_lit(SYS_APP_NAME));
	}

	if(!sokol_res_cpu_ini(SOKOL_STATE.opts.video.resolution)) { return (sapp_desc){0}; }
	v2_i32 sys_resolution = sys_resolution_get();

	sys_pause_ini(&SOKOL_STATE.pause);

	{
		str8 dir_path = sys_path_to_config_path(
			SOKOL_STATE.scratch,
			str8_lit(""),
			str8_lit(SYS_ORG_NAME),
			str8_lit(SYS_APP_NAME));
		sys_make_dir(dir_path);
	}

	sokol_menu_ini();

	SOKOL_STATE.status = SOKOL_STATUS_INI;

	sapp_desc res = {
		.width              = sys_resolution.x * 2,
		.height             = sys_resolution.y * 2,
		.init_cb            = sokol_init,
		.frame_cb           = sokol_frame,
		.cleanup_cb         = sokol_cleanup,
		.event_cb           = sokol_event,
		.logger.func        = sys_log,
		.icon.sokol_default = true,
		.window_title       = SYS_APP_NAME,
		.fullscreen         = SOKOL_STATE.opts.video.display == SYS_VIDEO_DISPLAY_FULLSCREEN,
	};
	log_info("SYS", "init");
	return res;
}

void
sokol_init(void)
{
	v2_i32 sys_resolution                = sys_resolution_get();
	SOKOL_STATE.crank_docked             = true;
	SOKOL_STATE.mouse_scroll_sensitivity = 0.03f;

	sg_setup(&(sg_desc){
		.environment = sglue_environment(),
		.logger.func = sys_log,
	});

#if !defined(SOKOL_DISABLE_AUDIO)
	saudio_setup(&(saudio_desc){
		// .buffer_frames = SOKOL_AUDIO_FRAMES,
		.logger.func = sys_log,
		.stream_cb   = sokol_stream_cb,
	});
#if defined(SOKOL_RECORDING_ENABLED)
	sys_audio_lock();
	SYS_RECORDING_STATE.aud.rate = saudio_sample_rate();
	sys_audio_unlock();
#endif
#endif

	/* a pass action to framebuffer to black */
	SOKOL_STATE.pass_action = (sg_pass_action){
		.colors[0] = {
			.load_action = SG_LOADACTION_CLEAR,
			.clear_value = {
				0.25f,
				0.5f,
				0.75f,
				1.0f,
			},
		},
	};

	SOKOL_STATE.smp_nearest      = sg_make_sampler(&(sg_sampler_desc){
		.label      = "sampler-nearest",
		.min_filter = SG_FILTER_NEAREST,
		.mag_filter = SG_FILTER_NEAREST,
	});
	SOKOL_STATE.smp_linear       = sg_make_sampler(&(sg_sampler_desc){
		.label      = "sampler-linear",
		.min_filter = SG_FILTER_LINEAR,
		.mag_filter = SG_FILTER_LINEAR,
	});
	SOKOL_STATE.bind.samplers[0] = SOKOL_STATE.opts.video.filter == SYS_VIDEO_FILTER_NEAREST
		? SOKOL_STATE.smp_nearest
		: SOKOL_STATE.smp_linear;

	sokol_res_gpu_ini(sys_resolution);

	// clang-format off
    const float vertices[] = {
        // pos          // uv
        -1.0f,  1.0f,   0.0, 1.0,
         1.0f,  1.0f,   1.0, 1.0,
         1.0f, -1.0f,   1.0, 0.0,
        -1.0f, -1.0f,   0.0, 0.0,
    };
	// We need 2 triangles for a square, this makes 6 indexes.
	const u16 indices[] = {
        0, 1, 2,
        0, 2, 3
    };
	// clang-format on

	SOKOL_STATE.bind.vertex_buffers[0] = sg_make_buffer(&(sg_buffer_desc){
		.data  = SG_RANGE(vertices),
		.label = "quad-vertices",
	});

	SOKOL_STATE.bind.index_buffer = sg_make_buffer(&(sg_buffer_desc){
		.usage = {.index_buffer = true},
		.data  = SG_RANGE(indices),
		.label = "quad-indices",
	});

	sg_shader shd = sg_make_shader(simple_shader_desc(sg_query_backend()));

	SOKOL_STATE.pip = sg_make_pipeline(&(sg_pipeline_desc){
		.label  = "pipeline",
		.shader = shd,
		// If the vertex layout doesn't have gaps, there is no need to provide strides and offsets.
		.layout = {
			.attrs = {
				[ATTR_simple_pos].format       = SG_VERTEXFORMAT_FLOAT2,
				[ATTR_simple_texcoord0].format = SG_VERTEXFORMAT_FLOAT2,
			}},
		.index_type = SG_INDEXTYPE_UINT16,
		.cull_mode  = SG_CULLMODE_NONE,
	});

	sapp_show_mouse(true);
	sapp_set_mouse_cursor(SAPP_MOUSECURSOR_ARROW);
	{
		b32 want_capture = SOKOL_STATE.opts.video.mouse_capture;
		sapp_lock_mouse(want_capture);
		SOKOL_STATE.mouse_capture_applied = want_capture;
	}
	sokol_set_icon();

#if SYS_HOT_RELOAD
	sys_internal_code_ini(SOKOL_STATE.alloc);
#endif

	sys_internal_init();
}

void
sokol_event(const sapp_event *ev)
{
	v2_i32 sys_resolution = sys_resolution_get();
	switch(ev->type) {
	case SAPP_EVENTTYPE_KEY_DOWN: {
		sys_os_keyboard_set(ev->key_code, true);
		switch(ev->key_code) {
		case SAPP_KEYCODE_ESCAPE: {
			if(SOKOL_STATE.status == SOKOL_STATUS_INI) {
				sokol_pause_start();
			} else if(SOKOL_STATE.status == SOKOL_STATUS_PAUSED) {
				sokol_pause_end();
			}
		} break;
		case SAPP_KEYCODE_F6: {
			sokol_screenshot_save(SOKOL_STATE.frame_ctx.dst);
		} break;
		case SAPP_KEYCODE_F7: {
			sokol_prof_csv_save();
		} break;
		case SAPP_KEYCODE_F8: {
#if defined(SOKOL_RECORDING_ENABLED)
			struct recording_1b *rec = &SYS_RECORDING_STATE.gfx;
			rec->idx                 = 0;
			rec->len                 = 0;
			sys_audio_lock();
			SYS_RECORDING_STATE.aud.idx = 0;
			SYS_RECORDING_STATE.aud.len = 0;
			sys_audio_unlock();
#endif
		} break;
		case SAPP_KEYCODE_F9: {
#if defined(SOKOL_RECORDING_ENABLED)
			marena_reset(&SOKOL_STATE.scratch_marena);
			struct alloc scratch = SOKOL_STATE.scratch;
			str8 path            = str8_fmt_push(
				scratch,
				"%.*s/%s-%s.%.*s",
				(int)SOKOL_STATE.opts.recording.save_path.size,
				SOKOL_STATE.opts.recording.save_path.str,
				SYS_APP_NAME,
				sys_path_timestamp(scratch).str,
				str8_spread(SYS_RECORDING_FORMAT_LABELS[SOKOL_STATE.opts.recording.format]));
			struct recording_aud *aud = SOKOL_STATE.opts.recording.audio ? &SYS_RECORDING_STATE.aud : NULL;
			sys_audio_lock();
			SYS_RECORDING_STATE.aud.frozen = true;
			sys_audio_unlock();
			sys_recording_write(
				scratch,
				&SYS_RECORDING_STATE.gfx,
				SOKOL_STATE.opts.recording.format,
				SOKOL_STATE.opts.recording.compression,
				SOKOL_STATE.opts.recording.scale,
				SOKOL_STATE.opts.recording.colors,
				aud,
				path);
			sys_audio_lock();
			SYS_RECORDING_STATE.aud.frozen = false;
			sys_audio_unlock();
#endif
		} break;
		case SAPP_KEYCODE_F12: {
			marena_reset(&SOKOL_STATE.scratch_marena);
			struct alloc scratch = SOKOL_STATE.scratch;
			i32 w                = sys_resolution.x;
			i32 h                = sys_resolution.y;
			str8 dbgcmd          = str8_fmt_push(scratch, "ffmpeg -f rawvideo -pix_fmt rgba -s %dx%d -i frame.raw frame.png", w, h);
			FILE *test           = fopen("/tmp/frame.raw", "wb");
			ssize dst_size       = w * h * sizeof(u32);
			u32 *dst             = alloc_arr(scratch, dst, w * h);
			tex_opaque_to_rgba(SOKOL_STATE.frame_ctx.dst, dst, dst_size, SOKOL_STATE.opts.colors);
			fwrite(dst, sizeof(u32), w * h, test);
			fclose(test);
		} break;
		case SAPP_KEYCODE_R: {
#if OS_MACOS
			if(ev->modifiers & SAPP_MODIFIER_SUPER) {
#else
			if(ev->modifiers & SAPP_MODIFIER_CTRL) {
#endif
				SOKOL_STATE.status = SOKOL_STATUS_RELOAD;
			}
		} break;
		case SAPP_KEYCODE_Q: {
#if OS_MACOS
			if(ev->modifiers & SAPP_MODIFIER_SUPER) {
				sapp_request_quit();
			}
#endif
		} break;
		default: {
		} break;
		}
	} break;
	case SAPP_EVENTTYPE_KEY_UP: {
		sys_os_keyboard_set(ev->key_code, false);
	} break;
	case SAPP_EVENTTYPE_MOUSE_SCROLL: {
		SOKOL_STATE.crank_docked = false;
		SOKOL_STATE.crank += ev->scroll_y * -SOKOL_STATE.mouse_scroll_sensitivity;
		SOKOL_STATE.crank = fmodf(SOKOL_STATE.crank, 1.0f);
	} break;
	case SAPP_EVENTTYPE_MOUSE_MOVE: {
		f32 win_w                       = ev->window_width;
		f32 win_h                       = ev->window_height;
		struct s_buffer_params_t params = sokol_get_buffer_params(win_w, win_h);
		f32 rel_x;
		f32 rel_y;
		if(sapp_mouse_locked()) {
			rel_x = clamp_f32(SOKOL_STATE.mouse_x + ev->mouse_dx / params.scale.x, 0, sys_resolution.x);
			rel_y = clamp_f32(SOKOL_STATE.mouse_y + ev->mouse_dy / params.scale.y, 0, sys_resolution.y);
		} else {
			rel_x = clamp_f32((ev->mouse_x - params.offset.x) / params.scale.x, 0, sys_resolution.x);
			rel_y = clamp_f32((ev->mouse_y - params.offset.y) / params.scale.y, 0, sys_resolution.y);
		}

		SOKOL_STATE.mouse_x = rel_x;
		SOKOL_STATE.mouse_y = rel_y;
	} break;
	case SAPP_EVENTTYPE_MOUSE_DOWN: {
		SOKOL_STATE.mouse_btns |= 1 << ev->mouse_button;
	} break;
	case SAPP_EVENTTYPE_MOUSE_UP: {
		SOKOL_STATE.mouse_btns &= ~(1 << ev->mouse_button);
	} break;
	case SAPP_EVENTTYPE_TOUCHES_BEGAN: {
		for(ssize i = 0; i < ev->num_touches; ++i) {
			struct sapp_touchpoint touch = ev->touches[i];
			if(touch.pos_y > ev->window_height * 0.8f) {
				sokol_touch_add(touch, SAPP_MOUSEBUTTON_MIDDLE);
			} else {
				if(touch.pos_x < ev->window_width * 0.5f) {
					sokol_touch_add(touch, SAPP_MOUSEBUTTON_LEFT);
				} else {
					sokol_touch_add(touch, SAPP_MOUSEBUTTON_RIGHT);
				}
			}
		}
	} break;
	case SAPP_EVENTTYPE_TOUCHES_ENDED: {
		for(ssize i = 0; i < ev->num_touches; ++i) {
			struct sapp_touchpoint touch = ev->touches[i];
			sokol_touch_remove(touch);
		}
	} break;
	default: {
	} break;
	}
	sokol_pause_handle_sokol_event(ev);
}

void
sokol_pause_handle_sokol_event(const sapp_event *ev)
{
	i32 b = 0;

	if(SOKOL_STATE.status == SOKOL_STATUS_PAUSED) {
		if(ev->type == SAPP_EVENTTYPE_KEY_DOWN) {
			b = sys_os_keyboard_map(ev->key_code);
		}
		if(sys_pause_inp(&SOKOL_STATE.pause, b)) {
			sokol_pause_end();
		}
	}
}

void
sokol_pause_handle_gamepad_event(enum sys_os_gamepad_ev ev)
{
	i32 b = 0;

	if(SOKOL_STATE.status == SOKOL_STATUS_PAUSED) {
		switch(ev) {
		case SYS_OS_PAD_EV_DPAD_U: {
			b |= SYS_INP_DPAD_U;
		} break;
		case SYS_OS_PAD_EV_DPAD_D: {
			b |= SYS_INP_DPAD_D;
		} break;
		case SYS_OS_PAD_EV_DPAD_L: {
			b |= SYS_INP_DPAD_L;
		} break;
		case SYS_OS_PAD_EV_DPAD_R: {
			b |= SYS_INP_DPAD_R;
		} break;
		case SYS_OS_PAD_EV_A: {
			b |= SYS_INP_A;
		} break;
		case SYS_OS_PAD_EV_B: {
			b |= SYS_INP_B;
		} break;
		default: {
		} break;
		}
		if(sys_pause_inp(&SOKOL_STATE.pause, b)) {
			sokol_pause_end();
		}
	}
}

#define F32_SCALE (1.0f / I16_MAX)
void
sokol_stream_cb(f32 *buffer, int num_frames, int num_channels)
{
#if !defined(SOKOL_DISABLE_AUDIO)
#if PROF
	u64 t0 = sys_time_us();
#endif

	if(SOKOL_STATE.status == SOKOL_STATUS_INI) {
		dbg_assert(num_channels == SOKOL_AUDIO_CHANNEL_COUNT);
		// dbg_assert(num_frames == SOKOL_AUDIO_FRAMES);
		dbg_assert(num_frames < SOKOL_AUDIO_BUFFER_CAP);

		static i16 lbuf[SOKOL_AUDIO_BUFFER_CAP];
		static i16 rbuf[SOKOL_AUDIO_BUFFER_CAP];
		mclr_array(lbuf);
		mclr_array(rbuf);

		sys_internal_audio(lbuf, rbuf, num_frames);
#if defined(SOKOL_RECORDING_ENABLED)
		if(SOKOL_STATE.opts.recording.audio) {
			sys_audio_lock();
			recording_aud_record(&SYS_RECORDING_STATE.aud, lbuf, num_frames);
			sys_audio_unlock();
		}
#endif

		f32 *s = buffer;
		i16 *l = lbuf;
		i16 *r = rbuf;

		for(i32 n = 0; n < num_frames; n++) {
			f32 vl = (*l++ * F32_SCALE);
			f32 vr = vl;
			if(num_channels == 2) {
				vr = (*r++ * F32_SCALE);
			}

			// Store the f32 values in the output stream buffer
			*s++ = vl; // Left channel
			if(num_channels == 2) {
				*s++ = vr; // Right channel, only if stereo
			}
		}
	} else {
		mclr(buffer, num_frames * num_channels * sizeof(f32));
	}
#if PROF
	sys_prof_aud_cb_add(sys_time_us() - t0);
#endif
#endif
}

#if defined(SOKOL_RECORDING_ENABLED)
static void
sokol_record_frame(void)
{
	struct tex frame = SOKOL_STATE.frame_ctx.dst;
	struct tex mono  = SOKOL_STATE.recording_frame;
	const u8 *cm     = SOKOL_STATE.frame_ctx.color_map;
	tex_clr(mono, GFX_COL_BLACK);
	for(i32 y = 0; y < frame.h; ++y) {
		for(i32 x = 0; x < frame.w; ++x) {
			// Black and clear record as black, every other index as white
			// TODO: recurd as 8bit
			u8 c = frame.pxu8[(ssize)y * frame.wword * sizeof(u32) + x];
			if(c != cm[GFX_COL_BLACK] && c != cm[GFX_COL_CLEAR]) {
				mono.px1b[y * mono.wword + (x >> 5)] |= bswap_u32(0x80000000U >> (x & 31));
			}
		}
	}
	recording_1b_record(&SYS_RECORDING_STATE.gfx, &mono);
}
#endif

// Sokol R8 images require tightly packed rows; software textures are word-aligned.
static const u8 *
sokol_upload_pixels(struct tex tex, u8 *packed)
{
	if(!packed) { return tex.pxu8; }
	ssize stride = (ssize)tex.wword * sizeof(u32);
	for(i32 y = 0; y < tex.h; ++y) {
		mcpy(packed + (ssize)y * tex.w, tex.pxu8 + (ssize)y * stride, tex.w);
	}
	return packed;
}

void
sokol_frame(void)
{
	v2_i32 sys_resolution           = sys_resolution_get();
	f32 win_w                       = sapp_widthf();
	f32 win_h                       = sapp_heightf();
	s_params_t params               = {0};
	s_buffer_params_t buffer_params = sokol_get_buffer_params(win_w, win_h);
	s_colors_t colors               = {0};
	sokol_gamepad_ev();

	{
		b32 want_capture = SOKOL_STATE.opts.video.mouse_capture;
		if(want_capture != SOKOL_STATE.mouse_capture_applied ||
			(want_capture && !sapp_mouse_locked())) {
			sapp_lock_mouse(want_capture);
			SOKOL_STATE.mouse_capture_applied = want_capture;
		}
	}

	params.filter_mode           = SOKOL_STATE.opts.video.filter;
	SOKOL_STATE.bind.samplers[0] = SOKOL_STATE.opts.video.filter == SYS_VIDEO_FILTER_NEAREST
		? SOKOL_STATE.smp_nearest
		: SOKOL_STATE.smp_linear;

	// sokol_shader.glsl letterbox uses app_colors[1], keep in sync with GFX_COL_BLACK
	dbg_static_assert(GFX_COL_BLACK == 1, shader_letterbox_is_gfx_col_black);
	for(usize i = 0; i < ARRLEN(colors.app_colors); ++i) {
		colors.app_colors[i] = color_rgba_from_u32(SOKOL_STATE.opts.colors.colors[i]);
	}
	for(usize i = 0; i < ARRLEN(colors.dbg_colors); ++i) {
		colors.dbg_colors[i] = color_rgba_from_u32(SOKOL_STATE.opts.colors_dbg.colors[i]);
	}

	b32 updated = false;
	if(SOKOL_STATE.status == SOKOL_STATUS_INI) {
		updated = sys_internal_update();
		if(updated) {
#if defined(SOKOL_RECORDING_ENABLED)
			sokol_record_frame();
#endif
		}
	} else if(SOKOL_STATE.status == SOKOL_STATUS_PAUSED) {
		b32 is_finished = sys_pause_drw(&SOKOL_STATE.pause, SOKOL_STATE.frame_ctx, sys_time_us());
		if(is_finished) {
			sokol_resume();
		}
	}

	sg_update_image(
		SOKOL_STATE.bind.images[IMG_tex],
		&(sg_image_data){
			.subimage[0][0] = {
				.ptr  = sokol_upload_pixels(SOKOL_STATE.frame_ctx.dst, SOKOL_STATE.frame_upload),
				.size = sys_resolution.x * sys_resolution.y,
			},
		});

	// NOTE: Don't update dbg overlay on skipped drw frames
	if(updated) {
		sg_update_image(
			SOKOL_STATE.bind.images[IMG_tex_debug],
			&(sg_image_data){
				.subimage[0][0] = {
					.ptr  = sokol_upload_pixels(SOKOL_STATE.dbg_ctx.dst, SOKOL_STATE.dbg_upload),
					.size = sys_resolution.x * sys_resolution.y,
				},
			});
	}

	sg_begin_pass(&(sg_pass){
		.action    = SOKOL_STATE.pass_action,
		.swapchain = sglue_swapchain(),
	});
	sg_apply_pipeline(SOKOL_STATE.pip);
	sg_apply_bindings(&SOKOL_STATE.bind);
	sg_apply_uniforms(UB_s_params, &SG_RANGE(params));
	sg_apply_uniforms(UB_s_colors, &SG_RANGE(colors));
	sg_apply_uniforms(UB_s_buffer_params, &SG_RANGE(buffer_params));
	sg_draw(0, 6, 1);
	sg_end_pass();
	sg_commit();

	if(updated) { dbg_drw_clr(); }

	if(SOKOL_STATE.resolution_pending.x > 0 && SOKOL_STATE.status == SOKOL_STATUS_INI) {
		v2_i32 size                    = SOKOL_STATE.resolution_pending;
		v2_i32 prev                    = SOKOL_STATE.resolution;
		SOKOL_STATE.resolution_pending = (v2_i32){0};
		if(!sokol_res_cpu_ini(size)) {
			log_error("sokol", "Failed to apply resolution %" PRId32 "x%" PRId32, size.x, size.y);
			if(!sokol_res_cpu_ini(prev)) {
				log_error("sokol", "Failed to restore resolution");
				dbg_assert(0);
			}
			size = prev;
		}
		sokol_res_gpu_ini(size);
		sys_internal_frame_buffers_set();
		log_info("sokol", "resolution %" PRId32 "x%" PRId32, size.x, size.y);
	}

	if(SOKOL_STATE.restart_requested && SOKOL_STATE.status == SOKOL_STATUS_INI) {
		b32 building = false;

#if SYS_HOT_RELOAD
		building = sys_internal_code_building();
#endif

		if(!building) {
			SOKOL_STATE.restart_requested = false;
			SOKOL_STATE.status            = SOKOL_STATUS_RELOAD;
		}
	}

	if(SOKOL_STATE.status == SOKOL_STATUS_RELOAD) {
		sys_internal_restart();
		SOKOL_STATE.status = SOKOL_STATUS_INI;
	}

#if SYS_HOT_RELOAD
	if(SOKOL_STATE.status == SOKOL_STATUS_INI) {
		sys_internal_code_poll();
	}
#endif
}

void
sokol_cleanup(void)
{
	SOKOL_STATE.status = 0;
	sys_internal_close();
	sys_log_close();
	sys_free(SOKOL_STATE.marena.buf);
	sys_free(SOKOL_STATE.frame_marena.buf);
	sys_free(SOKOL_STATE.scratch_marena.buf);
	sg_shutdown();
#if !defined(SOKOL_DISABLE_AUDIO)
	saudio_shutdown();
#endif
#if defined(SOKOL_RECORDING_ENABLED)
	sys_free(SOKOL_STATE.recording_marena.buf);
#endif
}

i32
sys_inp(void)
{
	i32 b = sys_os_keyboard_buttons();

	if((SOKOL_STATE.mouse_btns & (1 << SAPP_MOUSEBUTTON_LEFT)) == (1 << SAPP_MOUSEBUTTON_LEFT)) {
		b |= SYS_INP_MOUSE_LEFT;
	}
	if((SOKOL_STATE.mouse_btns & (1 << SAPP_MOUSEBUTTON_RIGHT)) == (1 << SAPP_MOUSEBUTTON_RIGHT)) {
		b |= SYS_INP_MOUSE_RIGHT;
	}
	if((SOKOL_STATE.mouse_btns & (1 << SAPP_MOUSEBUTTON_MIDDLE)) == (1 << SAPP_MOUSEBUTTON_MIDDLE)) {
		b |= SYS_INP_MOUSE_MIDDLE;
	}

	b |= sys_os_gamepad_buttons();

	return b;
}

int
sys_key(i32 key)
{
	return sys_os_keyboard_get(key);
}

void
sys_keys(u8 *dest, usize size)
{
	sys_os_keyboard_keys(dest, size);
}

f32
sys_crank(void)
{
	return SOKOL_STATE.crank;
}

i32
sys_crank_docked(void)
{
	return SOKOL_STATE.crank_docked;
}

f32
sys_mouse_x(void)
{
	return SOKOL_STATE.mouse_x;
}

f32
sys_mouse_y(void)
{
	return SOKOL_STATE.mouse_y;
}

void
sys_1bit_invert(b32 i)
{
	dbg_not_implemeneted("sokol");

error:
	return;
}

v4
sys_color_v4_get(enum gfx_col color)
{
	v4 res = color_rgba_from_u32(SOKOL_STATE.opts.colors.colors[color]);
	return res;
}

void
sys_color_v4_set(enum gfx_col color, v4 value)
{
	SOKOL_STATE.opts.colors.colors[color] = color_rgba_to_u32(value);
}

u32
sys_color_u32_get(enum gfx_col color)
{
	u32 res = SOKOL_STATE.opts.colors.colors[color];
	return res;
}

void
sys_color_u32_set(enum gfx_col color, u32 value)
{
	SOKOL_STATE.opts.colors.colors[color] = value;
}

v2_i32
sys_resolution_get(void)
{
	return SOKOL_STATE.resolution;
}

void
sys_resolution_set(v2_i32 size)
{
	dbg_assert(size.x > 0 && size.y > 0);
	if(size.x == SOKOL_STATE.resolution.x && size.y == SOKOL_STATE.resolution.y) {
		SOKOL_STATE.resolution_pending = (v2_i32){0};
		return;
	}
	SOKOL_STATE.resolution_pending = size;
}

void *
sys_1bit_buffer(void)
{
	return SOKOL_STATE.frame_ctx.dst.px1b;
}

void *
sys_dbg_buffer(void)
{
	return SOKOL_STATE.dbg_ctx.dst.pxu8;
}

i32
sys_menu_item_add(
	const char *title,
	void (*callback)(void *arg),
	void *arg)
{
	return sys_menu_add(&SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_APP], title, SYS_MENU_ITEM_TYPE_ACTION, 0, callback, arg);
}

i32
sys_menu_checkmark_add(const char *title, int val, void (*callback)(void *arg), void *arg)
{
	return sys_menu_add(&SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_APP], title, SYS_MENU_ITEM_TYPE_BOOL, val, callback, arg);
}

i32
sys_menu_options_add(const char *title, const char **options, int count, void (*callback)(void *arg), void *arg)
{
	return sys_menu_add_options(&SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_APP], title, options, count, callback, arg);
}

int
sys_menu_value(int id)
{
	return sys_menu_get_value(&SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_APP], id);
}

void
sys_menu_value_set(int id, int value)
{
	sys_menu_set_value(&SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_APP], id, value);
}

void
sys_menu_item_remove(int id)
{
	sys_menu_remove(&SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_APP], id);
}

void
sys_menu_clr(void)
{
	sys_menu_clear(&SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_APP]);
}

void
sys_audio_set_volume(f32 vol)
{
	if(!isfinite(vol)) return;
	sys_audio_lock();
	SOKOL_STATE.opts.audio.volume = CLAMP(vol, 0.f, 1.f);
	sys_audio_unlock();
}

f32
sys_audio_get_volume(void)
{
	sys_audio_lock();
	f32 volume = SOKOL_STATE.opts.audio.volume;
	sys_audio_unlock();
	return volume;
}

void
sokol_pause_start(void)
{
	if(SOKOL_STATE.status != SOKOL_STATUS_PAUSED) {
		SOKOL_STATE.status = SOKOL_STATUS_PAUSED;
		sys_pause_start(&SOKOL_STATE.pause, SOKOL_STATE.frame_ctx.dst, sys_time_us());
		sys_internal_pause();
	}
}

void
sokol_pause_end(void)
{
	if(SOKOL_STATE.pause.timestamp_end == 0) {
		sys_pause_end(&SOKOL_STATE.pause, sys_time_us());
	}
}

void
sokol_resume(void)
{
	sokol_opts_save();
	SOKOL_STATE.status = SOKOL_STATUS_INI;
	sys_internal_resume();
}

void
sys_set_menu_image(struct tex tex, i32 x_offset)
{
	sys_pause_set_img(&SOKOL_STATE.pause, tex, x_offset);
}

static inline b32
sokol_touch_add(sapp_touchpoint point, sapp_mousebutton button)
{
	b32 res = false;

	// Make sure the point doesn't already exist
	for(ssize i = 0; i < (ssize)ARRLEN(SOKOL_STATE.touches_mouse); ++i) {
		struct touch_point_mouse_emu emu = SOKOL_STATE.touches_mouse[i];
		dbg_check(emu.id != point.identifier, "sokol", "Touch point already exists %" PRIxPTR "", emu.id);
	}

	for(ssize i = 0; i < (ssize)ARRLEN(SOKOL_STATE.touches_mouse); ++i) {
		struct touch_point_mouse_emu emu = SOKOL_STATE.touches_mouse[i];
		if(emu.id == SOKOL_TOUCH_INVALID) {
			SOKOL_STATE.touches_mouse[i].id  = point.identifier;
			SOKOL_STATE.touches_mouse[i].btn = button;
			SOKOL_STATE.mouse_btns |= 1 << button;
			res = true;
			break;
		}
	}

error:;
	return res;
}

static inline b32
sokol_touch_remove(sapp_touchpoint point)
{
	b32 res = false;
	for(ssize i = 0; i < (ssize)ARRLEN(SOKOL_STATE.touches_mouse); ++i) {
		struct touch_point_mouse_emu emu = SOKOL_STATE.touches_mouse[i];
		sapp_mousebutton btn             = SOKOL_STATE.touches_mouse[i].btn;
		if(emu.id == point.identifier) {
			SOKOL_STATE.mouse_btns &= ~(1 << btn);
			SOKOL_STATE.touches_mouse[i].id = SOKOL_TOUCH_INVALID;
			SOKOL_STATE.touches_mouse[i]
				.btn = 0;
			res      = true;
			break;
		}
	}

	return res;
}

static void
sokol_set_icon(void)
{
	marena_reset(&SOKOL_STATE.scratch_marena);
	struct alloc scratch     = SOKOL_STATE.scratch;
	str8 icons_dir           = sokol_path_to_res_path(str8_lit("icons"));
	tinydir_dir *dir         = alloc_struct(scratch, dir);
	str8 png                 = str8_lit(".png");
	sapp_icon_desc icon_desc = {.sokol_default = true};

	tinydir_open(dir, (char *)icons_dir.str);
	log_info("sokol", "loading icons from: %.*s", str8_spread(icons_dir));

	i32 icon_count = 0;
	while(dir->has_next) {
		tinydir_file file;
		tinydir_readfile(dir, &file);
		tinydir_next(dir);

		if(file.is_dir) { continue; }

		str8 file_name = str8_cstr(file.name);

		if(!str8_ends_with(file_name, png, 0)) { continue; }

		i32 underscore_p = str8_find_needle(file_name, 0, str8_lit("_"), 0);
		if(underscore_p == 0) { continue; }

		str8 size_str = str8_chop_last_dot(str8_skip(file_name, underscore_p + 1));
		i32 icon_size = str8_to_i32(size_str);

		struct str8_list path_list = {0};
		enum path_style path_style = path_style_from_str8(icons_dir);
		str8_list_push(scratch, &path_list, icons_dir);
		str8_list_push(scratch, &path_list, file_name);
		str8 full_path = path_join_by_style(scratch, &path_list, path_style);

		log_info("sokol", "Found icon of size %d: %.*s", icon_size, str8_spread(full_path));

		i32 w, h, n;
		uint32_t *data = (uint32_t *)stbi_load((char *)full_path.str, &w, &h, &n, 4);
		if(data == NULL) { continue; }
		dbg_assert(w == icon_size);
		dbg_assert(h == icon_size);

		sapp_image_desc img            = {.height = h, .width = w, .pixels = {.size = w * h * n, .ptr = data}};
		icon_desc.images[icon_count++] = img;
		log_info("sokol", "Loaded icon of size %d loaded: %.*s", icon_size, str8_spread(full_path));
	}
	tinydir_close(dir);

	if(icon_count > 0) {
		icon_desc.sokol_default = false;
		sapp_set_icon(&icon_desc);
	}

	for(ssize i = 0; i < icon_count; ++i) {
		stbi_image_free((char *)icon_desc.images[i].pixels.ptr);
	}
}

str8
sokol_path_to_res_path(struct str8 path)
{
	str8 res       = path;
	str8 base_path = sys_base_path();
	if(base_path.size == 0) { return res; }

	marena_reset(&SOKOL_STATE.scratch_marena);
	enum path_style path_style = path_style_from_str8(path);
	struct alloc scratch       = SOKOL_STATE.scratch;
	struct str8_list path_list = {0};
	str8_list_push(scratch, &path_list, base_path);
	str8_list_push(scratch, &path_list, path);
	res = path_join_by_style(scratch, &path_list, path_style);

	return res;
}

static inline s_buffer_params_t
sokol_get_buffer_params(f32 win_w, f32 win_h)
{
	v2_i32 sys_resolution = sys_resolution_get();
	s_buffer_params_t res = {0};
	res.win_size.x        = win_w;
	res.win_size.y        = win_h;
	res.app_size.x        = sys_resolution.x;
	res.app_size.y        = sys_resolution.y;
	f32 win_aspect        = res.win_size.x / res.win_size.y;
	f32 app_aspect        = res.app_size.x / res.app_size.y;
	f32 scale             = 1.0f;
	if(win_aspect > app_aspect) {
		// window is wider -> fit height
		scale = res.win_size.y / res.app_size.y;
	} else {
		// window is taller/narrower -> fit width
		scale = res.win_size.x / res.app_size.x;
	}
	if(SOKOL_STATE.opts.video.scaling == SYS_VIDEO_SCALING_INTEGER) {
		scale = floor_f32(scale);
	} else if(SOKOL_STATE.opts.video.scaling == SYS_VIDEO_SCALING_OVERSCALE) {
		scale = ceil_f32(scale);
	}
	scale        = max_f32(scale, 1.0f);
	res.scale.x  = scale;
	res.scale.y  = scale;
	res.size.x   = res.app_size.x * res.scale.x;
	res.size.y   = res.app_size.y * res.scale.y;
	res.offset.x = (res.win_size.x - res.size.x) * 0.5f;
	res.offset.y = (res.win_size.y - res.size.y) * 0.5f;
	if(scale == floor_f32(scale)) {
		res.offset.x = floor_f32(res.offset.x);
		res.offset.y = floor_f32(res.offset.y);
	}

	dbg_assert(res.scale.x != 0.0f);
	dbg_assert(res.scale.y != 0.0f);
	return res;
}

void
sys_set_app_name(str8 value)
{
	sapp_set_window_title((const char *)value.str);
}

void
sys_fullscreen_set(b32 enabled)
{
	if((b32)sapp_is_fullscreen() != enabled) {
		sapp_toggle_fullscreen();
	}
	SOKOL_STATE.opts.video.display = enabled ? SYS_VIDEO_DISPLAY_FULLSCREEN : SYS_VIDEO_DISPLAY_WINDOWED;
}

b32
sys_fullscreen_get(void)
{
	return (b32)sapp_is_fullscreen();
}

void
sys_quit(void)
{
	sapp_request_quit();
}

void
sys_restart_request(void)
{
	SOKOL_STATE.restart_requested = true;
}

static void
sokol_screenshot_save(struct tex tex)
{
	marena_reset(&SOKOL_STATE.scratch_marena);
	struct alloc alloc = SOKOL_STATE.scratch;

	// save_path/name-2026-09-07_19-14-03.png
	str8 path = str8_fmt_push(
		alloc,
		"%.*s/%s-%s.png",
		(int)SOKOL_STATE.opts.screentshot.save_path.size,
		SOKOL_STATE.opts.screentshot.save_path.str,
		SYS_APP_NAME,
		sys_path_timestamp(alloc).str);

	if(sys_img_write(tex, path, SOKOL_STATE.opts.screentshot.colors, alloc)) {
		log_info("sokol", "screentshot saved: %.*s", str8_spread(path));
	}
}

static void
sokol_prof_csv_save(void)
{
	marena_reset(&SOKOL_STATE.scratch_marena);
	struct alloc alloc = SOKOL_STATE.scratch;
	prof_csv_save(alloc, str8_lit(SYS_APP_NAME), str8_lit(SYS_ORG_NAME));
	marena_reset(&SOKOL_STATE.scratch_marena);
	mem_prof_csv_save(alloc, MEM_PROF_SORT_DEPTH, str8_lit(SYS_APP_NAME), str8_lit(SYS_ORG_NAME));
}

static void
sokol_gamepad_ev(void)
{
	enum sys_os_gamepad_ev ev = SYS_OS_PAD_EV_NONE;

	sys_os_gamepad_poll();
	while(sys_os_gamepad_event(&ev)) {
		if(ev == SYS_OS_PAD_EV_START || ev == SYS_OS_PAD_EV_BACK) {
			if(SOKOL_STATE.status == SOKOL_STATUS_INI) {
				sokol_pause_start();
			} else if(SOKOL_STATE.status == SOKOL_STATUS_PAUSED) {
				sokol_pause_end();
			}
		}
		sokol_pause_handle_gamepad_event(ev);
	}
}

static inline void
sokol_menu_quit(void *args)
{
	sys_quit();
}

static void
sokol_opts_save(void)
{
	struct marena_tmp tmp = marena_tmp_start(&SOKOL_STATE.scratch_marena);
	sys_opts_write(SOKOL_STATE.scratch, &SOKOL_STATE.opts, str8_lit(SYS_OPTS_DEFAULT_FILENAME), str8_lit(SYS_ORG_NAME), str8_lit(SYS_APP_NAME));
	marena_tmp_end(tmp);
}

struct sys_opts *
sys_opts_get(void)
{
	return &SOKOL_STATE.opts;
}

void
sys_opts_save(void)
{
	sokol_opts_save();
}

str8
sys_opts_path_get(struct alloc alloc)
{
	return sys_path_to_config_path(alloc, str8_lit(SYS_OPTS_DEFAULT_FILENAME), str8_lit(SYS_ORG_NAME), str8_lit(SYS_APP_NAME));
}

b32
sys_video_opts_supported(const struct sys_video_opts *video)
{
	return video->filter > SYS_VIDEO_FILTER_NONE && video->filter < SYS_VIDEO_FILTER_NUM_COUNT &&
		video->scaling > SYS_VIDEO_SCALING_NONE && video->scaling < SYS_VIDEO_SCALING_NUM_COUNT &&
		video->display > SYS_VIDEO_DISPLAY_NONE && video->display < SYS_VIDEO_DISPLAY_NUM_COUNT &&
		video->resolution.x > 0 && video->resolution.y > 0;
}

void
sys_video_opts_set(const struct sys_video_opts *video)
{
	if(!sys_video_opts_supported(video)) return;
	SOKOL_STATE.opts.video.filter        = video->filter;
	SOKOL_STATE.opts.video.scaling       = video->scaling;
	SOKOL_STATE.opts.video.resolution    = video->resolution;
	SOKOL_STATE.opts.video.mouse_capture = video->mouse_capture;
	sys_fullscreen_set(video->display == SYS_VIDEO_DISPLAY_FULLSCREEN);
	sys_resolution_set(video->resolution);
}

static void
sokol_menu_volume(void *args)
{
	i32 value = sys_menu_get_value(&SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_SYS], SOKOL_STATE.menu_volume_id);
	sys_audio_set_volume(SYS_MENU_VOLUME_GAINS[value]);
	sokol_opts_save();
}

static void
sokol_menu_palette(void *args)
{
	i32 value = sys_menu_get_value(&SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_SYS], SOKOL_STATE.menu_palette_id);
	if(value < 0 || value >= (i32)ARRLEN(GFX_1B_PALETTES)) return;
	SOKOL_STATE.opts.colors.colors[GFX_COL_BLACK] = GFX_1B_PALETTES[value][GFX_COL_BLACK];
	SOKOL_STATE.opts.colors.colors[GFX_COL_WHITE] = GFX_1B_PALETTES[value][GFX_COL_WHITE];
	sokol_opts_save();
}

static void
sokol_menu_ini(void)
{
	struct sys_menu *menu       = &SOKOL_STATE.pause.menus[SYS_PAUSE_MENU_TYPE_SYS];
	SOKOL_STATE.menu_palette_id = sys_menu_add_options(menu, "Palette", GFX_1B_PALETTE_LABELS, ARRLEN(GFX_1B_PALETTE_LABELS), sokol_menu_palette, NULL);
	if(SOKOL_STATE.menu_palette_id) {
		menu->items[menu->len - 1].value = 1;
		for(i32 i = 0; i < (i32)ARRLEN(GFX_1B_PALETTES); ++i) {
			if(SOKOL_STATE.opts.colors.colors[GFX_COL_BLACK] == GFX_1B_PALETTES[i][GFX_COL_BLACK] &&
				SOKOL_STATE.opts.colors.colors[GFX_COL_WHITE] == GFX_1B_PALETTES[i][GFX_COL_WHITE]) {
				menu->items[menu->len - 1].value = i;
				break;
			}
		}
	}

	SOKOL_STATE.menu_volume_id = sys_menu_add_options(menu, "Volume", SYS_MENU_VOLUME_LABELS, ARRLEN(SYS_MENU_VOLUME_LABELS), sokol_menu_volume, NULL);
	if(SOKOL_STATE.menu_volume_id) menu->items[menu->len - 1].value = sys_menu_volume_idx_get(SOKOL_STATE.opts.audio.volume);

	sys_menu_add(menu, "Quit", SYS_MENU_ITEM_TYPE_ACTION, 0, sokol_menu_quit, NULL);
}

static b32
sokol_res_cpu_ini(v2_i32 size)
{
	{
		ssize tex_size    = tex_mem_size(size.x, size.y, TEX_FMT_8B_INDEX) + MEM_ALIGN_PD_CACHE;
		ssize upload_size = (ssize)size.x * size.y + MEM_ALIGN_DEFAULT;
		usize mem_size    = (usize)(tex_size * 4 + upload_size * 2);
		if(SOKOL_STATE.frame_marena.buf) {
			sys_free(SOKOL_STATE.frame_marena.buf);
			SOKOL_STATE.frame_marena = (struct marena){0};
		}
		void *mem = sys_alloc(NULL, mem_size, MEM_ALIGN_PD_CACHE);
		if(!mem) {
			log_error("sokol", "Failed to allocate frame arena");
			return false;
		}
		marena_ini_track(&SOKOL_STATE.frame_marena, mem, mem_size, "sokol-frame");
		SOKOL_STATE.frame_alloc = marena_allocator(&SOKOL_STATE.frame_marena);
	}
	{
		struct tex tex        = tex_create(SOKOL_STATE.frame_alloc, size.x, size.y, TEX_FMT_8B_INDEX);
		SOKOL_STATE.frame_ctx = gfx_ctx_default(tex);
		dbg_check(tex.px1b, "sokol", "Failed to create frame buffer");
	}

	{
		struct tex tex      = tex_create(SOKOL_STATE.frame_alloc, size.x, size.y, TEX_FMT_8B_INDEX);
		SOKOL_STATE.dbg_ctx = gfx_ctx_default(tex);
		dbg_check(tex.pxu8, "sokol", "Failed to create debug buffer");
	}

	{
		struct tex tex              = tex_create(SOKOL_STATE.frame_alloc, size.x, size.y, TEX_FMT_8B_INDEX);
		SOKOL_STATE.pause.frame_tex = tex;
		dbg_check(tex.px1b, "sokol", "Failed to create paused frame tex");
	}

	{
		struct tex tex             = tex_create(SOKOL_STATE.frame_alloc, size.x, size.y, TEX_FMT_8B_INDEX);
		SOKOL_STATE.pause.menu_tex = tex;
		dbg_check(tex.px1b, "sokol", "Failed to create menu tex");
	}

	tex_clr(SOKOL_STATE.frame_ctx.dst, GFX_COL_BLACK);
	tex_clr(SOKOL_STATE.dbg_ctx.dst, GFX_COL_CLEAR);

	SOKOL_STATE.frame_upload = NULL;
	SOKOL_STATE.dbg_upload   = NULL;
	if(SOKOL_STATE.frame_ctx.dst.wword * (i32)sizeof(u32) != size.x) {
		ssize upload_size        = (ssize)size.x * size.y;
		SOKOL_STATE.frame_upload = mem_alloc_size(SOKOL_STATE.frame_alloc, upload_size);
		SOKOL_STATE.dbg_upload   = mem_alloc_size(SOKOL_STATE.frame_alloc, upload_size);
		dbg_check(SOKOL_STATE.frame_upload && SOKOL_STATE.dbg_upload, "sokol", "Failed to create upload buffers");
	}

#if defined(SOKOL_RECORDING_ENABLED)
	{
		// TODO: use sys_ups_target_get and when fps is changed change recording
		u32 ups          = SYS_DEFAULT_UPS;
		ssize frames     = (ssize)ups * MAX(SOKOL_STATE.opts.recording.seconds_count, 1);
		ssize frame_size = tex_mem_size(size.x, size.y, TEX_FMT_1B_OPAQUE) + MEM_ALIGN_PD_CACHE;
		ssize aud_count  = (ssize)SOKOL_RECORDING_AUDIO_RATE_MAX * MAX(SOKOL_STATE.opts.recording.seconds_count, 1);
		ssize mem_size   = (frames + 1) * frame_size + frames * (ssize)sizeof(struct tex) + aud_count * (ssize)sizeof(i16) + MKILOBYTE(64);
		sys_audio_lock();
		i32 rate                = SYS_RECORDING_STATE.aud.rate;
		SYS_RECORDING_STATE.aud = (struct recording_aud){0};
		if(SOKOL_STATE.recording_marena.buf) {
			sys_free(SOKOL_STATE.recording_marena.buf);
			SOKOL_STATE.recording_marena = (struct marena){0};
		}
		sys_audio_unlock();
		void *mem = sys_alloc(NULL, (usize)mem_size, MEM_ALIGN_PD_CACHE);

		dbg_check(mem, "sokol", "Failed to allocate recording arena (%d seconds)", (int)SOKOL_STATE.opts.recording.seconds_count);
		marena_ini_track(&SOKOL_STATE.recording_marena, mem, mem_size, "sokol-recording");

		struct alloc alloc          = marena_allocator(&SOKOL_STATE.recording_marena);
		SOKOL_STATE.recording_frame = tex_create(alloc, size.x, size.y, TEX_FMT_1B_OPAQUE);

		dbg_check(SOKOL_STATE.recording_frame.px1b, "sokol", "Failed to create recording frame");
		dbg_check(recording_1b_ini(alloc, &SYS_RECORDING_STATE.gfx, frames, size), "sokol", "Failed to create recording history");
		struct recording_aud aud = {0};
		dbg_check(recording_aud_ini(alloc, &aud, aud_count), "sokol", "Failed to create audio history");
		sys_audio_lock();
		aud.rate                = rate;
		SYS_RECORDING_STATE.aud = aud;
		sys_audio_unlock();
	}
#endif

	SOKOL_STATE.resolution = size;
	return true;

error:;
	return false;
}

static void
sokol_res_gpu_ini(v2_i32 size)
{
	if(SOKOL_STATE.bind.images[IMG_tex].id != SG_INVALID_ID) { sg_destroy_image(SOKOL_STATE.bind.images[IMG_tex]); }
	if(SOKOL_STATE.bind.images[IMG_tex_debug].id != SG_INVALID_ID) { sg_destroy_image(SOKOL_STATE.bind.images[IMG_tex_debug]); }
	sg_image_desc img_desc = {
		.width        = size.x,
		.height       = size.y,
		.pixel_format = SG_PIXELFORMAT_R8,
		.usage        = {.stream_update = true},
	};
	SOKOL_STATE.bind.images[IMG_tex]       = sg_make_image(&img_desc);
	SOKOL_STATE.bind.images[IMG_tex_debug] = sg_make_image(&img_desc);
}
