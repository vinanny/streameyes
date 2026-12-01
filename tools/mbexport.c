#include "h264_mb_export.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static int log_kind;
static int g_view = -1;

static void quiet_log(void *avcl, int level, const char *fmt, va_list vl)
{
    char line[1024];
    (void)avcl;
    if (level > AV_LOG_ERROR)
        return;
    vsnprintf(line, sizeof(line), fmt, vl);
    if (strstr(line, "FMO"))
        log_kind = 1;
    else if (log_kind == 0 && (strstr(line, "moov atom not found") || strstr(line, "moof")))
        log_kind = 2;
}

static void fail(const char *message)
{
    fprintf(stderr, "%s\n", message);
    exit(1);
}

static const char *status_text(int status)
{
    switch (status) {
    case H264_MB_FIELD:
        return "暂不支持场编码";
    case H264_MB_FMO:
        return "暂不支持片组";
    case H264_MB_FORMAT:
        return "暂不支持这种采样或位深";
    case H264_MB_SP:
        return "暂不支持 SP 片";
    default:
        return NULL;
    }
}

static const char *pred_name(int pred)
{
    if (pred == 1)
        return "帧间";
    if (pred == 2)
        return "跳过";
    if (pred == 3)
        return "PCM";
    return "帧内";
}

static const char *transform_name(int transform)
{
    if (transform == 1)
        return "8×8";
    if (transform == 2)
        return "无";
    return "4×4";
}

static void emit_json(void)
{
    const int cabac = ff_h264_mb_export_is_cabac();
    const int width = ff_h264_mb_export_width();
    const int height = ff_h264_mb_export_height();
    const int mb_w = ff_h264_mb_export_mb_width();
    const int mb_h = ff_h264_mb_export_mb_height();
    const int total = mb_w * mb_h;
    int i;
    int first = 1;

    if (width <= 0 || height <= 0)
        fail("码流提前结束");
    if (!cabac && (total <= 0 || ff_h264_mb_export_count() != total))
        fail("码流提前结束");

    printf("{\"width\":%d,\"height\":%d,\"cabac\":%s,\"blocks\":[",
           width, height, cabac ? "true" : "false");
    if (!cabac) {
        for (i = 0; i < total; i++) {
            const H264MbRec *rec = ff_h264_mb_export_at(i);
            int p;
            if (!rec || !rec->present)
                fail("码流提前结束");
            if (!first)
                putchar(',');
            first = 0;
            printf("{\"x\":%d,\"y\":%d,\"slice\":%d,\"pred\":\"%s\",\"coded\":%s,\"transform\":\"%s\",\"intra\":",
                   rec->x, rec->y, rec->slice, pred_name(rec->pred),
                   rec->coded ? "true" : "false", transform_name(rec->transform));
            if (rec->intra[0] == '\0')
                fputs("null", stdout);
            else
                printf("\"%s\"", rec->intra);
            fputs(",\"parts\":[", stdout);
            for (p = 0; p < rec->npart; p++) {
                const H264MbPart *part = &rec->parts[p];
                int r;
                if (p)
                    putchar(',');
                printf("{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"refs\":[",
                       part->x, part->y, part->w, part->h);
                for (r = 0; r < part->nref; r++) {
                    const H264MbRef *ref = &part->refs[r];
                    if (r)
                        putchar(',');
                    printf("{\"list\":%d,\"index\":%d,\"mvx\":%d,\"mvy\":%d}",
                           ref->list, ref->index, ref->mvx, ref->mvy);
                }
                fputs("]}", stdout);
            }
            fputs("]}", stdout);
        }
    }
    fputs("]}\n", stdout);
    fflush(stdout);
}

static int parse_view(const char *name)
{
    if (!strcmp(name, "predicted"))
        return 0;
    if (!strcmp(name, "unfiltered"))
        return 1;
    if (!strcmp(name, "residual"))
        return 2;
    if (!strcmp(name, "decoded"))
        return 3;
    return -1;
}

static void write_u32(unsigned value)
{
    unsigned char bytes[4];
    bytes[0] = (unsigned char)(value & 255u);
    bytes[1] = (unsigned char)((value >> 8) & 255u);
    bytes[2] = (unsigned char)((value >> 16) & 255u);
    bytes[3] = (unsigned char)((value >> 24) & 255u);
    if (fwrite(bytes, 1, 4, stdout) != 4)
        fail("无法打开文件");
}

static void copy_plane(uint8_t *dst, int dw, int dh, const uint8_t *src, int linesize, int x0, int y0)
{
    int row;
    const uint8_t *line = src + y0 * linesize + x0;
    for (row = 0; row < dh; row++) {
        memcpy(dst + row * dw, line, dw);
        line += linesize;
    }
}

