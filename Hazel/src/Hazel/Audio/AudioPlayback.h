#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
namespace Hazel {
// Main-thread control of scene-owned voices; device callbacks never enter Hazel/CoreCLR.
// WAV only in this bounded first implementation. Device failure returns false, logs once.
class AudioPlayback {
public:
    static void ValidateClip(const std::filesystem::path& file);
    AudioPlayback();
    ~AudioPlayback();
    AudioPlayback(const AudioPlayback&) = delete;
    AudioPlayback& operator=(const AudioPlayback&) = delete;
    bool Play(uint64_t owner, const std::filesystem::path& file, float gain, bool loop);
    void Stop(uint64_t owner);
    void StopAll();
    void SetMasterVolume(float volume);
private:
    // The lifecycle regression uses the same engine with a manual sink.
    friend struct RuntimeAudioChecks;
    explicit AudioPlayback(bool offline);
    void ReadOffline(float* stereo, uint32_t frames);
    struct State;
    std::unique_ptr<State> m_State;
};
}
