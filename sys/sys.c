// Helpers, Implemented Once (shared game host loop / timing / mem split)

#include "sys/sys.h"
#include "base/mem.h"
#include "base/marena.h"
#include "base/mem-prof.h"
#include "base/prof.h"
#include "engine/dbg-drw/dbg-drw.h"
#include "engine/gfx/gfx.h"
#include "sys/sys-font.h"
#include "sys/sys-font-mono.h"
#include "sys/sys-log.h"
#include "base/dbg.h"
#include "sys/sys-mem.h"
#include "sys/steam/sys-steam.h"
#include "sys/sys-hot-reload.h"
#include "sys/sys-msg.h"

#if !defined(SYS_SHOW_FPS)
#if BUILD_DEBUG
#define SYS_SHOW_FPS 2
#else
#define SYS_SHOW_FPS 0
#endif
#endif

#define SYS_MEM_POISON_PATTERN 0xCD
#define SYS_LOG_LABEL          "sys"

static void sys_msg_process(void);

#if SYS_HOT_RELOAD
struct sys_data SYS;
#else
struct sys_data SYS = {
	.app = {
		.is_valid     = true,
		.init         = app_init,
		.tick         = app_tick,
		.draw         = app_draw,
		.audio        = app_audio,
		.close        = app_close,
		.pause        = app_pause,
		.resume       = app_resume,
		.stream_start = app_stream_start,
		.stream_end   = app_stream_end,
		.msg          = app_msg,
	},
};
#endif

#if SYS_HOT_RELOAD
static struct sys_loaded_code SYS_CODE;
#endif

struct prof PROFILER;
struct prof_hist_slot PROF_FRAME_HIST[PROF_FRAME_HIST_SIZE];
u32 PROF_ZONE_EXCL[PROF_ZONE_HIST_SIZE][PROF_ANCHORS_SIZE];

static struct fnt_ascii SYS_FNT_MONO_ASCII;
static struct fnt_utf8 SYS_FNT_MONO_UTF8 = {
	.count       = SYS_MONO_FONT_UTF8_COUNT,
	.code_points = SYS_MONO_FONT_UTF8_CODE_POINTS,
	.cells       = SYS_MONO_FONT_UTF8_CELLS,
	.widths      = SYS_MONO_FONT_UTF8_WIDTHS,
};

void
sys_fnt_mono_set(struct fnt fnt)
{
	SYS.fnt_mono = fnt;
}

struct fnt
sys_fnt_mono_get(void)
{
	return SYS.fnt_mono;
}

