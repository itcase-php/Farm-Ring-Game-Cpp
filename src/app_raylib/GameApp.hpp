#pragma once
#include "LevelLoader.hpp"
#include "RingGameView.hpp"
#include "Config/ParkingGenerator.hpp"

namespace farm {
    class GameApp {
    public:
        GameApp(const AssetStore& assets,RingLevelDefinition level,std::optional<std::uint64_t> seed={});
        void HandleInput();
        void Click(CanvasPoint point);
        void Hover(CanvasPoint point) { a_view->UpdateHover(point); }
        void Tick(double dt);
        void Draw() { a_view->Draw(); }
        void Restart();
        void StartNextRound(std::optional<std::uint64_t> seed={});
        static std::uint64_t RandomSeed();
        void AutoPlay(bool exerciseProps,bool lossScenario=false);
        void PrimeConcurrent();
        void PrimeWaiting();
        void ToggleRules();
        void ToggleMute();
        void SetAudioHandler(std::function<void(AudioCue)> handler);
        void SetAudioAvailable(bool value) { a_audioAvailable=value;a_view->SetAudioState(value,a_muted); }
        bool muted() const { return a_muted; }
        bool exitRequested() const { return a_exitRequested; }
        bool audioDucked() const { return model().paused() || a_rules || model().finalReport().has_value(); }
        const LevelModel& model() const { return *a_session->model(); }
        const RingGameView& view() const { return *a_view; }
        const RingLevelDefinition& level() const { return a_level; }
        int reports() const { return a_reports; }
        const std::vector<int>& swapPair() const { return a_swapPair; }
    private:
        friend class ViewMotionChecks;
        void CancelTarget();
        void EmitAudio(AudioCue cue) { if(a_audioHandler && !a_muted) a_audioHandler(cue); }
        int mouseCursor(CanvasPoint point) const;
        RingLevelDefinition a_base,a_level,a_alternate;
        //回归替换同一入口，覆盖连续生成同盘时的16次上限和备用盘。
        std::function<RingLevelDefinition(const RingLevelDefinition&,std::uint64_t)> a_generate=GenerateRingLevel;
        int a_roundAttempts=0;
        bool a_rules=false,a_rulesResume=false; //只恢复规则卡片自己暂停的局面，不解除原有暂停或道具选取
        bool a_muted=false,a_audioAvailable=false;
        std::function<void(AudioCue)> a_audioHandler;
        std::shared_ptr<RingGameView> a_view;
        std::unique_ptr<LevelSession> a_session; //先销毁会话，再释放视图和图形上下文
        std::optional<PropType> a_target;
        int a_firstSwapCar=-1; //两次选择之间只记录车号，取消时清除，尚未提交不扣道具
        std::optional<LevelSnapshot> a_saved;
        int a_autoIndex=0,a_propPhase=0,a_reports=0;
        int a_readyCar=-1;
        double a_readySince=0;
        bool a_exerciseWaiting=false;
        bool a_actionRunning=false;
        bool a_exitRequested=false;
        std::vector<PlanAction> a_autoPlan;
        std::vector<int> a_swapPair;
    };
}
