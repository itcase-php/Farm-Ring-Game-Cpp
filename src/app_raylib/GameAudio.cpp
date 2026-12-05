#include "GameAudio.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>

namespace farm {
    namespace {
        std::vector<unsigned char> AudioBytes(const std::filesystem::path& path) {
            //与AssetStore相同：Windows宽路径读取，交给Raylib内存解码，不用窄字符文件名接口。
            std::ifstream input(path,std::ios::binary);
            if(!input) return {};
            return {std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
        }
    }
    GameAudio::~GameAudio() { Unload(); }
    void GameAudio::Unload() {
        if(IsMusicValid(a_music)) {StopMusicStream(a_music);UnloadMusicStream(a_music);}
        //必须在卸载原始Sound之前卸载所有alias，避免悬空采样指针。
        for(auto& voice:a_landPool) if(IsSoundValid(voice)) {StopSound(voice);UnloadSoundAlias(voice);}
        for(auto& voice:a_dispatchPool) if(IsSoundValid(voice)) {StopSound(voice);UnloadSoundAlias(voice);}
        for(auto& voice:a_blockedPool) if(IsSoundValid(voice)) {StopSound(voice);UnloadSoundAlias(voice);}
        for(auto& voice:a_propPool) if(IsSoundValid(voice)) {StopSound(voice);UnloadSoundAlias(voice);}
        for(auto sound:a_sounds) if(IsSoundValid(sound)) {StopSound(sound);UnloadSound(sound);}
        a_music={};a_sounds={};a_landPool={};a_dispatchPool={};a_blockedPool={};a_propPool={};a_bgmBytes.clear();
        a_ready=false;a_volume=0;a_sfxVolume=0;a_landCursor=0;a_landCombo=0;a_dispatchCursor=0;a_blockedCursor=0;a_propCursor=0;
    }
    bool GameAudio::Load(const std::filesystem::path& root) {
        Unload();
        if(!IsAudioDeviceReady()) return false;
        a_bgmBytes=AudioBytes(root/"farm_bgm.wav");
        if(a_bgmBytes.empty()) return false;
        a_music=LoadMusicStreamFromMemory(".wav",a_bgmBytes.data(),static_cast<int>(a_bgmBytes.size()));
        constexpr const char* files[]{"sfx_dispatch.wav","sfx_land.wav","sfx_blocked.wav","sfx_prop.wav","sfx_win.wav","sfx_lose.wav"};
        for(int i=0;i<6;++i) {
            auto bytes=AudioBytes(root/files[i]);
            if(bytes.empty()) {Unload();return false;}
            auto wave=LoadWaveFromMemory(".wav",bytes.data(),static_cast<int>(bytes.size()));
            if(!IsWaveValid(wave)) {Unload();return false;}
            a_sounds[i]=LoadSoundFromWave(wave);UnloadWave(wave);
            if(!IsSoundValid(a_sounds[i])) {Unload();return false;}
            SetSoundVolume(a_sounds[i],0);
        }
        for(auto& voice:a_landPool) {
            voice=LoadSoundAlias(a_sounds[1]);
            if(!IsSoundValid(voice)) {Unload();return false;}
            SetSoundVolume(voice,0);
        }
        for(auto& voice:a_dispatchPool) {
            voice=LoadSoundAlias(a_sounds[0]);
            if(!IsSoundValid(voice)) {Unload();return false;}
            SetSoundVolume(voice,0);
        }
        for(auto& voice:a_blockedPool) {
            voice=LoadSoundAlias(a_sounds[2]);
            if(!IsSoundValid(voice)) {Unload();return false;}SetSoundVolume(voice,0);
        }
        for(auto& voice:a_propPool) {
            voice=LoadSoundAlias(a_sounds[3]);
            if(!IsSoundValid(voice)) {Unload();return false;}SetSoundVolume(voice,0);
        }
        if(!IsMusicValid(a_music)) {Unload();return false;}
        a_music.looping=true;a_ready=true;
        SetMusicVolume(a_music,0);UpdateMusicStream(a_music);PlayMusicStream(a_music);
        return true;
    }
    void GameAudio::Update(double dt,bool ducked) {
        dt=std::clamp(dt,0.0,.25);a_clock+=dt;
        if(!ready()) return;
        //真实渲染帧喂流，绝不依赖暂停后的模型dt或动画dt；静音也保持缓冲连续。
        UpdateMusicStream(a_music);
        //轻快田园合奏轻柔铺底，暂停与规则卡片时再平滑降音。
        float target=a_muted?0.0f:ducked?.075f:.21f;
        a_volume+=(target-a_volume)*static_cast<float>(1-std::exp(-dt/.18));
        float effects=a_muted?0.0f:.42f;
        a_sfxVolume+=(effects-a_sfxVolume)*static_cast<float>(1-std::exp(-dt/.055));
        SetMusicVolume(a_music,a_volume);
        for(auto sound:a_sounds) SetSoundVolume(sound,a_sfxVolume);
        for(auto voice:a_landPool) SetSoundVolume(voice,a_sfxVolume*.90f);
        for(auto voice:a_dispatchPool) SetSoundVolume(voice,a_sfxVolume*.85f);
        for(auto voice:a_blockedPool) SetSoundVolume(voice,a_sfxVolume*.85f);
        for(auto voice:a_propPool) SetSoundVolume(voice,a_sfxVolume*.85f);
    }
    void GameAudio::Play(AudioCue cue) {
        if(!ready() || a_muted) return;
        int index=static_cast<int>(cue);
        if(cue==AudioCue::Land) {
            //同时刻批量触发只记一次防爆音；真实连续落果通过alias池按五声音阶柔和递进且不吞尾音。
            if(a_clock-a_lastPlayed[index]<.055) return;
            a_landCombo=(a_clock-a_lastPlayed[index]<=.68)?std::min(a_landCombo+1,5):0;
            static constexpr float pentatonic[]{1.0f,1.122462f,1.259921f,1.498307f,1.681793f,2.0f};
            Sound& voice=a_landPool[a_landCursor];
            a_landCursor=(a_landCursor+1)%LandVoices;
            if(IsSoundPlaying(voice)) StopSound(voice);
            SetSoundPitch(voice,pentatonic[a_landCombo]);
            SetSoundVolume(voice,a_sfxVolume*.90f);
            PlaySound(voice);
            a_lastPlayed[index]=a_clock;++a_playCounts[index];
            return;
        }
        if(cue==AudioCue::Dispatch) {
            if(a_clock-a_lastPlayed[index]<.075) return;
            static constexpr float subtle[]{1.0f,1.03f,.97f};
            Sound& voice=a_dispatchPool[a_dispatchCursor];
            if(IsSoundPlaying(voice)) StopSound(voice);
            SetSoundPitch(voice,subtle[a_dispatchCursor]);
            a_dispatchCursor=(a_dispatchCursor+1)%DispatchVoices;
            SetSoundVolume(voice,a_sfxVolume*.85f);
            PlaySound(voice);
            a_lastPlayed[index]=a_clock;++a_playCounts[index];
            return;
        }
        double interval=cue==AudioCue::Blocked?.12:.08;
        if(a_clock-a_lastPlayed[index]<interval) return;
        if(cue==AudioCue::Blocked || cue==AudioCue::Prop) {
            auto& pool=cue==AudioCue::Blocked?a_blockedPool:a_propPool;
            int& cursor=cue==AudioCue::Blocked?a_blockedCursor:a_propCursor;
            auto& voice=pool[cursor];cursor=(cursor+1)%FeedbackVoices;
            if(IsSoundPlaying(voice)) StopSound(voice);
            SetSoundVolume(voice,a_sfxVolume*.85f);PlaySound(voice);
            a_lastPlayed[index]=a_clock;++a_playCounts[index];return;
        }
        if(IsSoundPlaying(a_sounds[index])) return;
        a_lastPlayed[index]=a_clock;PlaySound(a_sounds[index]);++a_playCounts[index];
    }
}