struct app_mem
sys_init_mem(ssize permanent, ssize transient, ssize align, b32 clear)
{
	struct app_mem res      = {0};
	ssize mem_max           = SYS_MAX_MEM;
	struct sys_mem *sys_mem = &SYS.mem;
	ssize permanent_aligned = ALIGN_POW2(permanent, align);
	ssize transient_aligned = ALIGN_POW2(transient, align);
	ssize app_mem           = permanent_aligned + transient_aligned;
	struct alloc alloc      = sys_allocator();

	marena_stack(bytes, STR_BYTES_CAP * 11);
	struct alloc bytes_alloc = marena_allocator(&bytes);

	dbg_check(
		app_mem <= mem_max,
		SYS_LOG_LABEL,
		"Not enough sys memory | asked:%.*s available:%.*s missing:%.*s",
		str8_spread(str8_from_bytes(bytes_alloc, (u64)app_mem)),
		str8_spread(str8_from_bytes(bytes_alloc, (u64)mem_max)),
		str8_spread(str8_from_bytes(bytes_alloc, (u64)(app_mem - mem_max))));

#if BUILD_DEBUG
	ssize debug_size = MAX(0, mem_max - permanent_aligned - transient_aligned);
#else
	ssize debug_size = 0;
#endif
	ssize mem_total = permanent_aligned + transient_aligned + debug_size;

	log_info(SYS_LOG_LABEL, "Permanent: %.*s aligned:%.*s", str8_spread(str8_from_bytes(bytes_alloc, (u64)permanent)), str8_spread(str8_from_bytes(bytes_alloc, (u64)permanent_aligned)));
	log_info(SYS_LOG_LABEL, "Transient: %.*s aligned:%.*s", str8_spread(str8_from_bytes(bytes_alloc, (u64)transient)), str8_spread(str8_from_bytes(bytes_alloc, (u64)transient_aligned)));
	log_info(SYS_LOG_LABEL, "Debug    : %.*s", str8_spread(str8_from_bytes(bytes_alloc, (u64)debug_size)));
	log_info(SYS_LOG_LABEL, "Total    : %.*s/%.*s", str8_spread(str8_from_bytes(bytes_alloc, (u64)mem_total)), str8_spread(str8_from_bytes(bytes_alloc, (u64)mem_max)));

	sys_mem->app_mem.size   = mem_total;
	sys_mem->app_mem.buffer = alloc_size_aligned(alloc, sys_mem->app_mem.size, align, false);

	dbg_check(
		sys_mem->app_mem.buffer != NULL,
		SYS_LOG_LABEL,
		"Failed to reserve app memory %.*s: %p",
		str8_spread(str8_from_bytes(bytes_alloc, (u64)sys_mem->app_mem.size)),
		sys_mem->app_mem.buffer);

#if BUILD_DEBUG
	// Skip poison on debug region
	mset(sys_mem->app_mem.buffer, SYS_MEM_POISON_PATTERN, permanent_aligned + transient_aligned);
#endif

	res.permanent.size   = permanent_aligned;
	res.transient.size   = transient_aligned;
	res.debug.size       = debug_size;
	res.permanent.buffer = sys_mem->app_mem.buffer;
	res.transient.buffer = (u8 *)sys_mem->app_mem.buffer + res.permanent.size;
	res.debug.buffer     = (u8 *)sys_mem->app_mem.buffer + res.permanent.size + res.transient.size;
	res.is_initialized   = true;

	if(clear) {
		mclr(res.transient.buffer, res.transient.size);
		mclr(res.permanent.buffer, res.permanent.size);
		mclr(res.debug.buffer, res.debug.size);
	}
	return res;

error:
	if(sys_mem->app_mem.buffer != NULL) {
		sys_free(sys_mem->app_mem.buffer);
	}
	return (struct app_mem){0};
}

void
sys_ups_target_set(u32 value)
{
	dbg_assert(value > 0);
	SYS.timing.ups_target = value;
	SYS.timing.dt_us      = 1000000u / value; // 20.0 ms (50 UPS)
}

u32
sys_ups_target_get(void)
{
	return SYS.timing.ups_target;
}

void
sys_fps_target_set(u32 value)
{
	dbg_assert(value > 0);
	SYS.timing.fps_target   = value;
	SYS.timing.render_dt_us = 1000000u / value;
}

u32
sys_fps_target_get(void)
{
	return SYS.timing.fps_target;
}

u64
sys_dt_us_target_get(void)
{
	return SYS.timing.dt_us;
}

void
sys_dt_cap_us_set(u64 value)
{
	SYS.timing.dt_cap_us = value;
}

u64
sys_dt_cap_us_get(void)
{
	return SYS.timing.dt_cap_us;
}

void
sys_msg_set(str8 str)
{
	SYS.msg.str       = str;
	SYS.msg.timestamp = tick_ms_from_us(sys_time_us());
}

// Drop the wall-clock gap that accumulated while the update callback was not running
// (system menu, sleep, or a long app_init) instead of letting it become catch-up ticks.
//
// Deliberately no resetElapsedTime() here: sys_time_us() counts the gap whether or not
// sys_pd_update has folded it into us_monotonic yet (it only resets every
// PD_ELAPSED_RESET_US). last_time_us already accounts for it, so the next time_delta
// comes out small. Adding a reset would double-subtract.
void
sys_timing_reset(void)
{
	struct sys_data *sys      = &SYS;
	sys->last_time_us         = sys_time_us();
	sys->timing.acc_us        = 0;
	sys->timing.render_acc_us = sys->timing.render_dt_us; // draw on the first callback back
}

