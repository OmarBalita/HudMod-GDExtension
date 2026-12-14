#include "audio/AudioDecoder.h"
#include <vector>

using namespace godot;

void AudioDecoder::_bind_methods() {
    ClassDB::bind_static_method(godot::StringName("AudioDecoder"), D_METHOD("create_data_from_path", "file_path"), &AudioDecoder::create_data_from_path);
    ClassDB::bind_method(D_METHOD("open", "file_path"), &AudioDecoder::open);
    ClassDB::bind_method(D_METHOD("close"), &AudioDecoder::close);
    ClassDB::bind_method(D_METHOD("get_duration"), &AudioDecoder::get_duration);
    ClassDB::bind_method(D_METHOD("seek", "seconds"), &AudioDecoder::seek);
    ClassDB::bind_method(D_METHOD("read", "frame_count"), &AudioDecoder::read);
}

AudioDecoder::AudioDecoder() {}
AudioDecoder::~AudioDecoder() { close(); }

TypedArray<PackedByteArray> AudioDecoder::create_data_from_path(const String &file_path) {
    TypedArray<PackedByteArray> result;
    
    const int TARGET_RATE = 48000;
    const AVSampleFormat TARGET_FMT = AV_SAMPLE_FMT_FLT;
    const AVChannelLayout TARGET_LAYOUT = AV_CHANNEL_LAYOUT_STEREO;
    const int TARGET_CHANNELS = 2;
    const int BYTES_PER_SAMPLE = av_get_bytes_per_sample(TARGET_FMT);
    const int FRAME_BYTES = TARGET_CHANNELS * BYTES_PER_SAMPLE;
    const int BYTE_RATE = TARGET_RATE * FRAME_BYTES;
    const int BITS_PER_SAMPLE = BYTES_PER_SAMPLE * 8;

    AVFormatContext *fmt_context = avformat_alloc_context();
    if (avformat_open_input(&fmt_context, file_path.utf8().get_data(), nullptr, nullptr) < 0) {
        UtilityFunctions::printerr("AudioDecoder: cannot open file: ", file_path);
        avformat_free_context(fmt_context);
        return result;
    }
    if (avformat_find_stream_info(fmt_context, nullptr) < 0) {
        UtilityFunctions::printerr("AudioDecoder: cannot read stream info");
        avformat_close_input(&fmt_context);
        return result;
    }

    struct TrackContext {
        AVCodecContext* dec = nullptr;
        SwrContext* swr = nullptr;
        int stream_idx = -1;
        std::vector<uint8_t> pcm;
    };
    
    std::vector<TrackContext> tracks;
    tracks.reserve(4);
    
    for (unsigned int i = 0; i < fmt_context->nb_streams; i++) {
        AVStream* stream = fmt_context->streams[i];
        AVCodecParameters* params = stream->codecpar;
        if (params->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        
        const AVCodec* codec = avcodec_find_decoder(params->codec_id);
        if (!codec) {
            UtilityFunctions::printerr("AudioDecoder: no decoder for stream ", (int)i);
            continue;
        }
        
        AVCodecContext* dec = avcodec_alloc_context3(codec);
        avcodec_parameters_to_context(dec, params);
        dec->thread_count = 0;
        dec->request_sample_fmt = TARGET_FMT;
        
        if (avcodec_open2(dec, codec, nullptr) < 0) {
            UtilityFunctions::printerr("AudioDecoder: avcodec_open2 failed, stream ", (int)i);
            avcodec_free_context(&dec);
            continue;
        }
        
        if (dec->ch_layout.nb_channels <= 0) {
            int nb_ch = params->ch_layout.nb_channels > 0 ? params->ch_layout.nb_channels : 2;
            av_channel_layout_default(&dec->ch_layout, nb_ch);
        }
        
        SwrContext* swr = nullptr;
        int ret = swr_alloc_set_opts2(
            &swr,
            &TARGET_LAYOUT, TARGET_FMT,  TARGET_RATE,
            &dec->ch_layout, dec->sample_fmt, dec->sample_rate,
            0, nullptr
        );
        if (ret < 0 || swr_init(swr) < 0) {
            UtilityFunctions::printerr("AudioDecoder: swr init failed, stream ", (int)i);
            swr_free(&swr);
            avcodec_free_context(&dec);
            continue;
        }

        std::vector<uint8_t> pcm;
        if (stream->duration > 0 && stream->time_base.den > 0) {
            const double duration_sec = (double)stream->duration * av_q2d(stream->time_base);
            pcm.reserve((size_t)(duration_sec * TARGET_RATE * FRAME_BYTES) + 4096);
        }

        tracks.push_back({ dec, swr, (int)i, std::move(pcm) });
    }
    
    if (tracks.empty()) {
        UtilityFunctions::printerr("AudioDecoder: no valid audio streams found");
        avformat_close_input(&fmt_context);
        return result;
    }
    
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    AVFrame* conv = av_frame_alloc();
    const int nb_tracks = (int)tracks.size();

    while (av_read_frame(fmt_context, packet) >= 0) {
        const int pkt_stream = packet->stream_index;
        
        for (int t = 0; t < nb_tracks; t++) {
            TrackContext &track = tracks[t];
            if (pkt_stream != track.stream_idx) continue;
            
            if (avcodec_send_packet(track.dec, packet) < 0) break;
            
            while (true) {
                int ret = avcodec_receive_frame(track.dec, frame);
                if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
                if (ret < 0) break;
                if (!frame->data[0] || frame->nb_samples <= 0) {
                    av_frame_unref(frame);
                    continue;
                }
                
                conv->format = TARGET_FMT;
                conv->ch_layout = TARGET_LAYOUT;
                conv->sample_rate = TARGET_RATE;
                conv->nb_samples = swr_get_out_samples(track.swr, frame->nb_samples);
                
                if (av_frame_get_buffer(conv, 0) < 0) { av_frame_unref(frame); break; }
                
                if (swr_convert_frame(track.swr, conv, frame) >= 0) {
                    const size_t byte_size = (size_t)conv->nb_samples * FRAME_BYTES;
                    const uint8_t *src = conv->extended_data[0];
                    track.pcm.insert(track.pcm.end(), src, src + byte_size);
                }
                
                av_frame_unref(frame);
                av_frame_unref(conv);
            }
            break;
        }
        av_packet_unref(packet);
    }
    
    for (int t = 0; t < nb_tracks; t++) {
        TrackContext &track = tracks[t];
        while (true) {
            conv->format      = TARGET_FMT;
            conv->ch_layout   = TARGET_LAYOUT;
            conv->sample_rate = TARGET_RATE;
            conv->nb_samples  = 4096;
            if (av_frame_get_buffer(conv, 0) < 0) break;
            int flushed = swr_convert_frame(track.swr, conv, nullptr);
            if (flushed <= 0) { av_frame_unref(conv); break; }
            const size_t byte_size = (size_t)conv->nb_samples * FRAME_BYTES;
            const uint8_t *src = conv->extended_data[0];
            track.pcm.insert(track.pcm.end(), src, src + byte_size);
            av_frame_unref(conv);
        }
        avcodec_flush_buffers(track.dec);
    }
    
    av_frame_free(&conv);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avformat_close_input(&fmt_context);
    
    result.resize(nb_tracks);
    
    for (int t = 0; t < nb_tracks; t++) {
        TrackContext &track = tracks[t];
        
        PackedByteArray pcm_out;
        pcm_out.resize((int64_t)track.pcm.size());
        memcpy(pcm_out.ptrw(), track.pcm.data(), track.pcm.size());
        
        result[t] = pcm_out;
        
        swr_free(&track.swr);
        avcodec_free_context(&track.dec);
    }
    
    return result;
}

bool AudioDecoder::open(const String &file_path) {
    close();
    
    if (avformat_open_input(&fmt_context, file_path.utf8().get_data(), nullptr, nullptr) < 0) {
        fmt_context = nullptr;
        return false;
    }
    if (avformat_find_stream_info(fmt_context, nullptr) < 0) { close(); return false; }
    
    for (unsigned int i = 0; i < fmt_context->nb_streams; i++) {
        AVCodecParameters* params = fmt_context->streams[i]->codecpar;
        if (stream_idx == -1 && params->codec_type == AVMEDIA_TYPE_AUDIO) {
            stream_idx = (int)i;
        } else {
            fmt_context->streams[i]->discard = AVDISCARD_ALL;
        }
    }
    if (stream_idx == -1) { close(); return false; }
    
    AVCodecParameters* params = fmt_context->streams[stream_idx]->codecpar;
    const AVCodec* codec = avcodec_find_decoder(params->codec_id);
    if (!codec) { close(); return false; }
    
    dec = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(dec, params);
    dec->thread_count = 0;
    dec->request_sample_fmt = AV_SAMPLE_FMT_FLT;
    if (avcodec_open2(dec, codec, nullptr) < 0) { close(); return false; }
    
    if (dec->ch_layout.nb_channels <= 0) {
        av_channel_layout_default(&dec->ch_layout, params->ch_layout.nb_channels > 0 ? params->ch_layout.nb_channels : 2);
    }
    
    const AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(&swr, &out_layout, AV_SAMPLE_FMT_FLT, 48000, &dec->ch_layout, dec->sample_fmt, dec->sample_rate, 0, nullptr) < 0 || swr_init(swr) < 0) {
        close();
        return false;
    }
    
    packet = av_packet_alloc();
    frame = av_frame_alloc();
    return true;
}

