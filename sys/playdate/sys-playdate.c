// @per_os_impl Playdate
// Implements the portable sys_* contract for OS_PLAYDATE.
// Private PD / pd_api types stay in this TU (+ sys_playdate.h).

#include "base/mathfunc.h"
#include "base/str.h"
#include "base/dbg.h"

#include "engine/gfx/gfx-defs.h"
#include "lib/tex/tex.h"
#include "sys/sys.h"
#include "sys/sys-opts.h"
#include "engine/dbg-drw/dbg-drw.h"
#include "base/types.h"
#include "sys/sys-log.h"
#include "sys/sys-os.h" // sys_abort decl
#include "sys/sys-mem.h"
#include "sys/sys-io.h"
#include "sys/sys-input.h"
#include "sys/playdate/sys-playdate.h"
#include "base/prof.h"
#include "base/marena.h"
#include "base/mem-prof.h"
#include "base/utils.h"

#include <stdlib.h> // abort

PlaydateAPI *PD;

struct pd_menu_item {
	i32 id;
	PDMenuItem *data;
};

struct pd_menu {
	i32 next_id;
	i32 idx;
	i32 len;
	struct pd_menu_item items[3];
};

struct pd_state {
	u64 us_monotonic;
	PDButtons b;
	b32 acc_active;
	u8 keyboard_keys[SYS_KEYS_LEN];
	LCDBitmap *menu_bitmap;
	struct pd_menu menu;
	struct sys_process_info process_info;
	struct sys_opts opts;
};

static struct pd_state PD_STATE;

void (*PD_SYS_LOG_TO_CONSOLE)(const char *fmt, ...);
int (*PD_SYS_PARSE_STR)(const char *str, const char *format, ...);
void *(*PD_SYS_REALLOC)(void *ptr, usize size);

static void (*PD_SYS_GET_BUTTON_STATE)(PDButtons *a, PDButtons *b, PDButtons *c);
static void (*PD_GFX_MARK_UPDATED_ROWS)(int a, int b);
static float (*PD_SYS_GET_CRANK_ANGLE)(void);
static int (*PD_SYS_IS_CRANK_DOCKED)(void);
static float (*PD_SYS_GET_ELAPSED_TIME)(void);
static void (*PD_SYS_RESET_ELAPSED_TIME)(void);
static unsigned int (*PD_SYS_GET_SECONDS_SINCE_EPOCH)(unsigned int *milliseconds);
int (*PD_FILE_WRITE)(SDFile *file, const void *buf, uint len);
int (*PD_FILE_READ)(SDFile *file, void *buf, uint len);

void (*PD_SYS_SET_AUTO_LOCK_DISABLED)(int disable);

int (*PD_SCORE_ADD)(const char *board_id, uint32_t value, AddScoreCallback callback);
void (*PD_SCORE_FREE)(PDScore *score);
int (*PD_SCORES_GET)(const char *board_id, ScoresCallback callback);
void (*PD_SCORES_LIST_FREE)(PDScoresList *scores_list);
void (*PD_SCORE_FREE)(PDScore *score);
int (*PD_PERSONAL_BEST_GET)(const char *board_id, PersonalBestCallback callback);

int sys_pd_update(void *user);
int sys_pd_audio(void *ctx, i16 *lbuf, i16 *rbuf, int len);
static inline u32 sys_pd_sec_to_us(f32 sec);

#define PD_SEC_TO_US_MAX    4000u // 4000 * MILLION_U32 stays inside u32 (max ~4295)
#define PD_ELAPSED_RESET_US (16u * MILLION_U32)

