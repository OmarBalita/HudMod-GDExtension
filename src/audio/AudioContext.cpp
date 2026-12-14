#include "audio/AudioContext.h"

using namespace godot;

void AudioContext::_bind_methods() {
    ClassDB::bind_method(D_METHOD("open", "path"), &AudioContext::open);
    ClassDB::bind_method(D_METHOD("get_duration"), &AudioContext::get_duration);
    ClassDB::bind_method(D_METHOD("set_max_chunks", "value"), &AudioContext::set_max_chunks);
    ClassDB::bind_method(D_METHOD("get_max_chunks"), &AudioContext::get_max_chunks);
    ClassDB::bind_method(D_METHOD("clear_cache"), &AudioContext::clear_cache);
    ClassDB::bind_method(D_METHOD("read_frames", "frame", "count"), &AudioContext::read_frames);
    ClassDB::bind_method(D_METHOD("read_bytes", "frame", "count"), &AudioContext::read_bytes);
    ClassDB::bind_method(D_METHOD("read_all_bytes"), &AudioContext::read_all_bytes);
}

bool AudioContext::open(const String &path) {
    std::lock_guard<std::mutex> lock(mutex);
    decoder.instantiate();
    if (!decoder->open(path)) {
        decoder.unref();
        return false;
    }
    duration = decoder->get_duration();
    next_chunk = 0;
    return true;
}

double AudioContext::get_duration() const { return duration; }
int AudioContext::get_max_chunks() const { return max_chunks; }

void AudioContext::set_max_chunks(int value) {
    std::lock_guard<std::mutex> lock(mutex);
    max_chunks = MAX(1, value);
    while ((int)order.size() > max_chunks) {
        chunks.erase(order.front());
        order.pop_front();
    }
}

void AudioContext::clear_cache() {
    std::lock_guard<std::mutex> lock(mutex);
    chunks.clear();
    order.clear();
}

PackedFloat32Array AudioContext::_get_chunk(int64_t idx) {
    auto it = chunks.find(idx);
    if (it != chunks.end()) {
        order.remove(idx);
        order.push_back(idx);
        return it->second;
    }
    
    if (idx != next_chunk) {
        decoder->seek((double)idx * CHUNK_FRAMES / 48000.0);
    }
    PackedFloat32Array data = decoder->read(CHUNK_FRAMES);
    next_chunk = idx + 1;
    
    chunks[idx] = data;
    order.push_back(idx);
    while ((int)order.size() > max_chunks) {
        chunks.erase(order.front());
        order.pop_front();
    }
    return data;
}

PackedFloat32Array AudioContext::_read_floats(int64_t frame, int count) {
    PackedFloat32Array out;
    if (decoder.is_null() || frame < 0 || count <= 0) return out;
    
    out.resize((int64_t)count * 2);
    float *dst = out.ptrw();
    int written = 0;
    
    while (written < count) {
        const int64_t pos = frame + written;
        const int64_t idx = pos / CHUNK_FRAMES;
        const int offset = (int)(pos % CHUNK_FRAMES);

        PackedFloat32Array chunk = _get_chunk(idx);
        const int available = (int)(chunk.size() / 2) - offset;
        if (available <= 0) break;
        
        const int n = MIN(available, count - written);
        memcpy(dst + written * 2, chunk.ptr() + offset * 2, (size_t)n * 2 * sizeof(float));
        written += n;
    }
    
    out.resize((int64_t)written * 2);
    return out;
}

PackedVector2Array AudioContext::read_frames(int64_t frame, int count) {
    std::lock_guard<std::mutex> lock(mutex);
    PackedFloat32Array floats = _read_floats(frame, count);
    
    PackedVector2Array out;
    const int n = (int)(floats.size() / 2);
    out.resize(n);
    const float* src = floats.ptr();
    Vector2* dst = out.ptrw();
    for (int i = 0; i < n; i++) dst[i] = Vector2(src[i * 2], src[i * 2 + 1]);
    return out;
}

PackedByteArray AudioContext::read_bytes(int64_t frame, int count) {
    std::lock_guard<std::mutex> lock(mutex);
    return _read_floats(frame, count).to_byte_array();
}

PackedByteArray AudioContext::read_all_bytes() {
    std::lock_guard<std::mutex> lock(mutex);
    PackedFloat32Array all;
    if (decoder.is_null()) return all.to_byte_array();
    
    decoder->seek(0.0);
    while (true) {
        PackedFloat32Array part = decoder->read(CHUNK_FRAMES * 10);
        if (part.is_empty()) break;
        all.append_array(part);
    }
    next_chunk = -1;
    return all.to_byte_array();
}

