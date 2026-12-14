#pragma once
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/core/class_db.hpp>

#include "audio/AudioDecoder.h"

#include <list>
#include <mutex>
#include <unordered_map>

namespace godot {

class AudioContext : public RefCounted {
    GDCLASS(AudioContext, RefCounted);
    
    static const int CHUNK_FRAMES = 48000;
    
    Ref<AudioDecoder> decoder;
    std::unordered_map<int64_t, PackedFloat32Array> chunks;
    std::list<int64_t> order;
    int max_chunks = 120;
    int64_t next_chunk = -1;
    double duration = 0.0;
    std::mutex mutex;
    
    PackedFloat32Array _get_chunk(int64_t idx);
    PackedFloat32Array _read_floats(int64_t frame, int count);

protected:
    static void _bind_methods();

public:
    bool open(const String &path);
    double get_duration() const;
    void set_max_chunks(int value);
    int get_max_chunks() const;
    void clear_cache();

    PackedVector2Array read_frames(int64_t frame, int count);
    PackedByteArray read_bytes(int64_t frame, int count);
    PackedByteArray read_all_bytes();
};

}