void
sys_internal_init(void)
{
	SYS.initialized = false;
	for(u32 c = FNT_ASCII_KERN_MIN; c < FNT_ASCII_MAX - 1; ++c) {
		SYS_FNT_MONO_ASCII.cells[c] = c - FNT_ASCII_KERN_MIN;
		SYS_FNT_MONO_ASCII.mask[c / 64] |= 1ull << (c % 64);
	}
	sys_fnt_mono_set((struct fnt){
		.cell_h             = SYS_MONO_FONT_CELL_H,
		.cell_w             = SYS_MONO_FONT_CELL_W,
		.grid_h             = SYS_MONO_FONT_GRID_H,
		.grid_w             = SYS_MONO_FONT_GRID_W,
		.metrics.baseline   = SYS_MONO_FONT_BASELINE,
		.metrics.x_height   = SYS_MONO_FONT_X_HEIGHT,
		.metrics.cap_height = SYS_MONO_FONT_CAP_HEIGHT,
		.metrics.descent    = SYS_MONO_FONT_DESCENT,
		.t.wword            = SYS_MONO_FONT_TEX_WWORD,
		.t.fmt              = TEX_FMT_1B_MASK,
		.t.w                = SYS_MONO_FONT_TEX_W,
		.t.h                = SYS_MONO_FONT_TEX_H,
		.t.px1b             = (u32 *)SYS_MONO_FONT,
		.ascii              = &SYS_FNT_MONO_ASCII,
		.utf8               = &SYS_FNT_MONO_UTF8,
	});

	sys_ups_target_set(SYS_DEFAULT_UPS);
	sys_fps_target_set(SYS_DEFAULT_FPS);
	sys_dt_cap_us_set(SYS_DEFAULT_UPS_DT_CAP_US);

	prof_ini();
	sys_internal_frame_buffers_set();

	if(sys_steam_ini()) {
		sys_quit();
		return;
	}

	if(SYS.app.is_valid) { SYS.app.init(SYS_MAX_MEM); }

	SYS.initialized = true;
	sys_timing_reset();
	// Tick on the first callback
	SYS.timing.acc_us = SYS.timing.dt_us;

	sys_msg_backend_ini();
}