int
eventHandler(PlaydateAPI *pd, PDSystemEvent event, u32 arg)
{
	switch(event) {
	case kEventInit:
		PD = pd;

		PD_STATE.opts.fps = sys_fps_opts_default();

		PD_SYS_LOG_TO_CONSOLE          = PD->system->logToConsole;
		PD_SYS_PARSE_STR               = PD->system->parseString;
		PD_SYS_REALLOC                 = PD->system->realloc;
		PD_SYS_GET_ELAPSED_TIME        = PD->system->getElapsedTime;
		PD_SYS_RESET_ELAPSED_TIME      = PD->system->resetElapsedTime;
		PD_SYS_GET_SECONDS_SINCE_EPOCH = PD->system->getSecondsSinceEpoch;
		PD_SYS_GET_BUTTON_STATE        = PD->system->getButtonState;
		PD_SYS_GET_CRANK_ANGLE         = PD->system->getCrankAngle;
		PD_SYS_IS_CRANK_DOCKED         = PD->system->isCrankDocked;
		PD_SYS_SET_AUTO_LOCK_DISABLED  = PD->system->setAutoLockDisabled;

		PD_GFX_MARK_UPDATED_ROWS = PD->graphics->markUpdatedRows;

		PD_FILE_READ  = PD->file->read;
		PD_FILE_WRITE = PD->file->write;

		PD_SCORE_ADD         = PD->scoreboards->addScore;
		PD_SCORE_FREE        = PD->scoreboards->freeScore;
		PD_SCORES_GET        = PD->scoreboards->getScores;
		PD_SCORES_LIST_FREE  = PD->scoreboards->freeScoresList;
		PD_PERSONAL_BEST_GET = PD->scoreboards->getPersonalBest;
		PD_SCORE_FREE        = PD->scoreboards->freeScore;

		{
			marena_stack(marena, 256);
			struct alloc alloc = marena_allocator(&marena);
			str8 path          = sys_path_to_log_path(
				alloc,
				str8_lit(SYS_APP_NAME ".log"),
				str8_lit(SYS_ORG_NAME),
				str8_lit(SYS_APP_NAME));
			sys_log_ini(alloc, path);
		}

		PD->system->setUpdateCallback(sys_pd_update, PD);
		PD->sound->addSource(sys_pd_audio, NULL, 0);

		PD->display->setRefreshRate(0.f);
		PD->system->resetElapsedTime();
		PD_STATE.menu_bitmap  = PD->graphics->newBitmap(SYS_PD_DISPLAY_W, SYS_PD_DISPLAY_H, kColorClear);
		PD_STATE.menu.next_id = 1;

		PD_STATE.process_info = (struct sys_process_info){
			.initial_path                  = str8_lit(""),
			.binary_file_path              = str8_lit(""),
			.binary_path                   = str8_lit(""),
			.base_path                     = str8_lit(""),
			.user_program_config_data_path = str8_lit(""),
			.user_program_data_path        = str8_lit(""),
			.user_program_cache_data_path  = str8_lit(""),
			.user_program_logs_data_path   = str8_lit(""),
		};

		sys_internal_init();
		break;
	case kEventTerminate:
		PD->graphics->freeBitmap(PD_STATE.menu_bitmap);
		sys_internal_close();
		sys_log_close();
		break;
	case kEventPause:
		sys_internal_pause();
		break;
	case kEventResume:
		sys_internal_resume();
		break;
	case kEventKeyPressed: {
		PD_STATE.keyboard_keys[char_to_upper(arg)] = 1;
	} break;
	case kEventKeyReleased: {
		PD_STATE.keyboard_keys[char_to_upper(arg)] = 0;
	} break;
	case kEventMirrorStarted: {
		sys_internal_stream_start();
	} break;
	case kEventMirrorEnded: {
		sys_internal_stream_end();
	} break;

	default: break;
	}
	return 0;
}

f32
sys_pd_crank_deg(void)
{
	return PD->system->getCrankAngle();
}

b32
sys_pd_reduce_flicker(void)
{
	return (b32)PD->system->getReduceFlashing();
}

void
sys_pd_update_rows(i32 from_incl, i32 to_incl)
{
	PD_GFX_MARK_UPDATED_ROWS(from_incl, to_incl);
}

