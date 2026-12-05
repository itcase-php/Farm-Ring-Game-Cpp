#pragma once
#include "AssetStore.hpp"
#include "AudioFeedback.hpp"
#include "CanvasLayout.hpp"
#include "Config/RingLevel.hpp"

namespace farm {
    class RingGameView final : public GameView {
    public:
        static constexpr Point2 RulesButtonCenter{836,66},RulesCloseCenter{756,382};
        static constexpr float RulesButtonRadius=26,RulesCloseRadius=16;
        static constexpr Point2 AudioButtonCenter{772,66};
        static constexpr float AudioButtonRadius=26;
        static constexpr Point2 PauseButtonCenter{62,66};
        static constexpr float PauseButtonRadius=26;
        static constexpr Rectangle ProgressPill{100,44,132,44};
        static constexpr Rectangle PauseCard{215,560,470,480};
        static constexpr Rectangle PauseResumeRect{265,710,370,70};
        static constexpr Rectangle PauseRestartRect{265,790,370,70};
        static constexpr Rectangle PauseNextRoundRect{265,870,370,70};
        static constexpr Rectangle PauseExitRect{265,950,370,70};
        static constexpr Rectangle RulesCard{105,340,690,752};
        RingGameView(const AssetStore& assets, const RingLevelDefinition& level);
        ~RingGameView();
        void ShowState(const LevelModel& model) const override;
        void ShowResult(GameResult result) const override;
        void ShowSend(SendResult result) const override;
        void PlayPick(int carId, const std::vector<Fruit>& picked, std::function<void()> finished) const override;
        void PlayRefill(const RefillBatch& batch, std::function<void(int)> finished) const override;
        void SetPaused(bool value) override { v_paused = value; }
        void CancelAnimations() override;
        void Advance(double dt);
        void Draw();
        void BeginTarget(PropType type) { v_target = type;v_swapCar=-1; }
        void EndTarget() { v_target.reset(); v_swapCar=-1; }
        void SelectSwapCar(int id) { v_swapCar=id; }
        bool SwapCandidate(int id) const;
        void Message(std::string text) const;
        CanvasPoint mousePoint() const;
        int HitCar(CanvasPoint point) const;
        int HitFruit(CanvasPoint point) const;
        int HitProp(CanvasPoint point) const;
        bool HitExpand(CanvasPoint point) const;
        bool HitRules(CanvasPoint point) const;
        bool HitAudio(CanvasPoint point) const;
        bool HitPauseButton(CanvasPoint point) const;
        bool HitPause(CanvasPoint point) const;
        bool HitPauseRestart(CanvasPoint point) const;
        bool HitPauseNextRound(CanvasPoint point) const;
        bool HitPauseExit(CanvasPoint point) const;
        bool HitRulesClose(CanvasPoint point) const;
        bool CloseRules(CanvasPoint point) const;
        void SetRules(bool value) { v_rules=value; }
        void SetAudioState(bool available,bool muted) { v_audioAvailable=available;v_muted=muted; }
        void SetAudioHandler(std::function<void(AudioCue)> handler) { v_audioHandler=std::move(handler); }
        void UpdateHover(CanvasPoint point) { v_hover=point; }
        void PlayBlockedNudge(int id);
        bool HasPicks(double minProgress=0) const {
            return std::any_of(v_picks.begin(),v_picks.end(),[&](const auto& pick) {return pick.elapsed>=v_level.config.pickDuration*minProgress;});
        }
        bool HasRefills() const { return !v_refills.empty(); }
        bool paused() const { return v_paused; }
        bool targeting() const { return v_target.has_value(); }
        PathPose CarPose(int id) const;
        int carPicks() const { return v_carPicks; }
        int maxPickCell() const { return v_maxPickCell; }
        int displayedLoad(int id) const { return DisplayedLoad(id); }
        bool HasLandingEffects() const { return !v_particles.empty(); }
        void Reset();
    private:
        friend class ViewMotionChecks; //回归直接采样实际绘制数据，不另写一套动画模拟
        struct FlyingPick { int carId,firstSlot; std::vector<Fruit> fruits; double elapsed=0; std::function<void()> done; };
        struct FallingRefill { RefillBatch batch; double elapsed=0,waveDuration=0; std::function<void(int)> done; };
        struct Spark { Point2 position,velocity; double elapsed=0,life=.32; ::Color color; };
        struct Ripple { Point2 position; double size,elapsed=0; };
        struct FruitDraw { const Fruit* fruit; Point2 position; double size,depth; };
        std::vector<FruitDraw> FruitDrawList() const;
        double FruitSquash(int id) const;
        Point2 JoinOrigin(int id) const;
        void DrawScene();
        void DrawFruit(Color color, Point2 position, double size, float opacity=1, double squash=1, float brightness=1) const;
        void DrawCar(int id) const;
        void DrawProps() const;
        void DrawRules() const;
        std::vector<int> PreviewTargets() const;
        Rectangle PropBounds(int index) const;
        float CenteredX(const char* text,float size,bool art=false,float center=CanvasWidth/2) const;
        void CenteredText(const char* text,float y,float size,::Color color,bool art=false) const;
        double GuidancePulse() const;
        void Text(const char* text, float x, float y, float size, ::Color color, bool art=false) const;
        void Sprite(const std::string& name, Rectangle bounds, float opacity=1) const;
        void CarSprite(const std::string& name, Rectangle bounds, ::Color body, float rotation=0) const;
        Rectangle CarBounds(int id) const;
        Point2 CargoPosition(int id, int slot) const;
        double CargoFruitSize(int id) const;
        std::vector<int> CargoOrder(int id,int loaded) const;
        std::vector<int> MovingCarOrder() const;
        std::vector<int> ParkedCarOrder() const;
        double SlotScale(int id,int slot) const;
        double CarBounce(int id) const;
        PathPose BaseCarPose(int id) const;
        Point2 WaitingSlotPosition(int slot) const;
        Rectangle WaitingBounds(int slot) const;
        Point2 FlightPosition(const FlyingPick& pick,int index,double progress) const;
        double FlightSize(const FlyingPick& pick,int index,double progress) const;
        void LandCargo(int id,int slot);
        float BlockerFlash(int id) const;
        int SlotIndex(int id) const;
        int DisplayedLoad(int id) const;
        void ComputeJoinDistances() const;
        const Fruit* FindFruit(int id) const;
        static ::Color BodyColor(Color color);
        static int ColorIndex(Color color);
        const AssetStore& v_assets;
        const RingLevelDefinition& v_level;
        mutable const LevelModel* v_model=nullptr; //会话拥有模型，视图只读；退出会话先取消动画
        RenderTexture2D v_canvas{};
        Shader v_carShader{};
        int v_bodyLocation=-1;
        mutable std::vector<FlyingPick> v_picks;
        mutable std::vector<FallingRefill> v_refills;
        mutable std::map<int,double> v_fruitJelly; //只影响果体与阴影，不写模型格位和画家列表端点。
        mutable std::vector<std::optional<Point2>> v_joinOrigins; //离位瞬间锁定实际可见槽位，扩位仅移动仍Waiting的车。
        mutable std::vector<int> v_nextCargoSlot;
        mutable std::vector<double> v_carBounce,v_carBounceFrom;
        std::vector<double> v_blockedNudge,v_blockerFlash;
        double v_visualTime=0;
        CanvasPoint v_hover{0,0,false};
        bool v_rules=false;
        bool v_audioAvailable=false,v_muted=false;
        std::function<void(AudioCue)> v_audioHandler;
        mutable std::vector<std::array<double,4>> v_slotPop;
        mutable std::vector<Spark> v_particles;
        mutable std::vector<Ripple> v_ripples;
        mutable int v_waitingTotal=0,v_waitingPrevious=0;
        mutable double v_waitingElapsed=.25;
        mutable std::optional<GameResult> v_result;
        mutable std::string v_message;
        mutable double v_messageTime=0;
        mutable int v_carPicks=0,v_maxPickCell=-1; //实机验收记录普通车辆的实际来源，不能把外圈当内圈收
        mutable bool v_joinDirty=true;
        mutable std::vector<double> v_joinDistances;
        bool v_paused=false;
        std::optional<PropType> v_target;
        int v_swapCar=-1;
    };
}