// there are some frame skips when using the exact delta time and evaluating
// if an update tick should run (@50 FPS cap on hardware)
//
// https://medium.com/@tglaiel/how-to-make-your-game-run-at-60fps-24c61210fe75
// https://www.gafferongames.com/post/fix_your_timestep/
i32
sys_internal_update(void)
{
	sys_msg_process();

	struct sys_data *sys = &SYS;
	u64 now              = sys_time_us();
	u64 time_delta       = now - sys->last_time_us;
	sys->last_time_us    = now;
	sys->timing.acc_us += time_delta;
	sys->timing.render_acc_us += time_delta;

	if(sys->timing.dt_cap_us < sys->timing.acc_us) {
		sys->timing.acc_us = sys->timing.dt_cap_us;
	}

#if SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
	u64 tu1   = sys_time_us();
	u32 ticks = 0;
#endif

	while(sys->timing.acc_us >= sys->timing.dt_us) {
		sys->timing.acc_us -= sys->timing.dt_us;
		sys->tick++;
		sys->timing.ups_counter++;

		prof_block_start("upd", PROF_ANCHOR_SYS_UPD);
		sys_steam_tick();
		if(sys->app.is_valid) { sys->app.tick(sys->timing.dt_us); }
		prof_block_end();

#if SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
		ticks++;
#endif
	}

#if SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
	if(ticks != 1) { sys->timing.miss_counter++; }
#endif

	b32 should_render = false;
	if(sys->timing.render_dt_us <= sys->timing.render_acc_us) {
		sys->timing.render_acc_us -= sys->timing.render_dt_us;
		// only the newest frame is ever presented
		// A render backlog is meaningless, drop it
		if(sys->timing.render_dt_us < sys->timing.render_acc_us) {
			sys->timing.render_acc_us = 0;
		}
		should_render = true;
	}

#if SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
	u64 tu2 = sys_time_us();
	sys->timing.cpu_time_acc_us += tu2 - tu1;
#endif

	if(should_render) {
#if SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
		u64 tf1 = sys_time_us();
#endif

		prof_block_start("drw", PROF_ANCHOR_SYS_DRW);
		if(sys->app.is_valid) { sys->app.draw(); }
		prof_block_end();

#if SYS_SHOW_FPS
#if SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
		u64 tf2 = sys_time_us();
		sys->timing.drw_dt_acc_us += tf2 - tf1;
#endif
		sys->timing.drw_counter++;

		u32 fps = MIN((u32)sys->timing.fps, 99u);
#if SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
		u32 ups        = MIN((u32)sys->timing.ups, 99u);
		u32 miss       = MIN((u32)sys->timing.miss, 99u);
		u32 upd_ms     = (u32)MIN(sys->timing.ups_avg_cpu_us / 1000u, 99u);
		u32 drw_ms     = (u32)MIN(sys->timing.drw_avg_cpu_us / 1000u, 99u);
		char overlay[] = {
			(char)('0' + (fps / 10)),
			(char)('0' + (fps % 10)),
			' ',
			'U',
			(char)('0' + (ups / 10)),
			(char)('0' + (ups % 10)),
			' ',
			'M',
			(char)('0' + (miss / 10)),
			(char)('0' + (miss % 10)),
			' ',
			'u',
			(char)('0' + (upd_ms / 10)),
			(char)('0' + (upd_ms % 10)),
			' ',
			'd',
			(char)('0' + (drw_ms / 10)),
			(char)('0' + (drw_ms % 10)),
			'\0',
		};
		sys_blit_text(&SYS, overlay, 0, 29);
#else
		char fps_str[] = {
			(char)('0' + (fps / 10)),
			(char)('0' + (fps % 10)),
			'\0',
		};
		sys_blit_text(&SYS, fps_str, 0, 29);
#endif
#endif
	}

#if SYS_SHOW_FPS
	sys->timing.stats_time_acc_us += time_delta;
	if(1000000u <= sys->timing.stats_time_acc_us) {
		sys->timing.stats_time_acc_us -= 1000000u;
		sys->timing.fps         = sys->timing.drw_counter;
		sys->timing.drw_counter = 0;

#if SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
		sys->timing.ups          = sys->timing.ups_counter;
		sys->timing.miss         = sys->timing.miss_counter;
		sys->timing.ups_counter  = 0;
		sys->timing.miss_counter = 0;
		// no u16 cast: these fields are u32 microseconds and a slow tick can exceed 65 ms
		if(0 < sys->timing.ups) {
			sys->timing.ups_avg_cpu_us = sys->timing.cpu_time_acc_us / sys->timing.ups;
		} else {
			sys->timing.ups_avg_cpu_us = U16_MAX;
		}
		if(0 < sys->timing.fps) {
			sys->timing.drw_avg_cpu_us = sys->timing.drw_dt_acc_us / sys->timing.fps;
		} else {
			sys->timing.drw_avg_cpu_us = U16_MAX;
		}
		sys->timing.drw_dt_acc_us   = 0;
		sys->timing.cpu_time_acc_us = 0;
#endif
	}
#endif

	if(should_render) {
		// NOTE:
		// - A draw only frame still records update as 0 and blends into the 2.5s EMA.
		// - A catch up frame (2 ticks 1 draw) still sums both ticks into one sample
		//  so the upd function and its zones are cost of this present not cost of tick
		//  Should show as count 2 and the average should show as well so maybe not a big issue

		prof_upd(sys->prof_state.record);

		if(sys->prof_state.save) {
			sys->prof_state.save = false;
			prof_csv_save(
				sys->prof_state.scratch,
				str8_lit(SYS_APP_NAME),
				str8_lit(SYS_ORG_NAME));
			mem_prof_csv_save(
				sys->prof_state.scratch,
				MEM_PROF_SORT_DEPTH,
				str8_lit(SYS_APP_NAME),
				str8_lit(SYS_ORG_NAME));
			if(sys->prof_state.quit) { sys_quit(); }
		}
	}

	return should_render;
}