int
sys_pd_update(void *pd)
{
	u32 elapsed_us = sys_pd_sec_to_us(PD_SYS_GET_ELAPSED_TIME());
	if(elapsed_us >= PD_ELAPSED_RESET_US) {
		PD_STATE.us_monotonic += elapsed_us;
		PD_SYS_RESET_ELAPSED_TIME();
	}

	// Playdate: `setRefreshRate(0)` and the OS waits `rows_dirtied/240 * 20ms` (panel ceiling 50 fps).
	// `sys_pd_update` must always `sys_pd_update_rows(0, 239)` and return 1, even when the render gate
	// skips `app_draw`. If a callback dirties nothing / returns 0, the wait is 0, the callback rate
	// rises, and `M` explodes. Do not make draws partial
	dbg_drw_clr();
	sys_internal_update();
	sys_pd_update_rows(0, 239);
	return 1;
}

int
sys_pd_audio(void *ctx, i16 *lbuf, i16 *rbuf, int len)
{
	// TODO: sys_time_us() here can race sys_pd_update's
	// fold + resetElapsedTime() and count the elapsed time twice.
#if PROF
	u64 t0 = sys_time_us();
#endif
	sys_internal_audio(lbuf, rbuf, len);
#if PROF
	sys_prof_aud_cb_add(sys_time_us() - t0);
#endif
	return 1;
}

int
sys_inp(void)
{
	PDButtons b;
	PD_SYS_GET_BUTTON_STATE(&b, NULL, NULL);
	return (int)b;
}

int
sys_key(int key)
{
	return PD_STATE.keyboard_keys[key];
}

void
sys_keys(u8 *dest, usize count)
{
	mcpy(dest, PD_STATE.keyboard_keys, sizeof(PD_STATE.keyboard_keys));
}

f32
sys_crank(void)
{
	return (PD_SYS_GET_CRANK_ANGLE() * DEG_TO_TURN);
}

int
sys_crank_docked(void)
{
	return PD_SYS_IS_CRANK_DOCKED();
}

f32
sys_mouse_x(void)
{
	return 0;
}

f32
sys_mouse_y(void)
{
	return 0;
}

// Microseconds
u64
sys_time_us(void)
{
	/*
  https://devforum.play.date/t/get-cycle-count-on-playdate-hardware/10800/2
  The getElapsedTime() function uses the DWT->CYCCNT register to implement a fairly accurate timer:

    float playdate->system->getElapsedTime(void)

    Returns the number of seconds since playdate.resetElapsedTime() was called. The value is a floating-point number with microsecond accuracy.

"microsecond accuracy" there is roughly speaking. Since it returns a floating point value the accuracy depends on how large that value gets, but there's nothing in the code limiting accuracy to 1 uS. Calling resetElapsedTime() before the code you're measuring then getElapsedTime() right after should give you a very accurate measure of execution time, and with some testing you can figure out how much of that is overhead of the reset/getElapsedTime() calls themselves and adjust for that.
*/
	f32 sec     = PD_SYS_GET_ELAPSED_TIME();
	u32 partial = sys_pd_sec_to_us(sec);
	return PD_STATE.us_monotonic + partial;
}

void
sys_sleep_ms(u32 ms)
{
}

u32
sys_epoch_2000(u32 *milliseconds)
{
	return PD_SYS_GET_SECONDS_SINCE_EPOCH((unsigned int *)milliseconds);
}

void
sys_1bit_invert(b32 value)
{
	PD->display->setInverted(value);
}

v2_i32
sys_resolution_get(void)
{
	return (v2_i32){SYS_PD_DISPLAY_W, SYS_PD_DISPLAY_H};
}

void
sys_resolution_set(v2_i32 size)
{
}

void *
sys_1bit_buffer(void)
{
	return PD->graphics->getFrame();
}