static int copy_decoded(const AVFrame *frame, uint8_t *dst, int w, int h)
{
    int x0;
    int y0;
    int fw;
    int fh;
    int chroma_w;
    int chroma_h;
    if (!frame || frame->format != AV_PIX_FMT_YUV420P || !frame->data[0] || !frame->data[1] || !frame->data[2])
        return -1;
    x0 = (int)frame->crop_left;
    y0 = (int)frame->crop_top;
    fw = frame->width - (int)frame->crop_left - (int)frame->crop_right;
    fh = frame->height - (int)frame->crop_top - (int)frame->crop_bottom;
    if (fw != w || fh != h) {
        if (frame->width != w || frame->height != h)
            return -1;
        x0 = 0;
        y0 = 0;
    }
    if ((w & 1) || (h & 1) || (x0 & 1) || (y0 & 1))
        return -1;
    chroma_w = w / 2;
    chroma_h = h / 2;
    copy_plane(dst, w, h, frame->data[0], frame->linesize[0], x0, y0);
    copy_plane(dst + w * h, chroma_w, chroma_h, frame->data[1], frame->linesize[1], x0 / 2, y0 / 2);
    copy_plane(dst + w * h + chroma_w * chroma_h, chroma_w, chroma_h, frame->data[2], frame->linesize[2], x0 / 2, y0 / 2);
    return w * h * 3 / 2;
}

static void emit_i420(const AVFrame *decoded)
{
    const int width = ff_h264_mb_export_width();
    const int height = ff_h264_mb_export_height();
    const int full = ff_h264_mb_export_full_range();
    int need;
    uint8_t *buf;
    int wrote;

    if (width <= 0 || height <= 0 || (width & 1) || (height & 1))
        fail("码流提前结束");
    need = width * height * 3 / 2;
    buf = (uint8_t *)malloc((size_t)need);
    if (!buf)
        fail("无法打开文件");
    wrote = g_view == 3 ? copy_decoded(decoded, buf, width, height)
                        : ff_h264_mb_export_write_i420(g_view, buf, need);
    if (wrote != need) {
        free(buf);
        fail("码流提前结束");
    }
    write_u32((unsigned)width);
    write_u32((unsigned)height);
    write_u32(full ? 1u : 0u);
    if ((int)fwrite(buf, 1, (size_t)need, stdout) != need) {
        free(buf);
        fail("无法打开文件");
    }
    free(buf);
    fflush(stdout);
}

static int picture_ready(int hard)
{
    if (ff_h264_mb_export_status() != 0 || ff_h264_mb_export_is_cabac() || ff_h264_mb_export_count() > 0)
        return 1;
    return hard;
}

static void finish_picture(const AVFrame *decoded)
{
    const char *text = status_text(ff_h264_mb_export_status());
    if (text)
        fail(text);
    if (log_kind == 1)
        fail("暂不支持片组");
    if (g_view >= 0)
        emit_i420(decoded);
    else
        emit_json();
    exit(0);
}

int main(int argc, char **argv)
{
    AVFormatContext *fmt = NULL;
    AVCodecContext *ctx = NULL;
    const AVCodec *codec;
    AVPacket *pkt = NULL;
    AVFrame *frame = NULL;
    int video = -1;
    int frame_index;
    int seen = 0;
    int i;
    char *end = NULL;

#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
#endif
    if (argc == 4) {
        g_view = parse_view(argv[3]);
        if (g_view < 0)
            fail("没有这一帧");
    } else if (argc != 3) {
        fail("没有这一帧");
    }
    frame_index = (int)strtol(argv[2], &end, 10);
    if (end == argv[2] || *end != '\0' || frame_index < 0)
        fail("没有这一帧");

    av_log_set_callback(quiet_log);
    if (avformat_open_input(&fmt, argv[1], NULL, NULL) < 0) {
        if (log_kind == 2)
            fail("暂不支持分段 MP4");
        fail("无法打开文件");
    }
    if (avformat_find_stream_info(fmt, NULL) < 0)
        fail("无法打开文件");
    for (i = 0; i < (int)fmt->nb_streams; i++) {
        if (fmt->streams[i]->codecpar->codec_id == AV_CODEC_ID_H264) {
            video = i;
            break;
        }
    }
    if (video < 0) {
        const char *name = fmt->iformat ? fmt->iformat->name : "";
        if (strstr(name, "mov") || strstr(name, "mp4"))
            fail("这个 MP4 里没有 H.264 视频");
        fail("无法打开文件");
    }

    codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    ctx = avcodec_alloc_context3(codec);
    if (!codec || !ctx || avcodec_parameters_to_context(ctx, fmt->streams[video]->codecpar) < 0)
        fail("无法打开文件");
    ctx->thread_count = 1;
    ctx->thread_type = 0;
    if (avcodec_open2(ctx, codec, NULL) < 0)
        fail("无法打开文件");
    pkt = av_packet_alloc();
    frame = av_frame_alloc();
    if (!pkt || !frame)
        fail("无法打开文件");

    while (av_read_frame(fmt, pkt) >= 0) {
        int hard = 0;
        int ret;
        if (pkt->stream_index != video) {
            av_packet_unref(pkt);
            continue;
        }
        ff_h264_mb_export_reset();
        ret = avcodec_send_packet(ctx, pkt);
        av_packet_unref(pkt);
        if (ret < 0) {
            hard = 1;
        } else {
            ret = avcodec_receive_frame(ctx, frame);
            if (ret < 0 && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF)
                hard = 1;
        }
        if (!picture_ready(hard)) {
            if (ret == 0)
                av_frame_unref(frame);
            continue;
        }
        if (seen == frame_index)
            finish_picture(ret == 0 ? frame : NULL);
        if (ret == 0)
            av_frame_unref(frame);
        seen++;
    }

    if (log_kind == 1)
        fail("暂不支持片组");
    if (log_kind == 2)
        fail("暂不支持分段 MP4");
    fail("没有这一帧");
    return 1;
}
