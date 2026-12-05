#pragma once

#include "base/types.h"
#include "engine/assets/asset-db.h"

#include "engine/assets/pck.h"
#include "engine/gfx/gfx.h"
#include "base/mem.h"
#include "base/marena.h"
#include "sys/sys-io.h"
#include "tools/asset/asset-defs.h"

struct assets {
	struct asset_db db;

	struct pck_desc pck;
	void *pck_ht;
	struct sys_file_watch pck_watch;

	struct marena marena;
	struct alloc alloc;
};

struct asset_stream {
	struct pck_desc pck;
	struct pck_file *file;
	ssize cursor;
	b32 open;
};

extern struct assets ASSETS;
struct alloc assets_allocator(struct assets *assets);

void assets_ini(struct alloc alloc, usize size);
void assets_pck_ini(struct alloc scratch, str8 path);
void assets_pck_close(void);

struct asset_blob asset_blob_from_handle(struct alloc alloc, struct asset_handle handle);
struct asset_blob asset_blob_read(struct alloc alloc, str8 path);
i32 asset_file_read_ex(str8 path, u8 *dest, ssize start, ssize len);

b32 asset_stream_open(struct asset_stream *s, struct asset_handle handle);
void asset_stream_close(struct asset_stream *s);
b32 asset_stream_is_open(struct asset_stream *s);
i32 asset_stream_read(struct asset_stream *s, void *dest, ssize len);
void asset_stream_seek(struct asset_stream *s, ssize off);

struct tex asset_tex(i32 id);
struct tex asset_tex_from_handle(struct alloc alloc, struct alloc scratch, struct asset_handle handle);
struct tex asset_tex_read(struct alloc alloc, struct alloc scratch, str8 path);
i32 asset_tex_load(struct alloc scratch, str8 path, struct tex *tex);
i32 asset_tex_get_id(str8 path);
i32 asset_atlas_load(struct alloc scratch, str8 tex_path, struct tex tex);
i32 asset_ani_load(struct alloc scratch, str8 tex_path);

struct fnt asset_fnt(i32 id);
i32 asset_fnt_load(struct alloc scratch, str8 path, struct fnt *fnt);
i32 asset_fnt_get_id(str8 path);

struct snd asset_snd(i32 id);
struct snd asset_snd_from_handle(struct alloc alloc, struct asset_handle handle);
struct snd asset_snd_read(struct alloc alloc, str8 path);
i32 asset_snd_load(str8 path, struct snd *snd);
i32 asset_snd_get_id(str8 path);

struct bet asset_bet(i32 id);
i32 asset_bet_load(struct alloc scratch, str8 path, struct bet *bet);
i32 asset_bet_get_id(str8 path);

struct tex_rec asset_tex_rec(i32 id, i32 x, i32 y, i32 w, i32 h);
struct tex_rec asset_tex_cell_rec(i32 id, struct tex_atlas atlas, i32 cell);
struct tex_patch asset_tex_patch(i32 id, i32 x, i32 y, i32 w, i32 h, i32 ml, i32 mr, i32 mt, i32 mb);

static inline v2_i32
tex_atlas_cell_pos(struct tex_atlas atlas, i32 cell)
{
	v2_i32 res = {0};
	if(atlas.dir == TEX_ATLAS_DIR_VERTICAL) {
		res.y = cell * atlas.cell_h;
	} else {
		res.x = cell * atlas.cell_w;
	}
	return res;
}

static inline i32
tex_atlas_cell_count(struct tex_atlas atlas, struct tex tex)
{
	if(atlas.cell_w == 0 || atlas.cell_h == 0) { return 1; }
	if(atlas.dir == TEX_ATLAS_DIR_VERTICAL) { return tex.h / atlas.cell_h; }
	return tex.w / atlas.cell_w;
}

static inline void
tex_rec_cell_set(struct tex_rec *rec, enum tex_atlas_dir dir, i32 cell)
{
	if(dir == TEX_ATLAS_DIR_VERTICAL) {
		rec->r.x = 0;
		rec->r.y = cell * rec->r.h;
	} else {
		rec->r.x = cell * rec->r.w;
		rec->r.y = 0;
	}
}

static inline i32
tex_rec_cell_count(struct tex_rec rec, enum tex_atlas_dir dir)
{
	if(rec.r.w <= 0 || rec.r.h <= 0) { return 1; }
	if(dir == TEX_ATLAS_DIR_VERTICAL) { return rec.t.h / rec.r.h; }
	return rec.t.w / rec.r.w;
}

enum asset_type asset_path_get_type(str8 path);
str8 asset_path_to_full_path(struct alloc scratch, struct str8 path);