void *
sys_dbg_buffer(void)
{
	// getDebugBitmap is NULL on the physical device.
	if(!PD->graphics->getDebugBitmap) return NULL;
	int bw, bh, bb;
	u8 *mk        = NULL;
	u8 *px        = NULL;
	LCDBitmap *bm = PD->graphics->getDebugBitmap();
	if(!bm) return NULL;
	PD->graphics->getBitmapData(
		bm,
		&bw,
		&bh,
		&bb,
		&mk,
		&px);
	return px;
}

v4
sys_color_v4_get(enum gfx_col color)
{
	v4 res = {0};
	switch(color) {
	case GFX_COL_WHITE: {
		res = (v4){.x = 1.0f, .y = 1.0f, .z = 1.0f, .w = 1.0f};
	} break;
	case GFX_COL_BLACK: {
		res = (v4){.x = 0.0f, .y = 0.0f, .z = 0.0f, .w = 1.0f};
	} break;
	default: {
	} break;
	}
	return res;
}

void
sys_color_v4_set(enum gfx_col color, v4 value)
{
}

u32
sys_color_u32_get(enum gfx_col color)
{
	u32 res = 0;
	switch(color) {
	case GFX_COL_WHITE: {
		res = 0xFFFFFFFF;
	} break;
	case GFX_COL_BLACK: {
		res = 0x000000FF;
	} break;
	default: {
	} break;
	}
	return res;
}

void
sys_color_u32_set(enum gfx_col color, u32 value)
{
}

void *
sys_alloc_raw(ssize size)
{
	return PD_SYS_REALLOC(NULL, size);
}

void
sys_free_raw(void *ptr)
{
	PD_SYS_REALLOC(ptr, 0);
}

void *
sys_alloc(void *ptr, ssize size, ssize align)
{
	return sys_alloc_aligned_raw(size, align, sys_alloc_raw);
}

void
sys_free(void *ptr)
{
	sys_free_aligned_raw(ptr, sys_free_raw);
}

struct alloc
sys_allocator(void)
{
	struct alloc alloc = {
		.allocf = sys_alloc,
		.ctx    = NULL,
	};
	return alloc;
}

struct sys_file_props
sys_file_props_from_path(str8 path)
{
	FileStat pd_stat = {0};
	int res          = PD->file->stat((const char *)path.str, &pd_stat);
	if(res == -1) {
		log_error("IO", "%s: %.*s", PD->file->geterr(), str8_spread(path));
	}
	// FileStat has no msec or creation time
	struct date_time dt = {
		.year = (u32)pd_stat.m_year,
		.mon  = (u32)(pd_stat.m_month > 0 ? pd_stat.m_month - 1 : 0),
		.day  = (u16)(pd_stat.m_day > 0 ? pd_stat.m_day - 1 : 0),
		.hour = (u16)pd_stat.m_hour,
		.min  = (u16)pd_stat.m_minute,
		.sec  = (u16)pd_stat.m_second,
	};
	return (struct sys_file_props){
		.size     = pd_stat.size,
		.modified = res == -1 ? 0 : dense_time_from_date_time(dt),
		.flags    = pd_stat.isdir ? SYS_FILE_PROP_FLAG_IS_DIR : 0,
	};
}

static sys_file
sys_file_from_pd(SDFile *fp)
{
	sys_file f = sys_file_zero();
	f.u64[0]   = (u64)(uptr)fp;
	return f;
}

static SDFile *
sys_file_pd(sys_file f)
{
	return (SDFile *)(uptr)f.u64[0];
}

// SDFile has no stat: only the size is known, from seeking to the end
struct sys_file_props
sys_file_props_from_file(sys_file f)
{
	struct sys_file_props res = {0};
	if(!sys_file_is_valid(f)) { return res; }
	SDFile *fp = sys_file_pd(f);
	int pos    = PD->file->tell(fp);
	if(pos < 0 || PD->file->seek(fp, 0, SEEK_END) != 0) {
		log_error("IO", "%s", PD->file->geterr());
		return res;
	}
	int size = PD->file->tell(fp);
	PD->file->seek(fp, pos, SEEK_SET);
	res.size = size < 0 ? 0 : (u64)size;
	return res;
}

