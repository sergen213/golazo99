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

struct MadVideoDecoder::Impl {
    std::span<const std::uint8_t> data;
    const Mad* mad;
    std::unique_ptr<AVCodecContext, void (*)(AVCodecContext*)> ctx{nullptr, [](AVCodecContext* p) { avcodec_free_context(&p); }};
    std::unique_ptr<AVPacket, void (*)(AVPacket*)> pkt{av_packet_alloc(), [](AVPacket* p) { av_packet_free(&p); }};
    std::unique_ptr<AVFrame, void (*)(AVFrame*)> frame{av_frame_alloc(), [](AVFrame* p) { av_frame_free(&p); }};
    std::unique_ptr<SwsContext, void (*)(SwsContext*)> sws{nullptr, sws_freeContext};
    std::size_t sent = 0;
    int index = 0;
    bool flushed = false;

    [[noreturn]] static void fail(const char* what, int err) {
        char buf[128] = {};
        av_strerror(err, buf, sizeof buf);
        throw FormatError(std::format("MAD video: {}: {}", what, buf));
    }
    bool receive(VideoFrame& out) {
        int e = avcodec_receive_frame(ctx.get(), frame.get());
        if (e == AVERROR(EAGAIN) || e == AVERROR_EOF) return false;
        if (e < 0) fail("decode", e);
        out.index = index++, out.width = frame->width, out.height = frame->height;
        out.rgba.resize(std::size_t(frame->width) * frame->height * 4);
        sws.reset(sws_getCachedContext(sws.release(), frame->width, frame->height, AVPixelFormat(frame->format), frame->width,
                                       frame->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr));
        if (!sws) throw FormatError("swscale context failed");
        std::uint8_t* dst[1] = {out.rgba.data()};
        int stride[1] = {frame->width * 4};
        sws_scale(sws.get(), frame->data, frame->linesize, 0, frame->height, dst, stride);
        return true;
    }
};

MadVideoDecoder::MadVideoDecoder(std::span<const std::uint8_t> data, const Mad& mad) : impl_(std::make_unique<Impl>()) {
    impl_->data = data, impl_->mad = &mad;
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MAD);
    if (!codec) throw FormatError("MAD video: this FFmpeg has no eamad decoder");
    impl_->ctx.reset(avcodec_alloc_context3(codec));
    if (int e = avcodec_open2(impl_->ctx.get(), codec, nullptr); e < 0) Impl::fail("open decoder", e);
}
MadVideoDecoder::~MadVideoDecoder() = default;

bool MadVideoDecoder::next(VideoFrame& out) {
    auto& m = *impl_;
    for (;;) {
        if (m.receive(out)) return true;
        if (m.flushed) return false;
        if (m.sent == m.mad->frames.size()) {
            avcodec_send_packet(m.ctx.get(), nullptr);
            m.flushed = true;
            continue;
        }
        const auto& f = m.mad->frames[m.sent];
        if (f.offset + f.size > m.data.size()) throw FormatError("MAD video: frame chunk past end of data");
        // The decoder expects the whole chunk including its 8-byte header (as FFmpeg's demuxer passes it).
        if (int e = av_new_packet(m.pkt.get(), int(f.size)); e < 0) Impl::fail("packet", e);
        std::copy_n(m.data.begin() + std::ptrdiff_t(f.offset), f.size, m.pkt->data);
        m.pkt->pts = std::int64_t(m.sent++);
        if (f.type == 'k') m.pkt->flags |= AV_PKT_FLAG_KEY;
        int e = avcodec_send_packet(m.ctx.get(), m.pkt.get());
        av_packet_unref(m.pkt.get());
        if (e < 0) Impl::fail("send packet", e);
    }
}
#else
bool madVideoSupported() { return false; }

struct MadVideoDecoder::Impl {};
MadVideoDecoder::MadVideoDecoder(std::span<const std::uint8_t>, const Mad&) {
    throw FormatError("built without FFmpeg (F99_WITH_FFMPEG): MAD video frames cannot be decoded");
}
MadVideoDecoder::~MadVideoDecoder() = default;
bool MadVideoDecoder::next(VideoFrame&) { return false; }
#endif

void decodeMadVideo(std::span<const std::uint8_t> data, const Mad& mad, const std::function<bool(const VideoFrame&)>& onFrame) {
    MadVideoDecoder dec(data, mad);
    VideoFrame f;
    while (dec.next(f))
        if (!onFrame(f)) return;
}

} // namespace f99::formats
