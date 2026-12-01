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

static int picture_ready(int hard)
{
    if (ff_h264_mb_export_status() != 0 || ff_h264_mb_export_is_cabac() || ff_h264_mb_export_count() > 0)
        return 1;
    return hard;
}

static void finish_picture(void)
{
    const char *text = status_text(ff_h264_mb_export_status());
    if (text)
        fail(text);
    if (log_kind == 1)
        fail("暂不支持片组");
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
    if (argc != 3)
        fail("没有这一帧");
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
            if (ret == 0)
                av_frame_unref(frame);
            else if (ret < 0 && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF)
                hard = 1;
        }
        if (!picture_ready(hard))
            continue;
        if (seen == frame_index)
            finish_picture();
        seen++;
    }

    if (log_kind == 1)
        fail("暂不支持片组");
    if (log_kind == 2)
        fail("暂不支持分段 MP4");
    fail("没有这一帧");
    return 1;
}