sys_file
sys_file_open_r(str8 path)
{
	return sys_file_from_pd(PD->file->open((char *)path.str, kFileRead | kFileReadData));
}

sys_file
sys_file_open_w(str8 path)
{
	return sys_file_from_pd(PD->file->open((char *)path.str, kFileWrite));
}

sys_file
sys_file_open_a(str8 path)
{
	return sys_file_from_pd(PD->file->open((char *)path.str, kFileAppend));
}

b32
sys_file_close(sys_file f)
{
	if(!sys_file_is_valid(f)) { return false; }
	return (PD->file->close(sys_file_pd(f)) == 0);
}

b32
sys_file_del(str8 path)
{
	return (PD->file->unlink((char *)path.str, 1) == 0);
}

b32
sys_file_rename(str8 from, str8 to)
{
	i32 res = PD->file->rename((char *)from.str, (char *)to.str);
	if(res == -1) {
		log_error("io", "failed to rename %.*s -> %.*s: %s", str8_spread(from), str8_spread(to), PD->file->geterr());
	}

	return res == 0;
}

b32
sys_file_replace(str8 from, str8 to)
{
	// NOTE: rename fails if the target exists (uC-FS error 0704)
	PD->file->unlink((char *)to.str, 0);
	return sys_file_rename(from, to);
}

b32
sys_file_copy(str8 from, str8 to)
{
	return sys_file_copy_chunked(from, to);
}

b32
sys_file_flush(sys_file f)
{
	if(!sys_file_is_valid(f)) { return false; }
	return (PD->file->flush(sys_file_pd(f)) == 0);
}

i32
sys_file_tell(sys_file f)
{
	return (i32)PD->file->tell(sys_file_pd(f));
}

i32
sys_file_seek_set(sys_file f, i32 pos)
{
	return (i32)PD->file->seek(sys_file_pd(f), pos, SEEK_SET);
}

i32
sys_file_seek_cur(sys_file f, i32 pos)
{
	return (i32)PD->file->seek(sys_file_pd(f), pos, SEEK_CUR);
}

i32
sys_file_seek_end(sys_file f, i32 pos)
{
	return (i32)PD->file->seek(sys_file_pd(f), pos, SEEK_END);
}

ssize
sys_file_w(sys_file f, const void *buf, u32 buf_size)
{
	return (ssize)PD_FILE_WRITE(sys_file_pd(f), buf, (uint)buf_size);
}

ssize
sys_file_r(sys_file f, void *buf, u32 buf_size)
{
	return (ssize)PD_FILE_READ(sys_file_pd(f), buf, (uint)buf_size);
}

void
sys_set_auto_lock_disabled(int disable)
{
	PD_SYS_SET_AUTO_LOCK_DISABLED(disable);
}

str8
sys_lang_id(struct alloc alloc)
{
	PDLanguage lang = PD->system->getLanguage();
	return sys_lang_id_from_locale(alloc, lang == kPDLanguageJapanese ? str8_lit("ja") : str8_lit("en"));
}

sys_lib
sys_lib_open(str8 path)
{
	log_error("sys-lib", "dynamic libraries not supported: %.*s", str8_spread(path));
	return (sys_lib){0};
}

void
sys_lib_close(sys_lib lib)
{
}

sys_proc *
sys_lib_load_proc(sys_lib lib, str8 name)
{
	return NULL;
}

i32
sys_menu_item_add(const char *title, void (*callback)(void *arg), void *arg)
{
	dbg_assert(PD_STATE.menu.len < (ssize)ARRLEN(PD_STATE.menu.items));
	void *data                = PD->system->addMenuItem(title, callback, arg);
	ssize idx                 = PD_STATE.menu.len++;
	struct pd_menu_item *item = PD_STATE.menu.items + idx;
	item->id                  = PD_STATE.menu.next_id++;
	item->data                = data;
	return item->id;
}

