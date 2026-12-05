#pragma once
#include "AudioFeedback.hpp"
#include <array>
#include <filesystem>
#include <vector>
#include <raylib.h>

namespace farm {
    //main拥有音频设备；本对象先销毁流/别名/音效，之后main才能CloseAudioDevice。
    class GameAudio {
    public:
        GameAudio() = default;
        ~GameAudio();
        GameAudio(const GameAudio&) = delete;
        GameAudio& operator=(const GameAudio&) = delete;
        bool Load(const std::filesystem::path& root);
        void Update(double dt,bool ducked);
        void SetMuted(bool value) { a_muted=value; }
        void Play(AudioCue cue);
        bool ready() const { return a_ready && IsAudioDeviceReady(); }
        float volume() const { return a_volume; }
        bool playing() const { return ready() && IsMusicStreamPlaying(a_music); }
        const std::array<int,6>& playCounts() const { return a_playCounts; }
    private:
        static constexpr int LandVoices=6, DispatchVoices=3, FeedbackVoices=3;
        void Unload();
        Music a_music{};
        std::array<Sound,6> a_sounds{};
        std::array<Sound,LandVoices> a_landPool{};
        std::array<Sound,DispatchVoices> a_dispatchPool{};
        std::array<Sound,FeedbackVoices> a_blockedPool{},a_propPool{};
        std::vector<unsigned char> a_bgmBytes; //解码器在流播放期间仍引用这块内存，不能用临时vector
        bool a_ready=false,a_muted=false;
        float a_volume=0,a_sfxVolume=0;
        double a_clock=0;
        int a_landCursor=0,a_landCombo=0,a_dispatchCursor=0,a_blockedCursor=0,a_propCursor=0;
        std::array<double,6> a_lastPlayed{{-100,-100,-100,-100,-100,-100}};
        std::array<int,6> a_playCounts{};
    };
}
