/* Real authored P7 MP4 input test through FFmpeg 9.1 demux + dovi_split.
 * This verifies the producer's input path, not target device or rendering.
 */
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/opt.h>
#include <libavutil/version.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "P7 split check failed at %d: %s\n", __LINE__, #cond); exit(1); } } while (0)

static const AVPacketSideData *side(const AVCodecParameters *p, enum AVPacketSideDataType type)
{
    return av_packet_side_data_get(p->coded_side_data, p->nb_coded_side_data, type);
}

static AVDOVIDecoderConfigurationRecord conf(const AVCodecParameters *p)
{
    const AVPacketSideData *sd = side(p, AV_PKT_DATA_DOVI_CONF);
    CHECK(sd && sd->size >= sizeof(AVDOVIDecoderConfigurationRecord));
    AVDOVIDecoderConfigurationRecord out;
    memcpy(&out, sd->data, sizeof(out));
    return out;
}

static AVBSFContext *make_filter(AVStream *st, const char *mode)
{
    AVBSFContext *ctx = NULL;
    const AVBitStreamFilter *bsf = av_bsf_get_by_name("dovi_split");
    CHECK(bsf && av_bsf_alloc(bsf, &ctx) >= 0);
    CHECK(avcodec_parameters_copy(ctx->par_in, st->codecpar) >= 0);
    ctx->time_base_in = st->time_base;
    CHECK(av_opt_set(ctx->priv_data, "mode", mode, 0) >= 0);
    CHECK(av_bsf_init(ctx) >= 0);
    return ctx;
}

static int count_nals(const AVPacket *pkt, const AVCodecParameters *par, int want_rpu, int want_outer_el)
{
    CHECK(par->extradata_size >= 23 && par->extradata[0] == 1);
    int length_size = (par->extradata[21] & 3) + 1;
    int offset = 0, rpu = 0, outer_el = 0, vcl = 0;
    while (offset < pkt->size) {
        CHECK(pkt->size - offset >= length_size);
        unsigned length = 0;
        for (int j = 0; j < length_size; ++j)
            length = (length << 8) | pkt->data[offset++];
        CHECK(length >= 2 && length <= (unsigned)(pkt->size - offset));
        int type = (pkt->data[offset] >> 1) & 63;
        vcl += type < 32;
        rpu += type == 62;
        outer_el += type == 63;
        offset += length;
    }
    CHECK(offset == pkt->size && vcl > 0);
    CHECK(rpu == want_rpu && (outer_el > 0) == want_outer_el);
    return vcl;
}

static void split_packet(AVBSFContext *ctx, AVPacket *original, int keep_rpu)
{
    AVPacket *in = av_packet_clone(original);
    AVPacket *out = av_packet_alloc();
    CHECK(in && out && av_bsf_send_packet(ctx, in) >= 0);
    CHECK(av_bsf_receive_packet(ctx, out) >= 0);
    CHECK(out->pts == original->pts && out->dts == original->dts &&
          out->duration == original->duration);
    count_nals(out, ctx->par_out, keep_rpu, 0);
    av_packet_free(&in);
    av_packet_free(&out);
}

static void verify(const char *name)
{
    AVFormatContext *input = NULL;
    CHECK(avformat_open_input(&input, name, NULL, NULL) >= 0);
    CHECK(input->nb_streams == 1);
    AVStream *st = input->streams[0];
    AVCodecParameters *codec = st->codecpar;
    CHECK(codec->codec_id == AV_CODEC_ID_HEVC && codec->width == 3840 && codec->height == 2160);
    AVDOVIDecoderConfigurationRecord original = conf(codec);
    CHECK(original.dv_profile == 7 && original.bl_present_flag &&
          original.el_present_flag && original.rpu_present_flag);
    const AVPacketSideData *el_conf = side(codec, AV_PKT_DATA_HEVC_CONF);
    CHECK(el_conf && el_conf->size >= 23);

    AVBSFContext *bl = make_filter(st, "bl_rpu");
    AVBSFContext *el = make_filter(st, "el");
    AVDOVIDecoderConfigurationRecord bc = conf(bl->par_out), ec = conf(el->par_out);
    CHECK(bc.bl_present_flag && !bc.el_present_flag && bc.rpu_present_flag);
    CHECK(!ec.bl_present_flag && ec.el_present_flag && !ec.rpu_present_flag);
    CHECK(bl->par_out->width == 3840 && bl->par_out->height == 2160);
    CHECK(el->par_out->width == 1920 && el->par_out->height == 1080);
    CHECK((size_t)el->par_out->extradata_size == el_conf->size &&
          !memcmp(el->par_out->extradata, el_conf->data, el_conf->size));
    CHECK(!side(bl->par_out, AV_PKT_DATA_HEVC_CONF) &&
          !side(el->par_out, AV_PKT_DATA_HEVC_CONF));

    AVPacket *packet = av_packet_alloc();
    CHECK(packet);
    int n = 0, status;
    int64_t previous = AV_NOPTS_VALUE;
    while ((status = av_read_frame(input, packet)) >= 0) {
        CHECK(packet->stream_index == 0 && packet->pts != AV_NOPTS_VALUE &&
              packet->dts != AV_NOPTS_VALUE && packet->duration > 0);
        CHECK(previous == AV_NOPTS_VALUE || packet->pts > previous);
        previous = packet->pts;
        count_nals(packet, codec, 1, 1);
        split_packet(bl, packet, 1);
        split_packet(el, packet, 0);
        n++;
        av_packet_unref(packet);
    }
    CHECK(status == AVERROR_EOF && n == 24);
    printf("PASS %s: %d packets BL+RPU 3840x2160 / EL 1920x1080, hvcE and timing verified\n", name, n);
    av_packet_free(&packet);
    av_bsf_free(&bl);
    av_bsf_free(&el);
    avformat_close_input(&input);
}

int main(int argc, char **argv)
{
    CHECK(argc == 3 && avcodec_version() == AV_VERSION_INT(63,24,100));
    verify(argv[1]);
    verify(argv[2]);
    return 0;
}