i32
sys_menu_checkmark_add(const char *title, int val, void (*callback)(void *arg), void *arg)
{
	dbg_assert(PD_STATE.menu.len < (ssize)ARRLEN(PD_STATE.menu.items));
	void *data                = PD->system->addCheckmarkMenuItem(title, val, callback, arg);
	ssize idx                 = PD_STATE.menu.len++;
	struct pd_menu_item *item = PD_STATE.menu.items + idx;
	item->id                  = PD_STATE.menu.next_id++;
	item->data                = data;
	return item->id;
}

i32
sys_menu_options_add(const char *title, const char **options, int count, void (*callback)(void *arg), void *arg)
{
	dbg_assert(PD_STATE.menu.len < (ssize)ARRLEN(PD_STATE.menu.items));
	PDMenuItem *data          = PD->system->addOptionsMenuItem(title, options, count, callback, arg);
	ssize idx                 = PD_STATE.menu.len++;
	struct pd_menu_item *item = PD_STATE.menu.items + idx;
	item->id                  = PD_STATE.menu.next_id++;
	item->data                = data;
	return item->id;
}

int
sys_menu_value(int id)
{
	PDMenuItem *data = NULL;

	struct pd_menu_item *items = PD_STATE.menu.items;
	ssize len                  = PD_STATE.menu.len;
	for(ssize i = 0; i < len; i++) {
		if(items[i].id == id) {
			data = items[i].data;
			break;
		}
	}

	return (data ? PD->system->getMenuItemValue(data) : 0);
}

void
sys_menu_value_set(int id, int value)
{
	struct pd_menu_item *items = PD_STATE.menu.items;
	ssize len                  = PD_STATE.menu.len;
	for(ssize i = 0; i < len; i++) {
		if(items[i].id == id) {
			PD->system->setMenuItemValue(items[i].data, value);
			return;
		}
	}
}

void
sys_menu_item_remove(int id)
{
	struct pd_menu_item *items = PD_STATE.menu.items;
	ssize len                  = PD_STATE.menu.len;

	// Find the index of the item with this id
	ssize idx = -1;
	for(ssize i = 0; i < len; i++) {
		if(items[i].id == id) {
			idx = i;
			if(items[i].data != NULL) {
				PD->system->removeMenuItem(items[i].data);
			}
			break;
		}
	}

	// Not found → nothing to remove (or assert if you prefer)
	if(idx == -1) {
		return;
	}

	// Shift elements left to fill the gap
	for(ssize i = idx; i < len - 1; i++) {
		items[i] = items[i + 1];
	}

	// Clear last element (optional, for safety/debug)
	mclr_struct(&items[len - 1]);

	PD_STATE.menu.len--;
}

void
sys_menu_clr(void)
{
	mclr_array(PD_STATE.menu.items);
	PD_STATE.menu.len = 0;
	PD_STATE.menu.idx = 0;
	PD->system->removeAllMenuItems();
}

struct str8
sys_base_path(void)
{
	str8 res = str8_lit("");
	return res;
}

str8
sys_exe_path(void)
{
	str8 res = str8_lit("");
	return res;
}

void
sys_set_menu_image(struct tex tex, i32 x_offset)
{
	if(tex.px1b == NULL) {
		PD->system->setMenuImage(NULL, x_offset);
		return;
	}

	int bw, bh, bb;
	u8 *mk = NULL;
	u8 *px = NULL;

	PD->graphics->getBitmapData(
		PD_STATE.menu_bitmap,
		&bw,
		&bh,
		&bb,
		&mk,
		&px);

	if(tex.fmt == TEX_FMT_1B_OPAQUE) {
		if(mk != NULL) {
			mset(mk, 0xFF, bb * bh);
		}
		tex_opaque_to_pdi(tex, px, bw, bh, bb);
	} else {
		tex_mask_to_pdi(tex, px, mk, bw, bh, bb);
	}
	PD->system->setMenuImage(PD_STATE.menu_bitmap, x_offset);
}