void AudioDecoder::close() {
    if (swr) swr_free(&swr);
    if (dec) avcodec_free_context(&dec);
    if (frame) av_frame_free(&frame);
    if (packet) av_packet_free(&packet);
    if (fmt_context) avformat_close_input(&fmt_context);
    stream_idx = -1;
    leftover.clear();
    skip_frames = 0;
    seek_target = -1.0;
    eof = false;
}

double AudioDecoder::get_duration() const {
    if (!fmt_context) return 0.0;
    AVStream *st = fmt_context->streams[stream_idx];
    if (st->duration > 0) return st->duration * av_q2d(st->time_base);
    if (fmt_context->duration > 0) return (double)fmt_context->duration / AV_TIME_BASE;
    return 0.0;
}

void AudioDecoder::seek(double seconds) {
    if (!fmt_context) return;
    AVStream *st = fmt_context->streams[stream_idx];
    int64_t ts = (int64_t)(seconds / av_q2d(st->time_base));
    if (st->start_time != AV_NOPTS_VALUE) ts += st->start_time;
    
    av_seek_frame(fmt_context, stream_idx, ts, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(dec);
    swr_close(swr);
    swr_init(swr);
    
    leftover.clear();
    skip_frames = 0;
    seek_target = seconds;
    eof = false;
}

void AudioDecoder::_convert(AVFrame *in) {
    const int in_samples = in ? in->nb_samples : 0;
    const int out_max = swr_get_out_samples(swr, in_samples);
    if (out_max <= 0) return;

    const size_t old_size = leftover.size();
    leftover.resize(old_size + (size_t)out_max * 2);
    uint8_t *out_ptr = reinterpret_cast<uint8_t *>(leftover.data() + old_size);
    const uint8_t **in_ptr = in ? (const uint8_t **)in->extended_data : nullptr;
    
    const int got = swr_convert(swr, &out_ptr, out_max, in_ptr, in_samples);
    leftover.resize(old_size + (size_t)MAX(got, 0) * 2);
    
    if (skip_frames > 0) {
        const int64_t n = MIN(skip_frames, (int64_t)leftover.size() / 2);
        leftover.erase(leftover.begin(), leftover.begin() + n * 2);
        skip_frames -= n;
    }
}

void AudioDecoder::_receive_frames() {
    while (avcodec_receive_frame(dec, frame) == 0) {
        if (seek_target >= 0.0 && frame->best_effort_timestamp != AV_NOPTS_VALUE) {
            AVStream *st = fmt_context->streams[stream_idx];
            int64_t pts = frame->best_effort_timestamp;
            if (st->start_time != AV_NOPTS_VALUE) pts -= st->start_time;
            const double frame_sec = pts * av_q2d(st->time_base);
            skip_frames = MAX((int64_t)0, (int64_t)((seek_target - frame_sec) * 48000.0));
            seek_target = -1.0;
        }
        if (frame->nb_samples > 0) _convert(frame);
        av_frame_unref(frame);
    }
}

void AudioDecoder::_decode_more() {
    while (true) {
        if (av_read_frame(fmt_context, packet) < 0) {
            avcodec_send_packet(dec, nullptr);
            _receive_frames();
            _convert(nullptr);
            eof = true;
            return;
        }
        const bool is_ours = packet->stream_index == stream_idx;
        if (is_ours && avcodec_send_packet(dec, packet) >= 0) _receive_frames();
        av_packet_unref(packet);
        if (is_ours) return;
    }
}

PackedFloat32Array AudioDecoder::read(int frame_count) {
    PackedFloat32Array out;
    if (!fmt_context || frame_count <= 0) return out;
    
    const size_t need = (size_t)frame_count * 2;
    while (leftover.size() < need && !eof) _decode_more();
    
    const size_t n = MIN(need, leftover.size());
    out.resize((int64_t)n);
    if (n) memcpy(out.ptrw(), leftover.data(), n * sizeof(float));
    leftover.erase(leftover.begin(), leftover.begin() + n);
    return out;
}
