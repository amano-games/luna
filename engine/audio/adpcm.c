#include "adpcm.h"
#include "base/mathfunc.h"
#include "base/intrin.h"
#include "base/utils.h"

static i32 adpcm_step(u8 step, i16 *history, i16 *step_size);

static const u8 ADPCM_T_STEP[8] = {57, 57, 57, 57, 77, 102, 128, 153};

static inline void
adpcm_dec_step(struct adpcm_dec *dec)
{
	dec->pos++;
	if(!dec->nibble) {
		dec->curr_byte = dec->data[dec->data_pos++];
	}
	u32 b = (dec->curr_byte << dec->nibble) >> 4;
	dec->nibble ^= 4;

	i32 s            = (i32)(b & 7);
	i32 d            = ((1 + (s << 1)) * dec->step_size) >> 3;
	i32 v            = ssat_i16(dec->history + ((b & 8) ? -d : +d));
	dec->step_size   = clamp_i32((ADPCM_T_STEP[s] * dec->step_size) >> 6, 127, 24576);
	dec->history     = v;
	dec->curr_sample = v;
}

void
adpcm_reset_to_start(struct adpcm *adpcm)
{
	adpcm->dec = (struct adpcm_dec){
		.data      = adpcm->dec.data,
		.step_size = 127,
	};
	adpcm->pos_pitched = 0;
}

void
adpcm_set_pitch(struct adpcm *adpcm, i32 pitch_q8)
{
	if(pitch_q8 <= 1) return;
	adpcm->pitch_q8    = pitch_q8;
	adpcm->ipitch_q8   = (256 << 8) / adpcm->pitch_q8;
	adpcm->len_pitched = (adpcm->len * adpcm->pitch_q8) >> 8;

	// highest position in pitched len shall not be out of bounds
	dbg_assert((((adpcm->len_pitched - 1) * adpcm->ipitch_q8) >> 8) < adpcm->len);
}

void
adpcm_playback_nonpitch_silent(struct adpcm *adpcm, i32 len)
{
	adpcm->pos_pitched += len;
	dbg_assert(adpcm->pos_pitched < adpcm->len);
	struct adpcm_dec dec = adpcm->dec;
	while(dec.pos < adpcm->pos_pitched) {
		adpcm_dec_step(&dec);
	}
	adpcm->dec = dec;
}

// TODO: Support stereo
void
adpcm_playback(struct adpcm *adpcm, i16 *lb, i16 *rb, i32 len)
{
	struct adpcm_dec dec = adpcm->dec;
	u32 pos_pitched      = adpcm->pos_pitched;
	u32 ipitch_q8        = adpcm->ipitch_q8;
	i32 vol_q8           = adpcm->vol_q8;

	for(i32 i = 0; i < len; i++) {
		u32 p = (++pos_pitched * ipitch_q8) >> 8;
		dbg_assert(p < adpcm->len);
		while(dec.pos < p) {
			adpcm_dec_step(&dec);
		}
		i32 v = (dec.curr_sample * vol_q8) >> 8;
		lb[i] = (i16)ssat_i16((i32)lb[i] + v);
	}

	adpcm->pos_pitched = pos_pitched;
	adpcm->dec         = dec;
}

void
adpcm_playback_nonpitch(struct adpcm *adpcm, i16 *lb, i16 *rb, i32 len)
{
	dbg_assert(adpcm->dec.pos + (u32)len < adpcm->len);
	struct adpcm_dec dec = adpcm->dec;
	i32 vol_q8           = adpcm->vol_q8;
	adpcm->pos_pitched   = adpcm->pos_pitched + len;

	for(i32 i = 0; i < len; i++) {
		adpcm_dec_step(&dec);
		i32 v = (dec.curr_sample * vol_q8) >> 8;
		lb[i] = (i16)ssat_i16((i32)lb[i] + v);
	}

	adpcm->dec = dec;
}

// an ADPCM function to advance the sample decoding
// github.com/superctr/adpcm/blob/master/ymb_codec.c
static i32
adpcm_step(u8 step, i16 *history, i16 *step_size)
{
	i32 s      = step & 7;
	i32 d      = ((1 + (s << 1)) * *step_size) >> 3;
	i32 v      = ssat_i16((i32)*history + ((step & 8) ? -d : +d));
	*step_size = clamp_i32((ADPCM_T_STEP[s] * *step_size) >> 6, 127, 24576);
	*history   = v;
	return v;
}

// https://github.com/superctr/adpcm/blob/7736b178f4fb722d594c6ebdfc1ddf1af2ec81f7/adpcm.c#L156
void
adpcm_i16_encode(i16 *buffer, u8 *out_buffer, usize sample_count)
{
	i16 step_size = 127;
	i16 history   = 0;
	u8 buf_sample = 0;
	u8 nibble     = 0;
	u32 adpcm_sample;

	for(usize i = 0; i < sample_count; i++) {
		// we remove a few bits of accuracy to reduce some noise.
		i32 step     = ((buffer[i]) & -8) - history;
		adpcm_sample = (ABS(step) << 16) / (step_size << 14);
		adpcm_sample = MIN(adpcm_sample, 7);

		if(step < 0) {
			adpcm_sample |= 8;
		}

		if(nibble) {
			*out_buffer++ = buf_sample | (adpcm_sample & 15);
		} else {
			buf_sample = (adpcm_sample & 15) << 4;
		}

		nibble ^= 1;
		adpcm_step(adpcm_sample, &history, &step_size);
	}
	// On odd number of samples write the last nibble
	if(nibble) {
		*out_buffer++ = buf_sample;
	}
}

void
adpcm_decode(i16 *buffer, u8 *out_buffer, usize len)
{

	i16 step_size = 127;
	i16 history   = 0;
	u8 nibble     = 0;

	for(usize i = 0; i < len; i++) {
		i8 step = (*(i8 *)buffer) << nibble;
		step >>= 4;
		if(nibble)
			buffer++;
		nibble ^= 4;
		*out_buffer++ = adpcm_step(step, &history, &step_size);
	}
}
