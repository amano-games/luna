#pragma once

#include "base/base-inc.h"
#include "base/mem.h"
#include "lib/tex/tex.h"
#include "sys/sys-defs.h"
#include "sys/sys-os.h"

#if !defined(SYS_ORG_NAME)
#define SYS_ORG_NAME "amano"
#endif

#if !defined(SYS_APP_NAME)
#define SYS_APP_NAME "luna"
#endif

APP_INIT(app_init);
APP_TICK(app_tick);
APP_DRAW(app_draw);
APP_AUDIO(app_audio);
APP_VOID(app_close);
APP_VOID(app_pause);
APP_VOID(app_resume);
APP_VOID(app_stream_start);
APP_VOID(app_stream_end);
APP_MSG(app_msg);

struct app_mem sys_init_mem(ssize permanent, ssize transient, ssize align, b32 clear);

void sys_fnt_mono_set(struct fnt fnt);
struct fnt sys_fnt_mono_get(void);

void sys_ups_target_set(u32 value);
u32 sys_ups_target_get(void);
void sys_fps_target_set(u32 value);
u32 sys_fps_target_get(void);
u64 sys_dt_us_target_get(void);
void sys_dt_cap_us_set(u64 value);
u64 sys_dt_cap_us_get(void);
void sys_timing_reset(void);

void sys_internal_init(void);
i32 sys_internal_update(void);
void sys_internal_audio(i16 *lbuf, i16 *rbuf, i32 len);
void sys_internal_close(void);
void sys_internal_restart(void);
void sys_internal_frame_buffers_set(void);

#if SYS_HOT_RELOAD
void sys_internal_code_ini(struct alloc alloc);
void sys_internal_code_poll(void);
b32 sys_internal_code_building(void);
#endif

void sys_msg_set(str8 str);
void sys_internal_pause(void);
void sys_internal_resume(void);
void sys_internal_stream_start(void);
void sys_internal_stream_end(void);

void sys_blit_text(struct sys_data *sys, char *str, i32 tile_x, i32 tile_y);
void sys_prof_pause(void);
void sys_prof_resume(void);
void sys_prof_save_request(struct alloc alloc, b32 quit);
void sys_prof_aud_cb_add(u64 dt);

v2_i32 sys_resolution_get(void);
void sys_resolution_set(v2_i32 size);

// @per_os_impl Display (1-bit framebuffer)
void sys_1bit_invert(b32 i);
void *sys_1bit_buffer(void);
void *sys_dbg_buffer(void);
v4 sys_color_v4_get(enum gfx_col color);
void sys_color_v4_set(enum gfx_col color, v4 value);
u32 sys_color_u32_get(enum gfx_col color);
void sys_color_u32_set(enum gfx_col color, u32 value);

// @per_os_impl Audio
void sys_audio_set_volume(f32 vol);
f32 sys_audio_get_volume(void);

// @per_os_impl System menu / host chrome
i32 sys_menu_item_add(const char *title, void (*callback)(void *arg), void *arg);
i32 sys_menu_checkmark_add(const char *title, int val, void (*callback)(void *arg), void *arg);
i32 sys_menu_options_add(const char *title, const char **options, int count, void (*callback)(void *arg), void *arg);
int sys_menu_value(int id);
void sys_menu_value_set(int id, int value);
void sys_menu_item_remove(int id);
void sys_menu_clr(void);
void sys_set_menu_image(struct tex tex, i32 x_offset);
void sys_set_app_name(str8 value);
void sys_fullscreen_set(b32 enabled);
b32 sys_fullscreen_get(void);
void sys_quit(void);
void sys_restart_request(void);

// @per_os_impl Options
struct sys_opts;
struct sys_opts *sys_opts_get(void);
void sys_opts_save(void);
str8 sys_opts_path_get(struct alloc alloc);
struct sys_video_opts;
b32 sys_video_opts_supported(const struct sys_video_opts *video);
void sys_video_opts_set(const struct sys_video_opts *video);

#if OS_PLAYDATE
b32 sys_pd_reduce_flicker(void);
f32 sys_pd_crank_deg(void);
void sys_pd_update_rows(i32 from_incl, i32 to_incl);
#endif
