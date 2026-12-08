/*
 *			GPAC - Multimedia Framework C SDK
 *
 *  This file is part of GPAC / libsndfile decoder filter, based on libsndfile
 *  (https://github.com/libsndfile/libsndfile).
 *
 *  The whole file arrives as one packet and is handed to libsndfile through
 *  its virtual I/O interface, so nothing touches a file system. libsndfile
 *  recognises the container from its header, then converts whatever sample
 *  format it holds (8/16/24/32-bit integer, float, A-law/u-law, IMA/MS ADPCM,
 *  DPCM, G.72x, ALAC...) to 16-bit PCM.
 *
 *  Only the containers no other filter reads are claimed: VOC, 8SVX, W64,
 *  RF64, NIST SPHERE, IRCAM, AVR, PAF, XI and CAF. WAV, AIFF and AU go to
 *  their own filters, and .iff is left to librecoil (ILBM) - 8SVX files are
 *  matched on .8svx / .svx only.
 *
 *  libsndfile is built without its external codecs (FLAC, Vorbis, Opus, MPEG),
 *  which other filters already decode.
 */

#include <gpac/filters.h>
#include <gpac/constants.h>
#include <string.h>
#include <stdlib.h>

#include <sndfile.h>

#define SNDDEC_CHUNK_FRAMES 4096

typedef struct
{
	const u8 *data;
	sf_count_t size, pos;
} SNDMemReader;

typedef struct
{
	GF_FilterPid *ipid, *opid;
	SNDMemReader mem;
} GF_SNDDecCtx;

/* libsndfile's virtual I/O, over the packet in memory. */
static sf_count_t snd_get_filelen(void *user_data)
{
	return ((SNDMemReader *)user_data)->size;
}
static sf_count_t snd_seek(sf_count_t offset, int whence, void *user_data)
{
	SNDMemReader *r = (SNDMemReader *)user_data;
	sf_count_t target;
	switch (whence)
	{
	case SEEK_SET: target = offset; break;
	case SEEK_CUR: target = r->pos + offset; break;
	case SEEK_END: target = r->size + offset; break;
	default: return -1;
	}
	if ((target < 0) || (target > r->size))
		return -1;
	r->pos = target;
	return r->pos;
}
static sf_count_t snd_read(void *ptr, sf_count_t count, void *user_data)
{
	SNDMemReader *r = (SNDMemReader *)user_data;
	sf_count_t avail = r->size - r->pos;
	if (count > avail)
		count = avail;
	if (count > 0)
	{
		memcpy(ptr, r->data + r->pos, (size_t)count);
		r->pos += count;
	}
	return count;
}
static sf_count_t snd_write(const void *ptr, sf_count_t count, void *user_data)
{
	(void)ptr; (void)count; (void)user_data;
	return 0;
}
static sf_count_t snd_tell(void *user_data)
{
	return ((SNDMemReader *)user_data)->pos;
}

static SF_VIRTUAL_IO snd_vio = {snd_get_filelen, snd_seek, snd_read, snd_write, snd_tell};

static u64 snd_channel_layout(u32 channels)
{
	switch (channels)
	{
	case 1: return GF_AUDIO_CH_FRONT_CENTER;
	case 2: return GF_AUDIO_CH_FRONT_LEFT | GF_AUDIO_CH_FRONT_RIGHT;
	default: return 0;
	}
}

static GF_Err snddec_configure_pid(GF_Filter *filter, GF_FilterPid *pid, Bool is_remove)
{
	GF_SNDDecCtx *ctx = (GF_SNDDecCtx *)gf_filter_get_udta(filter);

	if (is_remove)
	{
		if (ctx->opid)
		{
			gf_filter_pid_remove(ctx->opid);
			ctx->opid = NULL;
		}
		ctx->ipid = NULL;
		return GF_OK;
	}
	if (!gf_filter_pid_check_caps(pid))
		return GF_NOT_SUPPORTED;

	ctx->ipid = pid;
	gf_filter_pid_set_framing_mode(pid, GF_TRUE);

	if (!ctx->opid)
		ctx->opid = gf_filter_pid_new(filter);

	/* Everything the graph needs is set here, before any data has been read:
	 * rate and channel count are placeholders, corrected in process() once
	 * libsndfile has parsed the header. */
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STREAM_TYPE, &PROP_UINT(GF_STREAM_AUDIO));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CODECID, &PROP_UINT(GF_CODECID_RAW));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_AUDIO_FORMAT, &PROP_UINT(GF_AUDIO_FMT_S16));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_SAMPLE_RATE, &PROP_UINT(44100));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_TIMESCALE, &PROP_UINT(44100));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_NUM_CHANNELS, &PROP_UINT(2));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CHANNEL_LAYOUT, &PROP_LONGUINT(GF_AUDIO_CH_FRONT_LEFT | GF_AUDIO_CH_FRONT_RIGHT));

	return GF_OK;
}

