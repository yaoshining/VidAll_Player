/* Real authored P7 MP4 input test through FFmpeg 9.1 demux + dovi_split.
 * This verifies the producer's input path, not target device or rendering.
 */
#include <assert.h>
#include <stdbool.h>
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

enum { FRAME_COUNT = 24 };
struct decoded {
    AVCodecContext *ctx;
    int count, rpu, mel, fel, raw_residual_disabled;
    int64_t pts[FRAME_COUNT];
    int width, height;
    bool bl;
};

static void open_decoder(struct decoded *d, const AVBSFContext *split, bool bl)
{
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_HEVC);
    CHECK(codec && (d->ctx = avcodec_alloc_context3(codec)));
    CHECK(avcodec_parameters_to_context(d->ctx, split->par_out) >= 0);
    d->ctx->pkt_timebase = split->time_base_out;
    d->ctx->thread_count = 1;
    d->width = split->par_out->width;
    d->height = split->par_out->height;
    d->bl = bl;
    CHECK(avcodec_open2(d->ctx, codec, NULL) >= 0);
}

/* Match libplacebo v7.387.0's pl_map_dovi_metadata NLQ decision
 * (275f7dea27924cdd34ab2e6c20e448b6bc4fab65, utils/libav_internal.h).
 * MEL can carry LINEAR_DZ metadata with disable_residual_flag==0 but
 * identity/trivial NLQ, so that raw flag alone is not an FEL classifier. */
static bool nontrivial_nlq(const AVDOVIMetadata *dovi)
{
    const AVDOVIRpuDataHeader *h = av_dovi_get_header(dovi);
    const AVDOVIDataMapping *m = av_dovi_get_mapping(dovi);
    CHECK(h && m);
    if (h->disable_residual_flag || m->nlq_method_idc != AV_DOVI_NLQ_LINEAR_DZ)
        return false;
    CHECK(h->coef_log2_denom < 64);
    for (int i = 0; i < 3; i++) {
        const AVDOVINLQParams *p = &m->nlq[i];
        if (p->nlq_offset != 0 || p->vdr_in_max != (1ULL << h->coef_log2_denom) ||
            p->linear_deadzone_slope != 0 || p->linear_deadzone_threshold != 0)
            return true;
    }
    return false;
}

static int collect_decoded(struct decoded *d)
{
    AVFrame *frame = av_frame_alloc();
    CHECK(frame);
    int ret;
    while ((ret = avcodec_receive_frame(d->ctx, frame)) >= 0) {
        CHECK(d->count < FRAME_COUNT);
        CHECK(frame->width == d->width && frame->height == d->height);
        CHECK(frame->pts != AV_NOPTS_VALUE && (d->count == 0 ||
              frame->pts > d->pts[d->count - 1]));
        d->pts[d->count++] = frame->pts;
        const AVFrameSideData *metadata = av_frame_get_side_data(frame, AV_FRAME_DATA_DOVI_METADATA);
        if (metadata) {
            CHECK(d->bl && metadata->size >= sizeof(AVDOVIMetadata));
            const AVDOVIMetadata *dovi = (const AVDOVIMetadata *)metadata->data;
            const AVDOVIRpuDataHeader *header = av_dovi_get_header(dovi);
            CHECK(header);
            d->rpu++;
            d->raw_residual_disabled += !!header->disable_residual_flag;
            if (nontrivial_nlq(dovi))
                d->fel++;
            else
                d->mel++;
        }
        av_frame_unref(frame);
    }
    av_frame_free(&frame);
    CHECK(ret == AVERROR(EAGAIN) || ret == AVERROR_EOF);
    return ret;
}

static void split_packet(AVBSFContext *ctx, AVPacket *original, int keep_rpu,
                         struct decoded *d)
{
    AVPacket *in = av_packet_clone(original);
    AVPacket *out = av_packet_alloc();
    CHECK(in && out && av_bsf_send_packet(ctx, in) >= 0);
    CHECK(av_bsf_receive_packet(ctx, out) >= 0);
    CHECK(out->pts == original->pts && out->dts == original->dts &&
          out->duration == original->duration);
    count_nals(out, ctx->par_out, keep_rpu, 0);
    CHECK(avcodec_send_packet(d->ctx, out) >= 0);
    CHECK(collect_decoded(d) == AVERROR(EAGAIN));
    av_packet_free(&in);
    av_packet_free(&out);
}

static void verify(const char *name, bool want_fel)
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
    struct decoded bl_dec = {0}, el_dec = {0};
    open_decoder(&bl_dec, bl, true);
    open_decoder(&el_dec, el, false);
    int n = 0, status;
    int64_t expected_pts[FRAME_COUNT];
    int64_t previous = AV_NOPTS_VALUE;
    while ((status = av_read_frame(input, packet)) >= 0) {
        CHECK(packet->stream_index == 0 && packet->pts != AV_NOPTS_VALUE &&
              packet->dts != AV_NOPTS_VALUE && packet->duration > 0);
        CHECK(previous == AV_NOPTS_VALUE || packet->pts > previous);
        previous = packet->pts;
        count_nals(packet, codec, 1, 1);
        CHECK(n < FRAME_COUNT);
        expected_pts[n] = packet->pts;
        split_packet(bl, packet, 1, &bl_dec);
        split_packet(el, packet, 0, &el_dec);
        n++;
        av_packet_unref(packet);
    }
    CHECK(status == AVERROR_EOF && n == FRAME_COUNT);
    CHECK(avcodec_send_packet(bl_dec.ctx, NULL) >= 0 && collect_decoded(&bl_dec) == AVERROR_EOF);
    CHECK(avcodec_send_packet(el_dec.ctx, NULL) >= 0 && collect_decoded(&el_dec) == AVERROR_EOF);
    CHECK(bl_dec.count == n && el_dec.count == n);
    CHECK(!memcmp(bl_dec.pts, expected_pts, sizeof(expected_pts)) &&
          !memcmp(el_dec.pts, expected_pts, sizeof(expected_pts)));
    CHECK(bl_dec.rpu == n && el_dec.rpu == 0);
    CHECK(want_fel ? bl_dec.fel == n && !bl_dec.mel : bl_dec.mel == n && !bl_dec.fel);
    printf("PASS host software decode P7 %s: %d actual BL and EL frames, %d matched PTS, "
           "parsed_RPU=%d nontrivial_NLQ=%d inactive_NLQ=%d raw_disable_residual=%d, EOF both\n",
           want_fel ? "FEL" : "MEL", bl_dec.count, n, bl_dec.rpu, bl_dec.fel, bl_dec.mel, bl_dec.raw_residual_disabled);
    avcodec_free_context(&bl_dec.ctx);
    avcodec_free_context(&el_dec.ctx);
    printf("PASS %s: %d packets BL+RPU 3840x2160 / EL 1920x1080, hvcE and timing verified\n", name, n);
    av_packet_free(&packet);
    av_bsf_free(&bl);
    av_bsf_free(&el);
    avformat_close_input(&input);
}

int main(int argc, char **argv)
{
    CHECK(argc == 3 && avcodec_version() == AV_VERSION_INT(63,24,100));
    verify(argv[1], false);
    verify(argv[2], true);
    return 0;
}