#if PROF
static void
sys_prof_anchor_add(enum prof_anchor_sys idx, const char *label, u64 dt)
{
	struct prof_anchor *a = &PROFILER.anchors[idx];
	a->us_exclusive += (u32)dt;
	a->us_inclusive += (u32)dt;
	++a->hit_count;
	PROFILER.anchor_labels[idx] = label;
	PROFILER.anchor_count       = MAX(PROFILER.anchor_count, (u16)(idx + 1));
}
#endif

void
sys_internal_audio(i16 *lbuf, i16 *rbuf, i32 len)
{
#if PROF || SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
	u64 tu1 = sys_time_us();
#endif

	sys_audio_lock();
	if(SYS.app.is_valid && SYS.app.audio) { SYS.app.audio(lbuf, rbuf, len); }
	sys_audio_unlock();

#if !OS_PLAYDATE
	f32 volume = sys_audio_get_volume();
	if(volume != 1.f) {
		for(i32 i = 0; i < len; ++i) {
			lbuf[i] = (i16)(lbuf[i] * volume);
			rbuf[i] = (i16)(rbuf[i] * volume);
		}
	}
#endif

#if PROF || SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
	u64 tu2 = sys_time_us();
	u64 dt  = tu2 - tu1;
#endif

#if SYS_SHOW_FPS >= SYS_SHOW_FPS_FULL
	SYS.timing.cpu_time_acc_us += dt;
#endif

#if PROF
	sys_prof_anchor_add(PROF_ANCHOR_SYS_AUD, "aud mix", dt);
#endif
}

void
sys_internal_close(void)
{
	if(SYS.initialized) {
		if(SYS.app.is_valid) { SYS.app.close(); }
		if(SYS.mem.app_mem.buffer) {
			mem_prof_untrack_in_memory(SYS.mem.app_mem.buffer, SYS.mem.app_mem.size);
			sys_free(SYS.mem.app_mem.buffer);
		}
		SYS.mem.app_mem.buffer = NULL;
	}
	sys_steam_close();
}

static void
sys_restart(b32 new_code)
{
	sys_audio_lock();
	app_audio_fn *audio = SYS.app.audio;
	SYS.app.audio       = NULL;
	sys_audio_unlock();

	sys_internal_close();

#if SYS_HOT_RELOAD
	if(new_code) {
		struct app_code next = {0};

		sys_audio_lock();
		sys_code_unload(&SYS_CODE, &SYS.app);
		sys_audio_unlock();

		sys_code_reload(&SYS_CODE, &next);
		audio      = next.audio;
		next.audio = NULL;

		sys_audio_lock();
		SYS.app = next;
		sys_audio_unlock();

#if PROF
		PROFILER.next_anchor = 0;
#endif
	}
#endif

	sys_internal_init();

	sys_audio_lock();
	SYS.app.audio = audio;
	sys_audio_unlock();
}

void
sys_internal_frame_buffers_set(void)
{
	SYS.frame_buffer = sys_1bit_buffer();
	dbg_drw_ctx_set(gfx_ctx_dbg());
}

void
sys_internal_restart(void)
{
	b32 new_code = false;

#if SYS_HOT_RELOAD
	new_code = sys_file_watch_changed(&SYS_CODE.so, false);
#endif

	sys_restart(new_code);
}

#if SYS_HOT_RELOAD
void
sys_internal_code_ini(struct alloc alloc)
{
	SYS_CODE = sys_code_ini(alloc, sys_process_info()->binary_path);
	SYS.app  = sys_code_load(&SYS_CODE);
	if(!SYS.app.is_valid) { log_error(SYS_LOG_LABEL, "failed to load game code %.*s", str8_spread(SYS_CODE.so.path)); }
}

b32
sys_internal_code_building(void)
{
	b32 res = sys_file_exists(SYS_CODE.lock_path, SYS_FILE_MODE_R);
	return res;
}

void
sys_internal_code_poll(void)
{
	if(sys_internal_code_building()) { return; }
	if(sys_file_watch_changed(&SYS_CODE.so, true)) { sys_restart(true); }
}
#endif

void
sys_internal_pause(void)
{
	if(SYS.app.is_valid) { SYS.app.pause(); }
}

void
sys_internal_resume(void)
{
	sys_timing_reset();
	if(SYS.app.is_valid) { SYS.app.resume(); }
}