static GF_Err snddec_process(GF_Filter *filter)
{
	GF_FilterPacket *pck, *dst_pck;
	u8 *data, *output;
	u32 size, channels, sample_rate;
	u64 layout, done = 0, alloc_frames;
	SF_INFO info;
	SNDFILE *sf;
	s16 *pcm;
	GF_SNDDecCtx *ctx = (GF_SNDDecCtx *)gf_filter_get_udta(filter);

	pck = gf_filter_pid_get_packet(ctx->ipid);
	if (!pck)
	{
		if (gf_filter_pid_is_eos(ctx->ipid))
		{
			gf_filter_pid_set_eos(ctx->opid);
			return GF_EOS;
		}
		return GF_OK;
	}
	data = (u8 *)gf_filter_pck_get_data(pck, &size);
	if (!data || !size)
	{
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_IO_ERR;
	}

	ctx->mem.data = data;
	ctx->mem.size = size;
	ctx->mem.pos = 0;

	memset(&info, 0, sizeof(info));
	sf = sf_open_virtual(&snd_vio, SFM_READ, &info, &ctx->mem);
	if (!sf)
	{
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[SNDDec] %s\n", sf_strerror(NULL)));
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_NON_COMPLIANT_BITSTREAM;
	}
	if ((info.channels <= 0) || (info.samplerate <= 0))
	{
		sf_close(sf);
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_NON_COMPLIANT_BITSTREAM;
	}
	channels = (u32)info.channels;
	sample_rate = (u32)info.samplerate;

	/* Float and double sources are scaled to the 16-bit range by libsndfile;
	 * clipping keeps an out-of-range sample from wrapping around. */
	sf_command(sf, SFC_SET_CLIPPING, NULL, SF_TRUE);

	/* The frame count comes from the header and is normally exact, but some
	 * formats only estimate it: read in chunks and grow as needed. */
	alloc_frames = (info.frames > 0) ? (u64)info.frames : SNDDEC_CHUNK_FRAMES;
	pcm = (s16 *)gf_malloc((size_t)(alloc_frames * channels * sizeof(s16)));
	if (!pcm)
	{
		sf_close(sf);
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_OUT_OF_MEM;
	}
	while (1)
	{
		sf_count_t got;
		if (done + SNDDEC_CHUNK_FRAMES > alloc_frames)
		{
			s16 *grown;
			alloc_frames = done + SNDDEC_CHUNK_FRAMES;
			grown = (s16 *)gf_realloc(pcm, (size_t)(alloc_frames * channels * sizeof(s16)));
			if (!grown)
			{
				gf_free(pcm);
				sf_close(sf);
				gf_filter_pid_drop_packet(ctx->ipid);
				return GF_OUT_OF_MEM;
			}
			pcm = grown;
		}
		got = sf_readf_short(sf, pcm + done * channels, SNDDEC_CHUNK_FRAMES);
		if (got <= 0)
			break;
		done += (u64)got;
	}
	sf_close(sf);
	gf_filter_pid_drop_packet(ctx->ipid);

	if (!done)
	{
		gf_free(pcm);
		return GF_NON_COMPLIANT_BITSTREAM;
	}

	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_SAMPLE_RATE, &PROP_UINT(sample_rate));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_TIMESCALE, &PROP_UINT(sample_rate));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_NUM_CHANNELS, &PROP_UINT(channels));
	layout = snd_channel_layout(channels);
	if (layout)
		gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CHANNEL_LAYOUT, &PROP_LONGUINT(layout));
	else
		gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CHANNEL_LAYOUT, NULL);

	dst_pck = gf_filter_pck_new_alloc(ctx->opid, (u32)(done * channels * sizeof(s16)), &output);
	if (!dst_pck)
	{
		gf_free(pcm);
		return GF_OUT_OF_MEM;
	}
	memcpy(output, pcm, (size_t)(done * channels * sizeof(s16)));
	gf_free(pcm);

	gf_filter_pck_set_cts(dst_pck, 0);
	gf_filter_pck_set_sap(dst_pck, GF_FILTER_SAP_1);
	gf_filter_pck_set_duration(dst_pck, (u32)done);
	gf_filter_pck_send(dst_pck);

	gf_filter_pid_set_eos(ctx->opid);
	return GF_EOS;
}

static const GF_FilterCapability SNDDecCaps[] =
	{
		CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_FILE),
		CAP_STRING(GF_CAPS_INPUT, GF_PROP_PID_FILE_EXT, "voc|8svx|svx|w64|rf64|sph|nist|ircam|avr|paf|xi|caf"),
		CAP_STRING(GF_CAPS_INPUT, GF_PROP_PID_MIME, "audio/x-voc|audio/voc|audio/x-8svx|audio/8svx|audio/x-w64|audio/x-rf64|audio/x-nist|audio/x-sph|audio/x-ircam|audio/x-avr|audio/x-paf|audio/x-xi|audio/x-caf|audio/caf"),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_AUDIO),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_CODECID, GF_CODECID_RAW),
};

GF_FilterRegister SNDDecoderRegister = {
	.name = "snddec",
	GF_FS_SET_DESCRIPTION("libsndfile decoder")
		GF_FS_SET_HELP("This filter decodes VOC, 8SVX, W64, RF64, NIST SPHERE, IRCAM, AVR, PAF, XI and CAF audio using libsndfile.")
			.private_size = sizeof(GF_SNDDecCtx),
	SETCAPS(SNDDecCaps),
	.configure_pid = snddec_configure_pid,
	.process = snddec_process,
};

const GF_FilterRegister *EMSCRIPTEN_KEEPALIVE snddec_register(GF_FilterSession *session)
{
	return &SNDDecoderRegister;
}

#include "filter_register.h"
__attribute__((constructor))
void register_snddec(void) {
    gf_filter_auto_register("snddec", snddec_register);
}
