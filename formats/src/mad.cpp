#include "f99/formats/mad.hpp"
#include "f99/bytes.hpp"
#include <algorithm>
#include <format>
#include <memory>

#ifdef F99_HAVE_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}
#endif

namespace f99::formats {

std::uint64_t Mad::durationMs() const {
    std::uint64_t t = 0;
    for (auto& f : frames) t += f.durationMs;
    return t;
}

Mad Mad::parse(std::span<const std::uint8_t> data) {
    Mad m;
    std::size_t o = 0;
    while (o + 8 <= data.size()) {
        ByteReader r(data, o);
        std::uint32_t t = r.u32be(), size = r.u32le();
        if (size < 8 || o + size > data.size()) throw FormatError(std::format("MAD chunk at {}: bad size {}", o, size));
        if ((t & 0xFFFFFF00u) == 0x4D414400u) { // "MAD?"
            char type = char(t & 0xFF);
            if (type != 'k' && type != 'm' && type != 'e') throw FormatError(std::format("unknown MAD chunk MAD{} at {}", type, o));
            if (size < 26) throw FormatError(std::format("MAD frame at {} too short", o));
            r.seek(o + 14);
            MadFrame f{o, size, type, r.u16le(), 0, 0};
            f.width = r.u16le();
            f.height = r.u16le();
            m.frames.push_back(f);
        } else if (t == 0x5343486C) { // "SCHl": stream blocks are interleaved with the frames
            if (m.audio) throw FormatError("MAD with more than one audio stream");
            m.audio = parseSchl(data, o);
        } else if (t != 0x5343436C && t != 0x5343446C && t != 0x5343456C) { // SCCl/SCDl/SCEl
            throw FormatError(std::format("unexpected chunk {:08x} in MAD at {}", t, o));
        }
        o += size;
    }
    if (o != data.size()) throw FormatError("MAD: trailing bytes");
    if (m.frames.empty() || m.frames.front().type != 'k') throw FormatError("MAD does not start with a key frame");
    return m;
}

#ifdef F99_HAVE_FFMPEG
bool madVideoSupported() { return true; }

void decodeMadVideo(std::span<const std::uint8_t> data, const Mad& mad, const std::function<bool(const VideoFrame&)>& onFrame) {
    auto fail = [&](const char* what, int err) {
        char buf[128] = {};
        av_strerror(err, buf, sizeof buf);
        throw FormatError(std::format("MAD video: {}: {}", what, buf));
    };
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MAD);
    if (!codec) throw FormatError("MAD video: this FFmpeg has no eamad decoder");
    std::unique_ptr<AVCodecContext, void (*)(AVCodecContext*)> ctx(avcodec_alloc_context3(codec), [](AVCodecContext* p) { avcodec_free_context(&p); });
    if (int e = avcodec_open2(ctx.get(), codec, nullptr); e < 0) fail("open decoder", e);
    std::unique_ptr<AVPacket, void (*)(AVPacket*)> pkt(av_packet_alloc(), [](AVPacket* p) { av_packet_free(&p); });
    std::unique_ptr<AVFrame, void (*)(AVFrame*)> frame(av_frame_alloc(), [](AVFrame* p) { av_frame_free(&p); });
    std::unique_ptr<SwsContext, void (*)(SwsContext*)> sws(nullptr, sws_freeContext);
    int index = 0;
    bool stop = false;
    auto drain = [&] {
        for (;;) {
            int e = avcodec_receive_frame(ctx.get(), frame.get());
            if (e == AVERROR(EAGAIN) || e == AVERROR_EOF) return;
            if (e < 0) fail("decode", e);
            VideoFrame out{index++, frame->width, frame->height, std::vector<std::uint8_t>(std::size_t(frame->width) * frame->height * 4)};
            sws.reset(sws_getCachedContext(sws.release(), frame->width, frame->height, AVPixelFormat(frame->format), frame->width,
                                           frame->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr));
            if (!sws) throw FormatError("swscale context failed");
            std::uint8_t* dst[1] = {out.rgba.data()};
            int stride[1] = {frame->width * 4};
            sws_scale(sws.get(), frame->data, frame->linesize, 0, frame->height, dst, stride);
            if (!onFrame(out)) { stop = true; return; }
        }
    };
    for (std::size_t i = 0; i < mad.frames.size() && !stop; ++i) {
        const auto& f = mad.frames[i];
        if (f.offset + f.size > data.size()) throw FormatError("MAD video: frame chunk past end of data");
        // The decoder expects the whole chunk including its 8-byte header (as FFmpeg's demuxer passes it).
        if (int e = av_new_packet(pkt.get(), int(f.size)); e < 0) fail("packet", e);
        std::copy_n(data.begin() + std::ptrdiff_t(f.offset), f.size, pkt->data);
        pkt->pts = std::int64_t(i);
        if (f.type == 'k') pkt->flags |= AV_PKT_FLAG_KEY;
        int e = avcodec_send_packet(ctx.get(), pkt.get());
        av_packet_unref(pkt.get());
        if (e < 0) fail("send packet", e);
        drain();
    }
    if (!stop) {
        avcodec_send_packet(ctx.get(), nullptr);
        drain();
    }
}
#else
bool madVideoSupported() { return false; }

void decodeMadVideo(std::span<const std::uint8_t>, const Mad&, const std::function<bool(const VideoFrame&)>&) {
    throw FormatError("built without FFmpeg (F99_WITH_FFMPEG): MAD video frames cannot be decoded");
}
#endif

} // namespace f99::formats