void
sys_internal_stream_start(void)
{
	if(SYS.app.is_valid) { SYS.app.stream_start(); }
}

void
sys_internal_stream_end(void)
{
	if(SYS.app.is_valid) { SYS.app.stream_end(); }
}

void
sys_msg_push_internal(str8 msg)
{
	struct sys_msg_queue *q = &SYS.msgs;
	msg                     = str8_skip_chop_whitespace(msg);

	if(msg.size == 0) { return; }

	if(msg.size > SYS_MSG_LEN_MAX) {
		log_warn(SYS_LOG_LABEL, "msg dropped, longer than %d bytes: %.*s", SYS_MSG_LEN_MAX, str8_spread(msg));
		return;
	}

	if(q->count >= SYS_MSG_QUEUE_LEN) {
		log_warn(SYS_LOG_LABEL, "msg dropped, queue full: %.*s", str8_spread(msg));
		return;
	}

	mcpy(q->items[q->count], msg.str, msg.size);
	q->sizes[q->count] = (u16)msg.size;
	q->count++;
}

b32
sys_msg_cmd_is(str8 msg, str8 cmd, str8 *out_args)
{
	if(!str8_starts_with(msg, cmd, 0)) { return false; }

	if(msg.size > cmd.size && msg.str[cmd.size] != ' ') { return false; }

	if(out_args) {
		*out_args = str8_skip_chop_whitespace(str8_skip(msg, cmd.size));
	}

	return true;
}

static void
sys_msg_process(void)
{
	struct sys_msg_queue *q = &SYS.msgs;
	for(i32 i = 0; i < q->count; ++i) {
		str8 msg = {.str = q->items[i], .size = q->sizes[i]};

		log_info(SYS_LOG_LABEL, "msg: %.*s", str8_spread(msg));

		if(sys_msg_cmd_is(msg, str8_lit("quit"), NULL)) {
			sys_quit();
		} else if(SYS.app.is_valid) {
			SYS.app.msg(msg);
		}
	}

	q->count = 0;
}

void
sys_blit_text(struct sys_data *sys, char *str, i32 tile_x, i32 tile_y)
{
	v2_i32 sys_resolution = sys_resolution_get();
	u8 *fb                = (u8 *)sys->frame_buffer;
	i32 x                 = tile_x;
	for(char *c = str; *c != '\0'; c++) {
		i32 cx = ((i32)*c & 31);
		i32 cy = ((i32)*c >> 5) << 3;
		for(i32 n = 0; n < 8; n++) {
			u8 bits = ((u8 *)SYS_CONSOLE_FONT)[cx + ((cy + n) << 5)];

#if SYS_GFX_SOKOL
			i32 yy = (tile_y << 3) + n;
			for(i32 bit = 0; bit < 8; ++bit) {
				i32 xx = x * 8 + bit;
				if(0 <= xx && xx < sys_resolution.x && 0 <= yy && yy < sys_resolution.y) {
					fb[xx + yy * ((sys_resolution.x + 3) & ~3)] = ((bits >> (7 - bit)) & 1) ? GFX_COL_WHITE : GFX_COL_BLACK;
				}
			}
#else
			i32 yy = (tile_y << 3) + n;
			if(x >= 0 && x < ((sys_resolution.x + 7) >> 3) && yy >= 0 && yy < sys_resolution.y) {
				fb[x + yy * (((sys_resolution.x + 31) >> 5) * (i32)sizeof(u32))] = bits;
			}
#endif
		}
		x++;
	}
}

void
sys_prof_pause(void)
{
	SYS.prof_state.record = false;
}

void
sys_prof_resume(void)
{
	SYS.prof_state.record = true;
}

void
sys_prof_save_request(struct alloc alloc, b32 quit)
{
	SYS.prof_state.save    = true;
	SYS.prof_state.quit    = quit;
	SYS.prof_state.scratch = alloc;
}

void
sys_prof_aud_cb_add(u64 dt)
{
#if PROF
	sys_prof_anchor_add(PROF_ANCHOR_SYS_AUD_CB, "aud cb", dt);
#else
	(void)dt;
#endif
}