void
sys_set_app_name(str8 value)
{
}

void
sys_fullscreen_set(b32 enabled)
{
}

b32
sys_fullscreen_get(void)
{
	return true;
}

void
sys_quit(void)
{
	PD->system->exitToLauncher();
}

void
sys_restart_request(void)
{
}

struct sys_opts *
sys_opts_get(void)
{
	return &PD_STATE.opts;
}

void
sys_opts_save(void)
{
}

str8
sys_opts_path_get(struct alloc alloc)
{
	return str8_zero();
}

b32
sys_video_opts_supported(const struct sys_video_opts *video)
{
	return false;
}

void
sys_video_opts_set(const struct sys_video_opts *video)
{
}

struct sys_process_info *
sys_process_info(void)
{
	return &PD_STATE.process_info;
}

str8
sys_get_current_path(struct alloc alloc)
{
	return str8_cpy_push(alloc, str8_lit(""));
}

b32
sys_make_dir(str8 path)
{
	// TODO: use sys-scratch for the temporary path buffer.
	char path_copy[1024];
	dbg_assert(path.size < sizeof(path_copy));
	if(!path.str || path.size == 0 || path.size >= sizeof(path_copy)) { return false; }
	memcpy(path_copy, path.str, (usize)path.size);
	path_copy[path.size] = 0;

	b32 result = false;
	if(PD->file->mkdir(path_copy) == 0) {
		result = true;
	} else {
		// match windows behavior
		FileStat pd_stat = {0};
		result           = PD->file->stat(path_copy, &pd_stat) == 0 && pd_stat.isdir;
	}
	return result;
}

static inline u32
sys_pd_sec_to_us(f32 sec)
{
	// (u32)(sec * MILLION_F32) is UB once sec exceeds ~4295
	// Clamp instead of relying on ARM's saturating VCVT.
	if(sec <= 0.0f) { return 0; }
	if(sec >= (f32)PD_SEC_TO_US_MAX) { return PD_SEC_TO_US_MAX * MILLION_U32; }
	return (u32)(sec * MILLION_F32 + 0.5f);
}

static void
sys_pd_msg_serial(const char *data)
{
	if(data == NULL) { return; }
	log_info("pd", "serial message: %s", data);
	sys_msg_push_internal(str8_cstr((char *)data));
}

void
sys_msg_backend_ini(void)
{
	PD->system->setSerialMessageCallback(sys_pd_msg_serial);
}

void
sys_audio_lock(void)
{
}

void
sys_audio_unlock(void)
{
}

void
sys_audio_set_volume(f32 vol)
{
}

f32
sys_audio_get_volume(void)
{
	return PD->system->getVolume();
}

// NOLINTBEGIN(readability-identifier-naming)
// make ARM linker shut up about things we aren't using (nosys lib issues):
void
_close(void)
{
}

void
_lseek(void)
{
}

void
_read(void)
{
}

void
_write(void)
{
}

void
_fstat(void)
{
}

void
_getpid(void)
{
}

void
_isatty(void)
{
}

void
_kill(void)
{
}
// NOLINTEND(readability-identifier-naming)
// end ARM linker warning hack
//
//

void
sys_log_to_console(u32 log_level, str8 message)
{
	if(log_level == SYS_LOG_LEVEL_PANI) {
		// NUL guard: panic may fire before eventHandler wired PD.
		if(PD && PD->system && PD->system->error) {
			PD->system->error("%s", (const char *)message.str);
		}
	} else {
		PD_SYS_LOG_TO_CONSOLE("%s", (const char *)message.str);
	}
}

void
sys_abort(void)
{
	if(PD && PD->system && PD->system->error) { PD->system->error(""); }
}
