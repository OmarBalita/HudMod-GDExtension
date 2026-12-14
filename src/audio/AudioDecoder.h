#pragma once
#include <godot_cpp/classes/resource.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/utility_functions.hpp>
#include <vector>

extern "C" {
    #include <libavformat/avformat.h>
    #include <libavcodec/avcodec.h>
    #include <libavutil/channel_layout.h>
    #include <libswresample/swresample.h>
}

namespace godot {

class AudioDecoder: public Resource {
    GDCLASS(AudioDecoder, Resource);
    
    AVFormatContext* fmt_context = nullptr;
    AVCodecContext* dec = nullptr;
    SwrContext* swr = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* frame = nullptr;
    int stream_idx = -1;
    
    std::vector<float> leftover;
    int64_t skip_frames = 0;
    double seek_target = -1.0;
    bool eof = false;
    
    void _convert(AVFrame *in);
    void _receive_frames();
    void _decode_more();
   
protected:
    static void _bind_methods();

public:
    static TypedArray<PackedByteArray> create_data_from_path(const String &file_path);
    
    bool open(const String &file_path);
    void close();
    double get_duration() const;
    void seek(double seconds);
    PackedFloat32Array read(int frame_count);
    
    AudioDecoder();
    ~AudioDecoder();
};

}
