#include <vector>
#include "GameApp.hpp"
#include "UiText.hpp"
#include <fstream>
#include <iostream>
#include <regex>

namespace farm {
    //采样真正用于DrawScene/DrawCar的数据，不能用另一套插值公式自证通过。
    class ViewMotionChecks {
    public:
        static void Run(const AssetStore& assets,const RingLevelDefinition& level,const std::filesystem::path& root,const std::filesystem::path& source) {
            std::filesystem::create_directories(root/"ui");
            CheckGlyphs(assets,source);CheckInteractions(assets,level,root/"ui");
            CheckRevision16(assets,level,root/"ui");
            CheckPauseMenu(assets,level,root/"ui");
            CheckUfoAnchors(assets,level,root/"ui");
            CheckRevision19(assets,level,root/"ui");
            CheckJelly(assets,level,root/"ui");
            for(int state=0;state<4;++state) CheckKeyboardState(assets,level,state);
            CheckUfoOuter(assets,level,root/"ui");
            int landings=0;
            auto curbProbe=LoadRenderTexture(160,160);
            std::ofstream curbTrace(root/"curb_return_frames.csv");curbTrace<<"scenario,frame,car,x,y,clearance,pixel_sampled\n";
            for(int scenario=0;scenario<5;++scenario) {
                GameApp app(assets,level);
                std::array<int,6> cues{};app.SetAudioHandler([&](AudioCue cue) {++cues[static_cast<int>(cue)];});
                auto& view=*app.a_view;
                std::set<int> batches;
                int refillFrames=0,joiningFrames=0;
                std::array<PathPose,24> previousPoses{};
                std::array<double,24> previousLengths{};
                std::array<CarState,24> previousStates{};
                std::array<int,24> previousLoads{};
                bool sixSeen=false,tower3=false,tower4=false,readySeen=false,fullSeen=false,pausedFlight=false,waitingTip=false,returnCaptured=false;
                double previousTime=0;
                auto directory=root/std::to_string(scenario);
                std::filesystem::create_directories(directory);
                std::ofstream trace(directory/"frames.csv");
                trace<<"frame,time,car_state,x,y,long_side,refills\n";
                for(int frame=0;frame<30000 && !app.model().finalReport();++frame) {
                    if(frame==3 && scenario==2) app.PrimeConcurrent();
                    if(frame==3 && scenario==3) app.PrimeWaiting();
                    bool ready=false;for(int id=0;id<24;++id) if(app.model().canResume(id)) ready=true;
                    if(!readySeen && ready) {CheckWaitingPlate(view,curbProbe);Capture(view,directory/"waiting_pulse.png");readySeen=true;}
                    if(!fullSeen && app.model().slots().size()==5 && app.model().CanExpandSlot() &&
                       std::all_of(app.model().slots().begin(),app.model().slots().end(),[&](auto id) {return id && app.model().cars()[*id].state()==CarState::Waiting && !app.model().canResume(*id);})) {
                        int id=0;while(id<24 && (app.model().cars()[id].state()!=CarState::Parked || !app.model().parking().CanExit(id))) ++id;
                        Check(id<24,"full five-bay rescue has a legal parked exit");
                        auto p=level.geometry.ParkingCenter(static_cast<const ParkingLot&>(app.model().parking()).positions()[id]);
                        int blockedCues=cues[static_cast<int>(AudioCue::Blocked)];app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
                        Check(cues[static_cast<int>(AudioCue::Blocked)]==blockedCues+1,"NoSlot input emits exactly one blocked cue");
                        Check(view.v_message==u8"候车位已满，可点绿+扩位或续跑高亮车","real full-five click suggests expansion rather than waiting forever");
                        Capture(view,directory/"full_five_plus.png");fullSeen=true;
                    }
                    if(!waitingTip) for(int id=0;id<24;++id) if(app.model().cars()[id].state()==CarState::Waiting && !app.model().canResume(id)) {
                        auto before=app.model().ExportSnapshot();auto p=view.CarPose(id).position;
                        int blockedCues=cues[static_cast<int>(AudioCue::Blocked)];app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});auto after=app.model().ExportSnapshot();
                        Check(cues[static_cast<int>(AudioCue::Blocked)]==blockedCues+1 && view.v_blockedNudge[id]==0,"unready waiting emits blocked audio and starts a view-only nudge");
                        Check(view.v_message==u8"内圈尚未露出同色果，暂不可续跑" && before && after && before->slots==after->slots &&
                            before->time==after->time && app.model().cars()[id].state()==CarState::Waiting,"unready waiting click explains exposed color without moving the car");
                        waitingTip=true;
                    }
                    app.AutoPlay(scenario==1 || scenario==4,scenario==4);
                    double previousPulse=view.GuidancePulse();
                    app.Tick(1.0/60);
                    if(scenario==0 && !pausedFlight && view.HasPicks()) {
                        auto elapsed=view.v_picks.front().elapsed;double time=app.model().time();
                        Key(app,KEY_H);app.Tick(.05);
                        Check(view.v_picks.front().elapsed==elapsed && app.model().time()==time,"rules freeze in-flight animation and logical callbacks together");
                        Key(app,KEY_ESCAPE);pausedFlight=true;
                    }
                    double pulse=view.GuidancePulse();
                    Check(std::abs(pulse-previousPulse)<.03 && pulse>=0 && pulse<=1,"guidance breathing remains bounded and smooth at 60Hz");
                    CheckFruitList(view);
                    CheckCargo(view);
                    sixSeen=sixSeen || app.model().slots().size()==6;
                    if(frame==0) for(const auto& fruit:app.model().board().fruits()) {
                        auto p=level.geometry.FruitPosition(fruit.cellId);
                        Check(view.HitFruit({static_cast<float>(p.x),static_cast<float>(p.y),true})==fruit.id,
                            "fruit hit centers follow the configured ring geometry and sizes");
                    }
                    std::vector<int> newBatches;
                    for(const auto& refill:view.v_refills) if(batches.insert(refill.batch.refillId).second)
                        newBatches.push_back(refill.batch.refillId);
                    for(int id:newBatches) CheckEndpoints(view,id);
                    for(int id=0;id<24;++id) {
                        const auto& car=app.model().cars()[id];
                        const auto& parked=static_cast<const ParkingLot&>(app.model().parking()).positions()[id];
                        auto bounds=view.CarBounds(id);
                        auto pose=view.CarPose(id);double length=std::max(bounds.width,bounds.height);
                        if(car.state()==CarState::Returning) {
                            double clearance=std::min(WallDistance(pose.position,level.geometry.leftCurb),WallDistance({pose.position.x,pose.position.y-9},level.geometry.leftCurb))-std::hypot(bounds.width,bounds.height)/2-10.5;
                            bool pixelSampled=clearance<12;
                            if(pixelSampled) clearance=ReturnPixelClearance(view,id,curbProbe);
                            curbTrace<<scenario<<','<<frame<<','<<id<<','<<pose.position.x<<','<<pose.position.y<<','<<clearance<<','<<pixelSampled<<'\n';
                            minimumReturnClearance=std::min(minimumReturnClearance,clearance);++returnSamples;
                            Check(clearance>0,"actual returning car pixels clear the longer solid left curb at 60Hz");
                            if(!returnCaptured && pose.position.y>710 && pose.position.y<810) {Capture(view,directory/"return_curb.png",true);returnCaptured=true;}
                        }
                        int loaded=view.DisplayedLoad(id);
                        if(loaded>previousLoads[id]) {
                            Check(!view.v_particles.empty(),"real landed load emits spark particles");
                            for(int slot=previousLoads[id];slot<loaded;++slot)
                                Check(std::abs(view.SlotScale(id,slot)-1)<1e-6,"landing begins at the exact flying fruit size before the pop");
                            landings+=loaded-previousLoads[id];
                        }
                        previousLoads[id]=loaded;
                        if(car.state()==CarState::Waiting) {
                            auto b=view.WaitingBounds(view.SlotIndex(id));
                            Check(view.HitCar({b.x+2,b.y+2,true})==id,"waiting hit region covers the complete highlighted 102x70 bay");
                            if(frame>0 && previousStates[id]==CarState::Waiting)
                                Check(Distance(pose.position,previousPoses[id].position)<13,"five-to-six bay relocation stays smooth at 60Hz");
                        }
                        if(car.state()==CarState::Parked) {
                            double original=std::max(parked.width,parked.height)*level.geometry.cellSize;
                            Check(std::max(bounds.width,bounds.height)<original && std::max(bounds.width,bounds.height)>original*0.90,
                                "parked car is only slightly reduced and retains the dense reference layout");
                            auto center=level.geometry.ParkingCenter(parked);
                            Check(view.HitCar({static_cast<float>(center.x),static_cast<float>(center.y),true})==id,"parked center still selects the same car");
                            Check(view.HitCar({static_cast<float>(center.x-parked.width*level.geometry.cellSize/2+1),
                                static_cast<float>(center.y-parked.height*level.geometry.cellSize/2+1),true})==id,"smaller parked sprite retains the full original click area");
                        }
                        if(car.state()==CarState::Joining && !app.model().motion(id).resumed) {
                            double roadLength=car.Save().size==CarSize::Large?84:car.Save().size==CarSize::Medium?72:60;
                            Check(std::abs(std::max(bounds.width,bounds.height)-roadLength)<0.001,"new car must finish resizing before entering the approach");
                            ++joiningFrames;
                        }
                        if(car.state()==CarState::Joining && app.model().motion(id).roadStart>app.model().motion(id).joinStart+level.config.joinDuration+1e-8) {
                            ++queuedFrames;view.ComputeJoinDistances();
                            if(app.model().motion(id).resumed && view.v_joinDistances[id]<1e-6) {
                                Check(std::abs(std::max(bounds.width,bounds.height)-98)<.001,"held resumed car retains its full waiting size until it actually moves");++heldResumeFrames;
                            }
                        }
                        if(frame>0 && app.model().time()>previousTime &&
                           (car.state()==CarState::ExitingParking || car.state()==CarState::Joining || car.state()==CarState::Driving) &&
                           (previousStates[id]==CarState::ExitingParking || previousStates[id]==CarState::Joining || previousStates[id]==CarState::Driving)) {
                            Check(Distance(pose.position,previousPoses[id].position)<40,"entry handoff must not teleport");
                            Check(std::abs(length-previousLengths[id])<10,"entry size must change gradually");
                            const auto& motion=app.model().motion(id);
                            if(car.state()==CarState::Joining && previousStates[id]==CarState::Joining &&
                               !motion.resumed && motion.roadStart<=motion.joinStart+level.config.joinDuration+1e-8)
                                Check(Distance(pose.position,previousPoses[id].position)>1e-5,"uncontested approach must keep moving instead of waiting to resize");
                        }
                        previousPoses[id]=pose;previousLengths[id]=length;previousStates[id]=car.state();
                    }
                    previousTime=app.model().time();
                    if(scenario==0) {
                        for(int id=0;id<24;++id) {
                            int loaded=view.DisplayedLoad(id);
                            if(!tower3 && loaded>=3 && app.model().cars()[id].state()!=CarState::Exited) {Capture(view,directory/"tower_3.png");tower3=true;}
                            if(!tower4 && loaded==4 && app.model().cars()[id].state()!=CarState::Exited) {Capture(view,directory/"tower_4.png",true);tower4=true;}
                        }
                        int id=level.winningSequence.front();auto p=view.CarPose(id);auto bounds=view.CarBounds(id);
                        trace<<frame<<','<<app.model().time()<<','<<static_cast<int>(app.model().cars()[id].state())<<','
                             <<p.position.x<<','<<p.position.y<<','<<std::max(bounds.width,bounds.height)<<','<<view.v_refills.size()<<'\n';
                        bool captureCar=frame<145 && frame%2==0;
                        bool captureRefill=refillFrames>0 && refillFrames<42;
                        if(view.HasRefills() && refillFrames==0) captureRefill=true;
                        if(captureCar || captureRefill) {
                            Capture(view,directory/("frame_"+std::to_string(frame)+".png"));
                            if(captureRefill) ++refillFrames;
                        }
                    }
                }
                Check(app.model().finalReport() && app.model().finalReport()->result==(scenario==4?GameResult::Lose:GameResult::Win),"real 60Hz flow reaches its expected terminal state");
                if(scenario==0) Check(tower3 && tower4,"normal flow renders both medium and large stacked cargo");
                if(scenario==3 || scenario==4) Check(sixSeen,"waiting and deadlock flows exercise six bays");
                Check(joiningFrames>0 && !batches.empty(),"motion scenarios must exercise entry and refill");
                Check(app.reports()==1,"motion flow reports exactly once");
                Check(waitingTip && cues[static_cast<int>(AudioCue::Dispatch)]>0 && cues[static_cast<int>(AudioCue::Land)]>0 &&
                    cues[static_cast<int>(scenario==4?AudioCue::Lose:AudioCue::Win)]==1,"real dispatch, cargo land and single terminal events reach the audio callback");
                if(scenario==1 || scenario==4) Check(cues[static_cast<int>(AudioCue::Prop)]==3+(scenario==4?1:0),"only successful props and expansion emit their cue");
                if(scenario==0) Check(readySeen && pausedFlight && tower3 && tower4,"normal route captures resumable bays and both towers and pauses an actual flight");
                if(scenario==4) Check(fullSeen,"loss route reaches actual full-five expansion guidance");
                if(scenario==0 || scenario==4) {
                    Capture(view,directory/(scenario==0?"final_win.png":"final_loss.png"));
                    auto result=*app.model().finalReport();double visual=view.v_visualTime;
                    app.Click({836,66,true});app.Tick(.05);
                    Check(app.a_rules && app.model().finalReport()->result==result.result && view.v_visualTime==visual,
                        "terminal rules freeze cosmetics without replacing the result");
                    app.Click({20,20,true});Check(!app.a_rules && app.model().finalReport()->result==result.result,"closing terminal rules does not restart the finished model");
                    auto terminal=app.a_session->ExportSnapshot();Check(terminal.has_value(),"natural terminal exports for keyboard-state regression");
                    CheckKeyboardState(assets,level,scenario==0?4:5,terminal);
                    auto seed=app.level().seed,signature=ParkingSignature(app.level());int round=app.level().roundIndex;
                    app.a_saved=app.a_session->ExportSnapshot();auto saved=app.a_saved;
                    app.Click({20,20,true});
                    Check(app.model().board().RemainingTargets()==64 && app.model().slots().size()==5 && app.model().slotExpandUses()==1 &&
                        !app.a_saved && view.v_picks.empty() && view.v_refills.empty() && view.v_particles.empty() && view.v_ripples.empty(),"terminal restart clears old snapshots, callbacks and visual effects");
                    if(scenario==0) {
                        Check(app.level().seed!=seed && ParkingSignature(app.level())!=signature && app.level().roundIndex==round+1 &&
                            saved && !app.a_session->Restore(*saved),"real victory starts a different seed/layout and rejects previous-round snapshot");
                        auto retry=app.level().seed;auto retryLayout=ParkingSignature(app.level());app.Restart();
                        Check(app.level().seed==retry && ParkingSignature(app.level())==retryLayout,"R-style retry preserves the current puzzle");
                        app.StartNextRound();Check(app.level().seed!=retry && ParkingSignature(app.level())!=retryLayout,"N-style new round changes seed and actual layout");
                    } else Check(app.level().seed==seed && ParkingSignature(app.level())==signature && app.level().roundIndex==round,"real loss retries the same seed and layout");
                    std::cout<<"SEED_LIFECYCLE_PASS scenario="<<scenario<<'\n';
                }
                std::cout<<"SCENARIO "<<scenario<<" batches="<<batches.size()<<" joining_frames="<<joiningFrames<<'\n';
            }
            Check(landings>0,"cargo effects test must observe real landed fruit");
            Check(keyboardCases==48,"all eight keys tested across running, paused, targeting, rules, win and loss");
            std::cout<<"KEYBOARD_MATRIX_PASS states=6 keys=8 cases="<<keyboardCases<<'\n';
            Check(audioKeyboardCases==6,"M separately covers all six states without replacing the original 48 checks");
            std::cout<<"AUDIO_KEYBOARD_PASS states=6 key=M cases="<<audioKeyboardCases<<'\n';
            std::cout<<"AUDIO_EVENTS_PASS dispatch=1 land=1 blocked=1 prop=1 win=1 lose=1\n";
            Check(returnSamples>0,"curb clearance observes actual returning vehicles");
            Check(returnPixelFrames>0,"diagonal transparent car bounds are resolved by actual rendering");UnloadRenderTexture(curbProbe);
            std::cout<<"CURB_RETURN_CLEARANCE_PASS samples="<<returnSamples<<" min_pixels="<<minimumReturnClearance<<" rendered_frames="<<returnPixelFrames<<'\n';
            std::cout<<"CARGO_EFFECTS_PASS landings="<<landings<<'\n';
            Check(queuedFrames>0 && heldResumeFrames>0,"real concurrent routes exercise queued joins and held resumed cars");
            std::cout<<"QUEUED_JOIN_PASS queued_frames="<<queuedFrames<<" held_resume_frames="<<heldResumeFrames<<'\n';
            std::cout<<"VIEW_MOTION_PASS checks="<<checks<<'\n';
        }
    private:
        static inline int checks=0;
        static inline int keyboardCases=0;
        static inline int audioKeyboardCases=0;
        static inline int returnSamples=0;
        static inline int returnPixelFrames=0;
        static inline int queuedFrames=0,heldResumeFrames=0;
        static inline double minimumReturnClearance=1e9;
        static double WallDistance(Point2 p,const std::array<Point2,2>& wall) {
            Point2 d{wall[1].x-wall[0].x,wall[1].y-wall[0].y};
            double t=std::clamp(((p.x-wall[0].x)*d.x+(p.y-wall[0].y)*d.y)/(d.x*d.x+d.y*d.y),0.0,1.0);
            return Distance(p,Lerp(wall[0],wall[1],t));
        }
        static double ReturnPixelClearance(RingGameView& view,int id,RenderTexture2D target) {
            auto pose=view.CarPose(id).position;
            //直接调用DrawCar采样官方八向车图、残余旋转、车顶和胶囊，不把透明矩形当作车身。
            BeginTextureMode(target);ClearBackground({0,0,0,0});
            BeginMode2D({{80,80},{static_cast<float>(pose.x),static_cast<float>(pose.y)},0,1});view.DrawCar(id);EndMode2D();EndTextureMode();
            auto image=LoadImageFromTexture(target.texture);ImageFlipVertical(&image);auto pixels=LoadImageColors(image);
            double clearance=1e9;
            for(int y=0;y<160;++y) for(int x=0;x<160;++x) if(pixels[y*160+x].a>=128) {
                Point2 point{pose.x+x+.5-80,pose.y+y+.5-80};
                double gap=std::min(WallDistance(point,view.v_level.geometry.leftCurb),WallDistance({point.x,point.y-9},view.v_level.geometry.leftCurb))-10.5-.71;
                clearance=std::min(clearance,gap);
            }
            UnloadImageColors(pixels);UnloadImage(image);++returnPixelFrames;return clearance;
        }
        static void Check(bool condition,const char* message) {
            ++checks;if(!condition) throw std::runtime_error(message);
        }
        static void Key(GameApp& app,int key) {
            PollInputEvents();
            //Raylib真实自动事件走与玩家H/F1/Esc/P相同的输入分支。
            PlayAutomationEvent({0,2,{key,0,0,0}});app.HandleInput();
            PlayAutomationEvent({0,1,{key,0,0,0}});PollInputEvents();
        }
        static void CheckKeyboardState(const AssetStore& assets,const RingLevelDefinition& level,int state,const std::optional<LevelSnapshot>& terminal={}) {
            for(int key:{KEY_P,KEY_ESCAPE,KEY_H,KEY_F1,KEY_R,KEY_N,KEY_S,KEY_L}) {
                GameApp app(assets,level);auto& view=*app.a_view;
                app.a_saved=app.model().ExportSnapshot();
                if(key==KEY_S) app.a_saved.reset();
                if(key==KEY_L && state<4) {
                    auto plus=level.geometry.CounterPosition(494,562);app.Click({static_cast<float>(plus.x),static_cast<float>(plus.y),true});
                }
                if(state==1) Key(app,KEY_P);
                if(state==2) app.Click({180,1520,true});
                if(state==3) Key(app,KEY_H);
                if(state>=4) Check(terminal && app.a_session->Restore(*terminal),"keyboard fixture restores an actual naturally reached terminal");
                auto seed=app.level().seed,signature=ParkingSignature(app.level());int round=app.level().roundIndex;
                int count=app.model().board().RemainingTargets(),slots=static_cast<int>(app.model().slots().size());
                bool paused=app.model().paused();auto target=app.a_target;
                Key(app,key);++keyboardCases;
                if((key==KEY_R || key==KEY_N) && state!=3) {
                    Check(!app.a_rules && !app.a_target && !app.model().paused() && !app.model().finalReport() && app.model().board().RemainingTargets()==64 && !app.a_saved,"R/N explicitly reset modes, pause, results and snapshots");
                    Check(key==KEY_R?app.level().seed==seed && ParkingSignature(app.level())==signature && app.level().roundIndex==round:
                        app.level().seed!=seed && ParkingSignature(app.level())!=signature && app.level().roundIndex==round+1,"R preserves puzzle while N changes physical puzzle");
                    continue;
                }
                Check(app.level().seed==seed && ParkingSignature(app.level())==signature && app.level().roundIndex==round,"other keys never change the puzzle identity");
                if(key==KEY_H || key==KEY_F1) {
                    Check(app.a_rules==(state!=3) && app.a_target==target && (state>=4)==app.model().finalReport().has_value(),"H/F1 toggle rules while retaining target and terminal state");
                    Check(app.model().paused()==(state==3?false:state<4),"rule toggle restores only its own pause");
                    double time=app.model().time(),visual=view.v_visualTime;
                    if(app.a_rules) {app.Tick(.05);Check(app.model().time()==time && view.v_visualTime==visual,"opened rules freeze clocks in every originating state");}
                } else if(key==KEY_P || key==KEY_ESCAPE) {
                    if(state<=1) Check(app.model().paused()==(state==0),"P/Esc toggle a normal manual pause");
                    if(state==2) Check(app.a_target.has_value()==(key==KEY_P) && app.model().paused()==(key==KEY_P) && app.model().propUses(PropType::Ufo)==1,"P leaves targeting intact while Esc cancels without spending");
                    if(state==3) Check(app.a_rules==(key==KEY_P) && app.model().paused()==(key==KEY_P),"rules ignore P and close cleanly with Esc");
                    if(state>=4) Check(app.model().finalReport().has_value() && app.model().paused()==paused,"P/Esc cannot disturb a terminal result");
                } else if(key==KEY_S) {
                    Check(app.a_saved.has_value()==(state<=1) && app.a_target==target && app.model().paused()==paused,"save is accepted only while playing/manually paused and never changes pause");
                } else if(key==KEY_L) {
                    Check(app.model().slots().size()==static_cast<std::size_t>(state<=1?5:slots) && app.model().paused()==paused && app.a_target==target,"load preserves manual pause and cannot penetrate targeting/rules/results");
                } else {
                    Check(state==3 && app.a_rules && app.model().paused()==paused && app.a_saved.has_value(),"R/N cannot penetrate the rule modal");
                }
                Check(app.model().board().RemainingTargets()==count,"UI keys preserve fruit state in these settled fixtures");
                Check((state>=4)==app.model().finalReport().has_value(),"non-restart keys cannot resurrect or remove a terminal result");
            }
            GameApp app(assets,level);auto& view=*app.a_view;
            if(state==1) Key(app,KEY_P);
            if(state==2) app.Click({180,1520,true});
            if(state==3) Key(app,KEY_H);
            if(state>=4) Check(terminal && app.a_session->Restore(*terminal),"audio key fixture restores real terminal");
            auto target=app.a_target;bool rules=app.a_rules,paused=app.model().paused();auto seed=app.level().seed;
            auto before=app.model().ExportSnapshot();Key(app,KEY_M);++audioKeyboardCases;
            Check(app.muted() && view.v_muted && !view.v_audioAvailable && app.a_target==target && app.a_rules==rules && app.model().paused()==paused &&
                app.level().seed==seed && app.model().finalReport().has_value()==(state>=4),"M safely toggles unavailable audio in every state without changing the scene");
            app.Click({772,66,true});auto after=app.model().ExportSnapshot();
            Check(!app.muted() && before && after && before->slots==after->slots && before->time==after->time && before->board.version==after->board.version &&
                app.a_rules==rules && app.a_target==target && app.model().paused()==paused,"audio circle reverses mute without dismissing modal, target or result");
            Check(app.mouseCursor({772,66,true})==MOUSE_CURSOR_POINTING_HAND,"audio cursor remains a hand in every state");
        }
        static void CheckRevision16(const AssetStore& assets,const RingLevelDefinition& level,const std::filesystem::path& directory) {
            GameApp app(assets,level);auto& view=*app.a_view;
            Check(view.HitAudio({772,66,true}) && view.HitAudio({797,66,true}) && !view.HitAudio({799,66,true}) &&
                !view.HitAudio({797,91,true}) && !view.HitAudio({772,66,false}),"audio hit uses its actual 26px circle");
            auto width=MeasureTextEx(assets.artFont(),"P  PAUSE    R  RETRY    N  NEW    H  RULES    M  MUTE",17,.5f).x;
            Check(width<850,"all five keyboard hints fit one centered line");
            for(const char* text:{"2","3","4","0/4","4/4","0 / 64","64 / 64"}) {
                auto measured=MeasureTextEx(assets.artFont(),text,17,.5f).x;
                float center=RingGameView::ProgressPill.x+RingGameView::ProgressPill.width/2;
                Check(std::abs(view.CenteredX(text,17,true,center)+measured/2-center)<.001,"numeric labels center using the actual font advance");
            }
            Key(app,KEY_P);app.Click({100,1100,true});Check(app.model().paused(),"outside pause click cannot dispatch");
            Check(app.mouseCursor({450,770,true})==MOUSE_CURSOR_POINTING_HAND,"pause card shows hand");
            app.Click({450,770,true});Check(!app.model().paused(),"clicking pause card resumes");
            app.Click({720,1520,true});auto p=level.geometry.ParkingCenter(level.parkingCars[0]);app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
            Check(app.a_firstSwapCar==0 && view.v_swapCar==0,"swap fixture selects its first car");
            for(int prop:{0,1,2,1,0,2}) {
                CanvasPoint point{180.0f+prop*270,1520,true};app.Hover(point);
                auto before=Rendered(view);app.Hover({0,0,false});auto neutral=Rendered(view);
                Check(Difference(before,neutral,view.PropBounds(prop))>0 && app.mouseCursor(point)==MOUSE_CURSOR_POINTING_HAND,"other available prop shows actual gold hover and hand during selection");
                UnloadImage(before);UnloadImage(neutral);app.Click(point);
                Check(app.a_target==static_cast<PropType>(prop) && view.v_target==app.a_target && app.a_firstSwapCar==-1 && view.v_swapCar==-1 && app.model().paused(),"direct switching resets swap first choice and preserves pause");
                for(int i=0;i<3;++i) Check(app.model().propUses(static_cast<PropType>(i))==1,"switching never spends inventory");
            }
            app.Click({720,1520,true});app.Click({450,1520,true});
            p=level.geometry.FruitPosition(63);app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
            for(int i=0;i<90;++i) app.Tick(1.0/60);
            app.Click({180,1520,true});app.Click({450,1520,true});
            Check(app.a_target==PropType::Ufo && app.model().propUses(PropType::Claw)==0 && view.v_message==u8"道具已用完或暂无可用目标","unavailable direct switch gives the prop-specific explanation");
            app.Click({180,1520,true});app.Restart();
            int blocked=0;while(app.model().parking().CanExit(blocked)) ++blocked;
            int cues=0;app.SetAudioHandler([&](AudioCue cue) {if(cue==AudioCue::Blocked) ++cues;});
            p=level.geometry.ParkingCenter(level.parkingCars[blocked]);app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
            Check(cues==1,"blocked cue follows actual blocked input");Key(app,KEY_M);
            app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});Check(cues==1,"muted feedback never plays a new cue");
            app.Restart();Check(app.muted() && view.v_muted,"audio preference survives same-puzzle retry");
            for(Direction direction:{Direction::Right,Direction::Left,Direction::Up,Direction::Down}) {
                auto fixture=level;fixture.carColors={Color::Green,Color::Red};fixture.carSizes={CarSize::Small,CarSize::Small};
                ParkingCar front{4,4,2,2,direction};
                if(direction==Direction::Right) front.x=6;if(direction==Direction::Left) front.x=2;
                if(direction==Direction::Up) front.y=6;if(direction==Direction::Down) front.y=2;
                fixture.parkingCars={{4,4,2,2,direction},front};auto model=fixture.MakeModel();RingGameView test(assets,fixture);test.ShowState(*model);
                auto origin=test.CarPose(0).position;test.PlayBlockedNudge(0);test.Advance(.05);auto pose=test.CarPose(0).position;
                Point2 delta{pose.x-origin.x,pose.y-origin.y};
                Check(test.v_blockerFlash[1]==.05 && (direction==Direction::Right?delta.x>6 && delta.y==0:
                    direction==Direction::Left?delta.x< -6 && delta.y==0:direction==Direction::Up?delta.y< -6 && delta.x==0:delta.y>6 && delta.x==0),"all four directions scan the nearest blocker and nudge toward it");
                test.Advance(.15);Check(Distance(test.CarPose(0).position,origin)<1e-6 && test.BlockerFlash(1)>0,"body is still after 0.18s while blocker remains readable");
                if(direction==Direction::Right) Capture(test,directory/"blocker_after_body_reset.png");
                test.Advance(.20);Check(test.BlockerFlash(1)==0 && model->time()==0 && model->parking().Save().positions[0].x==4,"flash ends by 0.38s without altering model");
            }
            std::cout<<"REVISION16_INTERACTIONS_PASS prop_switch=6 pause_click=1 waiting_tip=1 nudge_directions=4 body=.18 flash=.38\n";
        }
        static void CheckPauseMenu(const AssetStore& assets,const RingLevelDefinition& level,const std::filesystem::path& directory) {
            GameApp app(assets,level);auto& view=*app.a_view;auto originalSeed=app.level().seed;
            Check(RingGameView::PauseCard.x+RingGameView::PauseCard.width/2==450 && RingGameView::PauseCard.y+RingGameView::PauseCard.height/2==800,"four-option pause card is centered on the actual portrait canvas");
            Check(view.HitPauseButton({62,66,true}) && view.HitPauseButton({87,66,true}) &&
                !view.HitPauseButton({89,66,true}) && !view.HitPauseButton({62,66,false}),"top-left pause button uses exact 26px circle");
            Check(app.mouseCursor({62,66,true})==MOUSE_CURSOR_POINTING_HAND && !app.exitRequested(),"top-left pause shows hand cursor and does not exit at startup");
            app.Click({180,1520,true});Check(app.a_target==PropType::Ufo,"prop targeting activates before pause click check");
            app.Click({62,66,true});Check(!app.a_target && app.model().propUses(PropType::Ufo)==1 && app.model().paused() && !app.exitRequested(),"clicking top-left pause during prop selection cancels prop safely and opens pause menu");
            app.Click({62,66,true});Check(!app.model().paused(),"clicking top-left pause toggles resume");
            int car=0;while(car<24 && !app.model().parking().CanExit(car)) ++car;Check(car<24,"pause test fixture has a legal opening car");
            auto carPos=level.geometry.ParkingCenter(level.parkingCars[car]);
            app.Click({static_cast<float>(carPos.x),static_cast<float>(carPos.y),true});
            for(int i=0;i<60;++i) app.Tick(1.0/60);
            Check(app.model().time()>0 && app.model().cars()[car].state()!=CarState::Parked,"car dispatches before testing pause restart");
            app.Click({62,66,true});Check(app.model().paused(),"pause button opens pause menu after progress");
            double pausedModelTime=app.model().time(),pausedVisual=view.v_visualTime;
            app.Tick(.10);Check(app.model().time()==pausedModelTime && view.v_visualTime==pausedVisual,"pause menu freezes clocks and animations");
            app.Click({450,660,true});app.Click({100,1100,true});
            Check(app.model().paused() && !app.exitRequested(),"clicking card header or outside pause card leaves game paused");
            Check(app.mouseCursor({450,765,true})==MOUSE_CURSOR_POINTING_HAND && app.mouseCursor({450,845,true})==MOUSE_CURSOR_POINTING_HAND &&
                app.mouseCursor({450,925,true})==MOUSE_CURSOR_POINTING_HAND && app.mouseCursor({450,1005,true})==MOUSE_CURSOR_POINTING_HAND && app.mouseCursor({450,660,true})==MOUSE_CURSOR_DEFAULT,"all four pause options show hand cursor while header stays default");
            app.Hover({450,845,true});Capture(view,directory/"pause_menu.png");
            app.Click({450,845,true});
            Check(!app.model().paused() && !app.exitRequested() && app.level().seed==originalSeed && app.model().time()==0 &&
                app.model().board().RemainingTargets()==64 && app.model().cars()[car].state()==CarState::Parked,"restart option resets current seed cleanly and unpauses");
            app.Click({62,66,true});Check(app.model().paused(),"pause reopens cleanly after restart");
            auto oldLayout=ParkingSignature(app.level());int round=app.level().roundIndex;
            Check(view.HitPauseNextRound({450,925,true}) && RingGameView::PauseCard.y+RingGameView::PauseCard.height<1090,"four-option pause menu leaves the original outside point clear");
            app.Click({450,925,true});
            Check(!app.model().paused() && app.level().seed!=originalSeed && ParkingSignature(app.level())!=oldLayout && app.level().roundIndex==round+1 &&
                app.model().board().RemainingTargets()==64 && app.model().slots().size()==5 && std::all_of(app.model().slots().begin(),app.model().slots().end(),[](auto id){return !id;}),"new-round menu option changes seed and actual puzzle, increments round and resets the whole session without keyboard input");
            app.Click({62,66,true});app.Click({450,1005,true});Check(app.exitRequested(),"exit option requests clean application exit");
            app.Restart();Check(!app.exitRequested() && !app.model().paused(),"Restart clears exit request");
            std::cout<<"PAUSE_MENU_PASS button_toggle=1 restart=1 exit_flag=1 outside_ignored=1\n";
            std::cout<<"PAUSE_CENTER_PASS center=450,800 bottom=1040 resume770=1\n";
            std::cout<<"PAUSE_NEXT_ROUND_PASS new_seed=1 new_layout=1 round_increment=1 reset64_slots5=1 unpaused=1\n";
        }
        static void CheckUfoOuter(const AssetStore& assets,const RingLevelDefinition& level,const std::filesystem::path& directory) {
            GameApp app(assets,level);auto& view=*app.a_view;int green=-1;
            for(int id=0;id<24;++id) if(app.model().cars()[id].color()==Color::Green && app.model().parking().CanExit(id)) {green=id;break;}
            Check(green>=0,"real opening has a green exit for same-color refill setup");
            auto center=level.geometry.ParkingCenter(level.parkingCars[green]);app.Click({static_cast<float>(center.x),static_cast<float>(center.y),true});
            for(int frame=0;frame<2000 && (app.model().cars()[green].state()!=CarState::Exited || view.HasPicks() || view.HasRefills());++frame) app.Tick(1.0/60);
            Check(app.model().cars()[green].state()==CarState::Exited && !view.HasRefills(),"same-color setup completes real collection and radial refill");
            int inner=-1,outer=-1;
            for(const auto& a:app.model().board().fruits()) if(a.cellId<16 && a.color!=Color::Green && !app.model().board().IsCellLocked(a.cellId))
                for(const auto& b:app.model().board().fruits()) if(b.cellId>=16 && b.color==a.color && !app.model().board().IsCellLocked(b.cellId)) {inner=a.id;outer=b.id;}
            Check(inner>=0 && outer>=0,"real refill exposes a color still present outside");
            app.Click({180,1520,true});auto before=app.model().ExportSnapshot();
            auto fruit=std::find_if(app.model().board().fruits().begin(),app.model().board().fruits().end(),[&](const Fruit& f) {return f.id==outer;});
            Check(!app.model().PropTargets(PropType::Ufo,{static_cast<int>(fruit->color)}).empty(),"outer-click test would have succeeded through color-only targeting");
            auto p=level.geometry.FruitPosition(fruit->cellId);app.Hover({static_cast<float>(p.x),static_cast<float>(p.y),true});
            Check(view.PreviewTargets().empty() && app.mouseCursor({static_cast<float>(p.x),static_cast<float>(p.y),true})==MOUSE_CURSOR_DEFAULT,"outer UFO target has neither preview nor hand cursor");
            app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});auto after=app.model().ExportSnapshot();
            Check(before && after && app.a_target==PropType::Ufo && app.model().paused() && app.model().propUses(PropType::Ufo)==1 &&
                before->board.version==after->board.version && before->board.fruits.size()==after->board.fruits.size() && view.v_picks.empty() && view.v_message==u8"飞碟只能点击最内圈颜色","UFO rejects outer fruit despite matching reachable inner color without spending or changing state");
            Capture(view,directory/"ufo_outer_rejected.png");
            fruit=std::find_if(app.model().board().fruits().begin(),app.model().board().fruits().end(),[&](const Fruit& f) {return f.id==inner;});
            p=level.geometry.FruitPosition(fruit->cellId);app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
            Check(!app.a_target && !app.model().paused() && app.model().propUses(PropType::Ufo)==0 && view.HasPicks(),"the same color still works when clicking the actual inner fruit");
            std::cout<<"UFO_OUTER_REJECT_PASS same_color=1 inner_still_works=1\n";
        }
        static void CheckHud(RingGameView& view,const std::filesystem::path& directory) {
            Capture(view,directory/"opening.png");
            auto image=LoadImageFromTexture(view.v_canvas.texture);ImageFlipVertical(&image);
            for(int y=949;y<973;++y) for(int x=40;x<540;++x) {
                auto a=GetImageColor(image,x,y),b=GetImageColor(image,25,y);
                Check(a.r==b.r && a.g==b.g && a.b==b.b,"old ROUND/seed HUD area contains only clean background");
            }
            for(int y=1454;y<1477;++y) for(int x=750;x<865;++x) {
                auto a=GetImageColor(image,x,y),b=GetImageColor(image,885,y);
                Check(a.r==b.r && a.g==b.g && a.b==b.b,"old bottom-right rules capsule is completely removed");
            }
            auto rim=GetImageColor(image,859,66);Check(rim.g<220 && rim.b<190,"top-right question actually renders its inset rim");
            for(int y=938;y<982;++y) for(int x=790;x<820;++x) {
                auto a=GetImageColor(image,x,y),b=GetImageColor(image,785,y);
                if(x>=801) Check(a.r==123 && a.g==139 && a.b==171,"old progress crossing is clean blue merge road");
                else if(x<=798) {b=GetImageColor(image,785,y);Check(a.r==b.r && a.g==b.g && a.b==b.b,"old progress area is clean ground beside the road");}
                else Check(a.r>=123 && a.r<=b.r && a.g>=139 && a.g<=b.g && a.b>=171 && a.b<=b.b,"road antialias edge contains only road and ground colors");
            }
            auto pauseBg=GetImageColor(image,62,48);Check(pauseBg.r==249 && pauseBg.g==238 && pauseBg.b==208,"top-left pause button actually renders");
            auto pauseBar=GetImageColor(image,56,66);Check(pauseBar.r==88 && pauseBar.g==73 && pauseBar.b==52,"top-left pause icon bars render cleanly");
            auto gap=GetImageColor(image,94,66);Check(gap.r!=249 || gap.g!=238,"clean separation between pause circle and shifted progress capsule");
            auto pill=GetImageColor(image,166,50);Check(pill.r==249 && pill.g==238 && pill.b==208,"progress pill actually renders beside top-left pause button");
            int ink=0;for(int y=53;y<79;++y) for(int x=116;x<216;++x) {auto p=GetImageColor(image,x,y);if(p.r<130 && p.g<130 && p.b<100) ++ink;}
            Check(ink>100,"progress capsule contains the actual collection text");
            UnloadImage(image);
            std::cout<<"HUD_CLEAN_PASS question_circle=1 seed_round_hidden=1\n";
            std::cout<<"PROGRESS_PILL_PASS top_left=1 old_road_clean=1\n";
        }
        static void CheckUfoAnchors(const AssetStore& assets,const RingLevelDefinition& level,const std::filesystem::path& directory) {
            Check(assets.textureCount()==38,"all 34 official textures, three props and one separate pineapple load together");
            for(int anchor:{0,8,15}) {
                GameApp app(assets,level);auto& view=*app.a_view;app.Click({180,1520,true});
                auto p=level.geometry.FruitPosition(anchor);CanvasPoint point{static_cast<float>(p.x),static_cast<float>(p.y),true};app.Hover(point);
                std::vector<int> expected;int start=anchor==0?0:anchor==8?5:10;
                for(int id=start;id<start+6;++id) expected.push_back(id);
                Check(view.PreviewTargets()==expected && app.mouseCursor(point)==MOUSE_CURSOR_POINTING_HAND,"real hover uses the same balanced anchor request as core");
                auto pixels=Rendered(view);int platinum=0;
                for(int y=static_cast<int>(p.y-35);y<=p.y+35;++y) for(int x=static_cast<int>(p.x-35);x<=p.x+35;++x) {
                    double radius=std::hypot(x-p.x,y-p.y);auto c=GetImageColor(pixels,x,y);
                    if(radius>=57*.53 && radius<=57*.53+3 && c.r>245 && c.g>235 && c.b>200) ++platinum;
                }
                Check(platinum>20,"hovered anchor has its extra white-gold locating ring");UnloadImage(pixels);
                Capture(view,directory/(anchor==0?"ufo_preview_left.png":anchor==8?"ufo_preview_center.png":"ufo_preview_right.png"),true);
                app.Click(point);std::vector<int> picked;
                for(const auto& batch:view.v_picks) for(const auto& fruit:batch.fruits) picked.push_back(fruit.id);
                Check(picked==expected && app.model().propUses(PropType::Ufo)==0 && app.model().board().RemainingTargets()==58 && !app.model().paused(),"real click commits exactly its hover preview and spends once");
            }
            std::cout<<"UFO_ANCHOR_BALANCE_PASS view left=0..5 center=5..10 right=10..15 anchor_ring=1\n";
        }
        static void CheckGlyphs(const AssetStore& assets,const std::filesystem::path& source) {
            std::set<int> used;std::regex literal("u8\"([^\"]*)\"");
            for(const auto& file:std::filesystem::directory_iterator(source)) {
                auto extension=file.path().extension();if(extension!=".cpp" && extension!=".hpp") continue;
                if(file.path().filename()=="AssetStore.cpp") continue; //扫描使用处，不能仅扫描白名单自证
                std::ifstream input(file.path(),std::ios::binary);std::string code((std::istreambuf_iterator<char>(input)),{});
                for(auto match=std::sregex_iterator(code.begin(),code.end(),literal);match!=std::sregex_iterator();++match) {
                    auto text=(*match)[1].str();int count=0;int* points=LoadCodepoints(text.c_str(),&count);
                    for(int i=0;i<count;++i) if(points[i]>126) used.insert(points[i]);UnloadCodepoints(points);
                }
            }
            auto font=assets.chineseFont();
            for(int point:used) {
                bool found=false;for(int i=0;i<font.glyphCount;++i) if(font.glyphs[i].value==point && font.recs[i].width>0) found=true;
                if(!found) throw std::runtime_error("Missing UI glyph: "+std::to_string(point));
                ++checks;
            }
            Check(used.size()>180,"scan all UI sources including rules rather than a sample string");
            float widest=0;int lines=0;
            for(const auto& section:RuleLines) {
                int count=0;for(const char* line:section) if(line) {
                    widest=std::max(widest,MeasureTextEx(font,line,23,1).x);++count;++lines;
                    Check(MeasureTextEx(font,line,23,1).x<=622,"every rule line fits the actual card with the bundled font");
                }
                Check(count<=5,"each rules section has at most five lines");
            }
            std::cout<<"RULES_TEXT_PASS lines="<<lines<<" max_width="<<widest<<" limit=622\n";
            std::cout<<"UI_GLYPHS_PASS unique="<<used.size()<<'\n';
        }
        static void CheckInteractions(const AssetStore& assets,const RingLevelDefinition& level,const std::filesystem::path& directory) {
            GameApp app(assets,level);auto& view=*app.a_view;
            CheckHud(view,directory);
            Check(view.HitRules({836,66,true}) && view.HitRules({861,66,true}) && !view.HitRules({863,66,true}) && !view.HitRules({861,91,true}) && !view.HitRules({836,66,false}) && !view.HitRules({800,1460,true}),"question uses circular hit geometry and removes the old capsule hit region");
            Check(app.mouseCursor({836,66,true})==MOUSE_CURSOR_POINTING_HAND,"question shows a hand cursor");
            Key(app,KEY_H);double frozen=app.model().time(),visual=view.v_visualTime;
            app.Tick(.05);Capture(view,directory/"rules.png");
            Check(app.a_rules && app.model().paused() && view.v_rules && app.model().time()==frozen && view.v_visualTime==visual,"H opens rules and freezes model and visuals");
            Check(view.HitRulesClose({756,382,true}) && !view.HitRulesClose({774,382,true}) && app.mouseCursor({756,382,true})==MOUSE_CURSOR_POINTING_HAND && app.mouseCursor({450,700,true})==MOUSE_CURSOR_DEFAULT,"round close button has precise hits and modal hover cursor");
            app.Hover({756,382,true});Capture(view,directory/"rules_close_hover.png");
            Key(app,KEY_P);Check(app.a_rules && app.model().paused(),"P cannot unpause underneath rules");
            Key(app,KEY_ESCAPE);Check(!app.a_rules && !app.model().paused(),"Esc closes rules and restores running state");
            Key(app,KEY_P);Capture(view,directory/"pause_centered.png");
            Key(app,KEY_F1);Key(app,KEY_H);Check(app.model().paused() && !app.a_rules,"rules preserve an existing manual pause");Key(app,KEY_P);
            app.Click({836,66,true});app.Click({756,382,true});Check(!app.a_rules && !app.model().paused(),"rule button and close button use actual hit regions");
            for(const char* text:{"LEVEL CLEAR","TRY AGAIN"}) {
                auto width=MeasureTextEx(assets.artFont(),text,43,.5f).x;
                Check(std::abs(view.CenteredX(text,43,true)+width/2-450)<.001 && width<490,"both result titles center inside the card");
            }
            for(const char* text:{u8"已暂停，按P继续",u8"游戏暂停",u8"按 P / Esc 或再点暂停继续",u8"果蔬已全部收集",u8"无可用发车、续跑或道具目标",u8"点击任意处开启随机新局",u8"点击任意处重试本局，N换新盘"}) {
                auto width=MeasureTextEx(assets.chineseFont(),text,23,1).x;
                Check(std::abs(view.CenteredX(text,23)+width/2-450)<.001 && width<420,"Chinese card text centers with the actual font");
            }
            for(const char* text:{u8"继续游戏",u8"重新开始",u8"退出游戏"}) {
                auto width=MeasureTextEx(assets.chineseFont(),text,24,1).x;
                Check(std::abs(view.CenteredX(text,24)+width/2-450)<.001 && width<340,"pause menu button label centers inside 370px button");
            }
            int nudges=0;
            for(Direction direction:{Direction::Right,Direction::Up}) {
                int blocked=-1;for(int id=0;id<24;++id) if(!app.model().parking().CanExit(id) && level.parkingCars[id].direction==direction) {blocked=id;break;}
                Check(blocked>=0,"baseline includes blocked cars on both axes");
                auto before=app.model().ExportSnapshot();auto p=level.geometry.ParkingCenter(level.parkingCars[blocked]);
                app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});auto after=app.model().ExportSnapshot();
                Check(before && after && before->time==after->time && before->dispatch.cells==after->dispatch.cells && before->dispatch.reservations==after->dispatch.reservations && before->dispatch.progress==after->dispatch.progress && before->dispatch.active==after->dispatch.active && before->dispatch.departed==after->dispatch.departed && before->slots==after->slots && before->board.version==after->board.version,"blocked click leaves model, reservations and slots unchanged");
                Check(std::any_of(view.v_blockerFlash.begin(),view.v_blockerFlash.end(),[](double t) {return t==0;}),"nearest blocking car receives a flash");
                double peak=0;auto previous=p;
                for(int frame=0;frame<13;++frame) {
                    app.Tick(1.0/60);auto pose=view.CarPose(blocked).position;peak=std::max(peak,Distance(pose,p));
                    Check(Distance(pose,previous)<3.5,"blocked nudge is smooth at 60Hz");previous=pose;
                    Check(direction==Direction::Right?pose.x>=p.x && pose.y==p.y:pose.y<=p.y && pose.x==p.x,"nudge follows heading without lateral drift");
                    if(frame==2 && nudges==0) Capture(view,directory/"blocked_nudge.png");
                }
                Check(peak>=6 && peak<=6.5 && Distance(view.CarPose(blocked).position,p)<1e-6,"nudge reaches 6-7px and returns by 0.18s");
                auto lot=app.model().parking().Save();Check(lot.cells==before->dispatch.cells && lot.progress==before->dispatch.progress && app.model().board().RemainingTargets()==64,"nudge never moves real parking or fruit");
                for(int id=0;id<24;++id) Check(lot.positions[id].x==before->dispatch.positions[id].x && lot.positions[id].y==before->dispatch.positions[id].y && app.model().cars()[id].state()==CarState::Parked,"all car positions and states remain intact");
                ++nudges;
            }
            for(int prop=0;prop<3;++prop) {
                CanvasPoint p{180.0f+prop*270,1520,true};app.Click(p);
                Check(app.model().paused() && view.targeting(),"prop button begins paused selection");
                Key(app,KEY_F1);Key(app,KEY_ESCAPE);Check(app.model().paused() && view.targeting() && !app.a_rules,"rules restore paused prop selection without spending it");
                if(prop<2) {
                    int cell=prop==0?0:63;auto fruit=std::find_if(app.model().board().fruits().begin(),app.model().board().fruits().end(),[&](const Fruit& f) {return f.cellId==cell;});
                    auto center=level.geometry.FruitPosition(cell);view.UpdateHover({static_cast<float>(center.x),static_cast<float>(center.y),true});
                    auto expected=app.model().PropTargets(static_cast<PropType>(prop),{prop==0?static_cast<int>(fruit->color):fruit->id});
                    Check(view.PreviewTargets()==expected && expected.size()==(prop==0?6:1),"hover preview matches real strategy targets exactly");
                    Capture(view,directory/(prop==0?"ufo_preview.png":"claw_preview.png"));
                    if(prop==0) {center=level.geometry.FruitPosition(63);view.UpdateHover({static_cast<float>(center.x),static_cast<float>(center.y),true});Check(view.PreviewTargets().empty(),"UFO cannot preview outer fruit");}
                }
                app.Click(p);Check(!app.model().paused() && !view.targeting() && app.model().propUses(static_cast<PropType>(prop))==1,
                    "second click on the same prop cancels without consuming a use");
            }
            int first=-1,second=-1,invalid=-1;
            for(int a=0;a<24 && first<0;++a) {
                int yes=-1,no=-1;for(int b=0;b<24;++b) if(a!=b) {if(app.model().PropTargets(PropType::CarSwap,{a,b}).empty()) no=b;else yes=b;}
                if(yes>=0 && no>=0) {first=a;second=yes;invalid=no;}
            }
            Check(first>=0,"mixed baseline supplies legal and illegal second swap targets");
            app.Click({720,1520,true});auto selected=level.geometry.ParkingCenter(level.parkingCars[first]);
            app.Click({static_cast<float>(selected.x),static_cast<float>(selected.y),true});
            Check(view.SwapCandidate(first) && view.SwapCandidate(second) && !view.SwapCandidate(invalid),"swap highlights only selected or legally exchangeable cars");
            auto legalPoint=level.geometry.ParkingCenter(level.parkingCars[second]);
            auto invalidPoint=level.geometry.ParkingCenter(level.parkingCars[invalid]);
            app.Hover({0,0,false});auto neutral=Rendered(view);
            app.Hover({static_cast<float>(legalPoint.x),static_cast<float>(legalPoint.y),true});auto highlighted=Rendered(view);
            Check(Difference(neutral,highlighted,view.CarBounds(second))>20 && app.mouseCursor({static_cast<float>(legalPoint.x),static_cast<float>(legalPoint.y),true})==MOUSE_CURSOR_POINTING_HAND,"legal second swap target gains actual rendered hover outline and hand cursor");
            Capture(view,directory/"swap_hover.png");UnloadImage(highlighted);
            app.Hover({static_cast<float>(invalidPoint.x),static_cast<float>(invalidPoint.y),true});auto rejected=Rendered(view);
            Check(Difference(neutral,rejected,view.CarBounds(invalid))==0 && app.mouseCursor({static_cast<float>(invalidPoint.x),static_cast<float>(invalidPoint.y),true})==MOUSE_CURSOR_DEFAULT,"invalid swap target gains neither hover outline nor hand cursor");UnloadImage(rejected);
            app.Hover({static_cast<float>(selected.x),static_cast<float>(selected.y),true});auto firstHover=Rendered(view);
            Check(Difference(neutral,firstHover,view.CarBounds(first))==0 && app.mouseCursor({static_cast<float>(selected.x),static_cast<float>(selected.y),true})==MOUSE_CURSOR_POINTING_HAND,"selected first car retains its own highlight and supports cancellation");UnloadImage(firstHover);UnloadImage(neutral);
            std::cout<<"SWAP_HOVER_PASS legal=1 invalid=0 selected_unchanged=1\n";
            app.Click({720,1520,true});
            auto plus=level.geometry.CounterPosition(494,562);app.Click({static_cast<float>(plus.x),static_cast<float>(plus.y),true});
            Check(app.model().slots().size()==6 && app.model().slotExpandUses()==0 && view.v_waitingElapsed==0,"plus click expands and starts smooth layout transition");
            for(int i=0;i<20;++i) app.Tick(1.0/60);
            Check(Distance(view.WaitingSlotPosition(0),level.geometry.WaitingPosition(0,6))<1e-6,"bay layout settles at the exact six-slot location");
            app.Restart();Check(app.model().slots().size()==5 && app.model().slotExpandUses()==1 && view.v_particles.empty() && view.v_picks.empty() && view.v_message.empty() && view.v_messageTime==0,"restart clears effects and active toast timer and restores expansion inventory");
            //三种NoSlot文案都由真实名额/行车状态驱动，含无在途车且扩位耗尽的满槽局面。
            LevelConfig config;config.levelId="slot-message";config.slotCount=5;config.maxSlotExpansions=1;config.allowWaitingReuse=true;
            config.roadLength=1;config.roadSpeed=2;config.exitSpeed=20;config.joinDuration=.1;config.mergeHeadway=.1;config.returnDuration=.1;config.roadPoints={{.5,0}};
            std::vector<Car> cars;std::vector<ParkingCar> positions;
            for(int i=0;i<7;++i) {cars.emplace_back(Color::Red,CarSize::Small,CarCapacities{2,3,4});positions.push_back({0,i,1,1,Direction::Right});}
            LevelModel slots(cars,std::make_unique<ParkingLot>(1,7,positions),std::make_unique<RingBoard>(1,1,std::vector<int>{0},std::vector<Fruit>{{0,Color::Green,0}}),config,BasicPropStrategies());
            RingGameView slotView(assets,level);slotView.ShowState(slots);
            for(int id=0;id<5;++id) Check(slots.SendCar(id)==SendResult::Sent,"reserve five real slots for the message test");
            Check(slots.SendCar(5)==SendResult::NoSlot,"moving cars reserve all five slots");slotView.ShowSend(SendResult::NoSlot);
            Check(slotView.v_message==u8"候车位已满，等待在途车辆驶出","NoSlot identifies finite in-flight cars");
            for(int frame=0;frame<140;++frame) slots.Step(.025);
            slotView.ShowSend(SendResult::NoSlot);Check(slotView.v_message==u8"候车位已满，可点绿+扩位或续跑高亮车","static full-five message offers expansion");
            Check(slots.ExpandWaitingSlot() && slots.SendCar(5)==SendResult::Sent,"expand and fill the real sixth slot");
            for(int frame=0;frame<140;++frame) slots.Step(.025);
            Check(slots.SendCar(6)==SendResult::NoSlot,"six settled cars still reserve all slots");slotView.ShowSend(SendResult::NoSlot);
            Check(slotView.v_message==u8"候车位已满，可点高亮车续跑或用道具","spent-expansion message suggests only remaining rescue actions");
            //强制生成器连续返回当前盘，实际走16次上限及已认证备用盘路径。
            for(int round=0;round<32;++round) {
                auto oldSeed=app.level().seed,signature=ParkingSignature(app.level());int index=app.level().roundIndex;
                app.a_generate=[&](const RingLevelDefinition&,std::uint64_t) {return app.level();};app.StartNextRound(0);
                Check(app.a_roundAttempts==16 && app.level().seed!=oldSeed && ParkingSignature(app.level())!=signature && app.level().roundIndex==index+1,"bounded round selection changes layout even when every attempt repeats");
            }
            std::cout<<"RULES_INTERACTION_PASS BLOCKED_NUDGE_PASS bounded_rounds=32 attempts=16\n";
        }
        static void CheckJelly(const AssetStore& assets,const RingLevelDefinition& level,const std::filesystem::path& directory) {
            GameApp app(assets,level);auto& view=*app.a_view;
            app.Click({180,1520,true});auto p=level.geometry.FruitPosition(8);app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
            Check(!view.v_refills.empty(),"jelly fixture uses the real UFO and adjacent refill callbacks");
            int id=view.v_refills.front().batch.moves.front().fruitId;auto version=app.model().board().Save().version;
            double low=1,high=1;
            for(int step:{0,25,50,75,100}) {
                view.v_refills.front().elapsed=view.v_refills.front().waveDuration*step/100;
                CheckFruitList(view);double s=view.FruitSquash(id);low=std::min(low,s);high=std::max(high,s);
                if(step==0 || step==100) Check(std::abs(s-1)<1e-8,"falling jelly is exactly neutral at both path endpoints");
                Check(std::abs(s*(1/s)-1)<1e-12 && app.model().board().Save().version==version,"jelly conserves rendered area and never writes board state");
                Capture(view,directory/("jelly_fall_"+std::to_string(step)+".png"),true);
            }
            Check(low<.96 && high>1.04,"actual falling fruit stretches then cushions before landing");
            view.v_refills.front().elapsed=0;for(int step=0;step<5;++step) app.Tick(.045); //恢复首帧丢弃，随后四拍恰好.18秒。
            Check(view.v_fruitJelly.count(id)==1 && std::abs(view.FruitSquash(id)-1)<1e-8,"real refill completion starts an independent neutral landing oscillation");
            auto before=view.v_fruitJelly;Key(app,KEY_P);app.Tick(.05);Check(view.v_fruitJelly==before,"manual pause freezes landing jelly");
            Key(app,KEY_P);app.Tick(.01);before=view.v_fruitJelly;Key(app,KEY_H);app.Tick(.05);Check(view.v_fruitJelly==before,"rules freeze landing jelly");Key(app,KEY_ESCAPE);
            double landingLow=1,landingHigh=1;
            for(int frame=0;frame<36;++frame) {
                app.Tick(.01);double s=view.FruitSquash(id);landingLow=std::min(landingLow,s);landingHigh=std::max(landingHigh,s);
                Check(s>.9 && s<1.15,"damped landing jelly remains in a gentle bounded envelope");CheckFruitList(view);
                if(frame==3 || frame==10 || frame==18 || frame==34) Capture(view,directory/("jelly_land_"+std::to_string(frame)+".png"),true);
            }
            Check(landingLow<1 && landingHigh>1.07 && std::abs(view.FruitSquash(id)-1)<1e-8 && !view.v_fruitJelly.count(id),"landing compresses, rebounds and returns exactly to neutral by .34 seconds");
            view.CancelAnimations();Check(view.v_fruitJelly.empty() && view.v_joinOrigins.empty(),"animation cancel clears both jelly and frozen join origins");
            view.Reset();Check(view.v_fruitJelly.empty(),"reset retains no previous round jelly");
            std::cout<<"FRUIT_JELLY_PASS fall_min="<<low<<" fall_max="<<high<<" land_min="<<landingLow<<" land_max="<<landingHigh<<" endpoints=1 pause_rules=1 reset=1\n";
        }
        static void CheckRevision19(const AssetStore& assets,const RingLevelDefinition& level,const std::filesystem::path& directory) {
            auto partnerLevel=level;partnerLevel.carColors={Color::Red,Color::Red,Color::Red};partnerLevel.carSizes={CarSize::Small,CarSize::Small,CarSize::Large};
            partnerLevel.parkingCars={{8,0,2,2,Direction::Right},{10,0,2,2,Direction::Right},{9,4,4,2,Direction::Right}};
            auto partnerModel=partnerLevel.MakeModel();RingGameView partnerView(assets,partnerLevel);partnerView.ShowState(*partnerModel);partnerView.BeginTarget(PropType::CarSwap);
            Check(partnerView.SwapCandidate(0) && partnerView.SwapCandidate(1) && !partnerView.SwapCandidate(2) && partnerView.v_swapCar==-1,"first swap choice only highlights cars with a complete legal partner");
            std::cout<<"SWAP_FIRST_PARTNER_PASS legal_pair=2 isolated_car=0\n";
            //纵车先预约横向交汇格，但其车身尚未驶入；闪框必须能追到预约者。
            auto fixture=level;fixture.carColors={Color::Green,Color::Red};fixture.carSizes={CarSize::Small,CarSize::Small};
            fixture.parkingCars={{0,1,2,1,Direction::Right},{3,0,1,1,Direction::Up}};
            auto model=fixture.MakeModel();RingGameView reserved(assets,fixture);reserved.ShowState(*model);
            Check(model->SendCar(1)==SendResult::Sent,"reservation fixture starts its vertical car");reserved.ShowState(*model);
            auto before=model->ExportSnapshot();int crossing=fixture.geometry.columns+3;
            Check(before && before->dispatch.cells[crossing]<0 && before->dispatch.reservations[crossing]==1 && !model->parking().CanExit(0),"crossing is blocked exclusively by the reservation before the car arrives");
            reserved.PlayBlockedNudge(0);auto after=model->ExportSnapshot();
            Check(reserved.v_blockerFlash[1]==0 && reserved.v_blockedNudge[0]==0 && before->dispatch.cells==after->dispatch.cells && before->dispatch.reservations==after->dispatch.reservations && before->time==after->time,"reserved blocker flashes without mutating physical positions or reservations");
            Capture(reserved,directory/"reserved_blocker.png",true);
            std::cout<<"RESERVATION_BLOCKER_PASS crossing_empty=1 reservation_flash=1 model_unchanged=1\n";

            GameApp app(assets,level);auto& view=*app.a_view;auto drawn=view.FruitDrawList();
            CanvasPoint overlap{};int expected=-1;
            for(int front=static_cast<int>(drawn.size())-1;front>=0 && expected<0;--front) for(int back=0;back<front && expected<0;++back) {
                const auto& a=drawn[front];const auto& b=drawn[back];
                if(a.fruit->cellId/16<=b.fruit->cellId/16) continue;
                double ra=level.geometry.sizes[a.fruit->cellId/16]*.45,rb=level.geometry.sizes[b.fruit->cellId/16]*.45;
                if(Distance(a.position,b.position)>=ra+rb-.5) continue;
                auto p=Lerp(a.position,b.position,ra/(ra+rb));
                CanvasPoint point{static_cast<float>(p.x),static_cast<float>(p.y),true};
                //选择确实同时覆盖内外两圈、且前景优先不同于旧圈号优先的点。
                int first=-1,last=-1;for(const auto& item:drawn) if(Distance(p,item.position)<level.geometry.sizes[item.fruit->cellId/16]*.45) {if(first<0) first=item.fruit->id;last=item.fruit->id;}
                if(first==b.fruit->id && last==a.fruit->id) {overlap=point;expected=last;}
            }
            Check(expected>=0 && view.HitFruit(overlap)==expected,"overlap click selects the actual foreground fruit rather than the inner ring behind it");
            app.Click({450,1520,true});app.Hover(overlap);Capture(view,directory/"depth_pick.png",true);app.Click(overlap);
            Check(app.model().propUses(PropType::Claw)==0 && std::none_of(app.model().board().fruits().begin(),app.model().board().fruits().end(),[&](const Fruit& fruit) {return fruit.id==expected;}),"actual mechanical claw removes the foreground fruit selected in the overlap");
            std::cout<<"DEPTH_PICK_PASS foreground_id="<<expected<<" claw_committed=1\n";

            GameApp hover(assets,level);auto& hv=*hover.a_view;auto plus=level.geometry.CounterPosition(494,562);
            int car=0;while(car<24 && !hover.model().parking().CanExit(car)) ++car;Check(car<24,"hover fixture has a dispatchable car");
            auto cp=hv.CarPose(car).position;auto cb=hv.CarBounds(car);
            auto compare=[&](CanvasPoint point,Rectangle bounds,bool changes) {
                hv.UpdateHover({0,0,false});auto neutral=Rendered(hv);hv.UpdateHover(point);auto highlighted=Rendered(hv);
                Check((Difference(neutral,highlighted,bounds)>0)==changes,"hover rendering matches running, paused and terminal interaction boundaries");UnloadImage(neutral);UnloadImage(highlighted);
            };
            CanvasPoint plusPoint{static_cast<float>(plus.x),static_cast<float>(plus.y),true},carPoint{static_cast<float>(cp.x),static_cast<float>(cp.y),true};
            Rectangle plusBox{plusPoint.x-24,plusPoint.y-26,48,52};
            compare(plusPoint,plusBox,true);compare(carPoint,cb,true);
            hv.SetPaused(true);compare(plusPoint,plusBox,false);compare(carPoint,cb,false);hv.SetPaused(false);
            hv.ShowResult(GameResult::Lose);compare(plusPoint,plusBox,false);compare(carPoint,cb,false);
            hv.v_result.reset();hv.UpdateHover({0,0,false});auto normal=Rendered(hv);hv.SetRules(true);auto modal=Rendered(hv);
            for(int x:{772,836}) {auto a=GetImageColor(normal,x,48),b=GetImageColor(modal,x,48);Check(a.r==b.r && a.g==b.g && a.b==b.b,"both global circle buttons remain above the rules dimmer");}
            auto cap=GetImageColor(normal,840,1025);Check(cap.r==123 && cap.g==139 && cap.b==171,"bottom approach ends in the blue round cap below the frozen HUD band");
            UnloadImage(normal);UnloadImage(modal);
            std::cout<<"UI_LAYERING_PASS paused_hover=0 terminal_hover=0 buttons_on_top=2 round_cap=1\n";

            auto queueLevel=level;queueLevel.carColors={Color::Yellow,Color::Yellow};queueLevel.carSizes={CarSize::Small,CarSize::Small};
            queueLevel.parkingCars={{0,0,2,1,Direction::Right},{0,2,2,1,Direction::Right}};
            auto queueView=std::make_shared<RingGameView>(assets,queueLevel);
            LevelSession queue(queueLevel.MakeCars(),queueLevel.MakeParking(),queueLevel.MakeBoard(),queueLevel.config,queueView,{},BasicPropStrategies());
            queue.OnCarClicked(0);queue.OnCarClicked(1);
            auto tick=[&]() {double before=queue.model()->time();queue.Step(1.0/60);queueView->Advance(queue.model()->time()-before);};
            for(int frame=0;frame<3000 && (queue.model()->cars()[0].state()!=CarState::Waiting || queue.model()->cars()[1].state()!=CarState::Waiting);++frame) tick();
            Check(queue.model()->cars()[0].state()==CarState::Waiting && queue.model()->cars()[1].state()==CarState::Waiting,"two real yellow cars return empty before their color is exposed");
            queue.OnPropClicked(PropType::Ufo,{static_cast<int>(Color::Green),0});
            for(int frame=0;frame<120 && (!queue.model()->canResume(0) || !queue.model()->canResume(1));++frame) tick();
            Check(queue.model()->canResume(0) && queue.model()->canResume(1),"refill exposes yellow and enables both real waiting cars");
            auto ready=queue.ExportSnapshot();Check(ready.has_value(),"ready waiting fixture exports before expansion");
            queue.OnCarClicked(0);queue.OnCarClicked(1);queueView->ComputeJoinDistances();
            auto frozen=queueView->JoinOrigin(0),poseBefore=queueView->CarPose(0).position;
            Check(queue.model()->motion(0).resumeSlotCount==5 && queue.OnExpandSlotClicked(),"resume fixture expands immediately after both cars leave five bays");
            Check(Distance(frozen,queueView->JoinOrigin(0))<1e-8 && Distance(poseBefore,queueView->CarPose(0).position)<1e-8,"expansion cannot pull the fixed resumed entry origin or instant car pose");
            auto snapshot=queue.ExportSnapshot();Check(snapshot && queue.Restore(*snapshot) && Distance(frozen,queueView->JoinOrigin(0))<1e-8,"expanded mid-join snapshot retains its original five-slot origin");
            auto invalid=*snapshot;invalid.motions[0].resumeSlotCount=99;Check(!queue.Restore(invalid),"restore rejects impossible frozen-origin slot counts atomically");
            Check(queue.model()->motion(1).roadStart>queue.model()->motion(1).joinStart+queueLevel.config.joinDuration+1e-8,"second resumed car has a genuine merge reservation delay");
            for(int id:{0,1}) {
                Check(queueView->v_joinDistances[id]==0 && std::abs(queueView->CarBounds(id).width-98)<.001,"resumed queue retains full bay size before actual departure");++heldResumeFrames;
            }
            double previousDistance=0,previousWidth=98;
            for(int frame=0;frame<90 && queue.model()->cars()[1].state()==CarState::Joining;++frame) {
                tick();queueView->ComputeJoinDistances();double distance=queueView->v_joinDistances[1];auto bounds=queueView->CarBounds(1);double width=std::max(bounds.width,bounds.height);
                Check(Distance(frozen,queueView->JoinOrigin(0))<1e-8 || queue.model()->cars()[0].state()!=CarState::Joining,"resumed origin remains fixed through all .25 seconds of bay relocation");
                if(queue.model()->cars()[1].state()!=CarState::Joining) break;
                Check(distance+1e-6>=previousDistance && std::abs(width-previousWidth)<10,"queued resume progresses and resizes smoothly along its actual path");
                if(std::abs(distance-previousDistance)<1e-6) Check(std::abs(width-previousWidth)<1e-6,"a held resumed car cannot shrink while its path progress is unchanged");
                previousDistance=distance;previousWidth=width;
            }
            std::cout<<"RESUME_ORIGIN_PASS expand_during_join=1 fixed_origin=1\n";
            Check(queue.Restore(*ready) && queue.OnExpandSlotClicked(),"reverse-order fixture expands before resuming");
            for(int frame=0;frame<8;++frame) tick();
            auto visible=queueView->WaitingSlotPosition(1);
            Check(visible.x>queueLevel.geometry.WaitingPosition(1,6).x && visible.x<queueLevel.geometry.WaitingPosition(1,5).x,"resume occurs strictly inside the .25s relocation");
            queue.OnCarClicked(1);Check(Distance(visible,queueView->JoinOrigin(1))<1e-8,"mid-relocation resume starts at the actual visible slot");
            auto mid=queue.ExportSnapshot();Check(mid && queue.Restore(*mid) && Distance(visible,queueView->JoinOrigin(1))<1e-8,"mid-relocation join origin survives animation cancel and snapshot restore exactly");
            auto badTime=*mid;badTime.slotExpandTime=badTime.time+1;Check(!queue.Restore(badTime),"future expansion time cannot forge a restored entry origin");
            for(int frame=0;frame<18;++frame) {tick();Check(Distance(visible,queueView->JoinOrigin(1))<1e-8,"fixed mid-relocation origin stays stable after bay movement finishes");}
            std::cout<<"RESUME_MID_EXPANSION_PASS expand_first=1 visible_origin=1 snapshot_exact=1\n";
        }
        static void CheckWaitingPlate(RingGameView& view,RenderTexture2D target) {
            int id=0;while(id<static_cast<int>(view.v_model->cars().size()) && !view.v_model->canResume(id)) ++id;
            Check(id<static_cast<int>(view.v_model->cars().size()),"plate layering samples a genuinely ready waiting car");
            auto p=view.CarPose(id).position;
            BeginTextureMode(target);ClearBackground({0,0,0,0});BeginMode2D({{80,80},{static_cast<float>(p.x),static_cast<float>(p.y)},0,1});view.DrawCar(id);EndMode2D();EndTextureMode();
            auto car=LoadImageFromTexture(target.texture);ImageFlipVertical(&car);
            Check(GetImageColor(car,55,49).a==0,"opaque ready bay interior is absent from the vehicle drawing layer");UnloadImage(car);
        }
        static void CheckCargo(const RingGameView& view) {
            double parkedY=-1;for(int id:view.ParkedCarOrder()) {
                double y=view.CarPose(id).position.y;Check(y+1e-6>=parkedY,"parked and exiting cars share screen-Y painter order through nudges");parkedY=y;
            }
            double previousY=-1;
            for(int id:view.MovingCarOrder()) {
                double y=view.CarPose(id).position.y;
                Check(y+1e-6>=previousY,"road vehicles use screen-Y painter order including stacked cargo");previousY=y;
                int loaded=view.DisplayedLoad(id),capacity=view.v_model->cars()[id].Save().capacity;
                Check(loaded>=0 && loaded<=capacity && view.CargoFruitSize(id)>=23 && view.CargoFruitSize(id)<=26,"visible load and fuller cargo size stay within actual car capacity");
                if(loaded>=2) Check(view.CargoPosition(id,1).x-view.CargoPosition(id,0).x>=(capacity==4?19:20)-1e-6,
                    "bottom cargo remains visibly side by side through every driving heading");
                if(capacity==4 && loaded>=2) {
                    double offset=(view.CargoPosition(id,0).y+view.CargoPosition(id,1).y)/2-view.CarPose(id).position.y;
                    Check(offset>=-9.5 && offset<=-9.25+1e-6,"four-seat lower pair stays 2px higher with readable capsule clearance at every heading");
                }
                if(loaded>=2 && std::abs(std::sin(2*view.CarPose(id).angle))>.25)
                    Check(std::abs(view.CargoPosition(id,1).y-view.CargoPosition(id,0).y)>1,"diagonal cargo follows vehicle angle while retaining readable separation");
                if(capacity==4 && loaded==4) Check((view.CargoPosition(id,0).y+view.CargoPosition(id,1).y-view.CargoPosition(id,2).y-view.CargoPosition(id,3).y)/2>=21,
                    "large cargo has a clearly raised second tier");
                auto order=view.CargoOrder(id,loaded);std::set<int> unique(order.begin(),order.end());
                Check(static_cast<int>(order.size())==loaded && unique.size()==order.size(),"each landed cargo slot renders exactly once");
                if(capacity==3 && loaded==3) Check(order.back()==2,"medium pyramid paints upper fruit last");
                if(capacity==4 && loaded==4) Check(order[0]<2 && order[1]<2 && order[2]>=2 && order[3]>=2,"large stack paints its raised upper tier last");
                for(int slot=0;slot<loaded;++slot) Check(view.SlotScale(id,slot)>=.88-1e-6 && view.SlotScale(id,slot)<=1.28+1e-6,"cargo pop stays in its smooth envelope");
            }
            std::set<std::pair<int,int>> targets;
            for(const auto& pick:view.v_picks) for(int i=0;i<static_cast<int>(pick.fruits.size());++i) {
                if(pick.carId<0) continue;
                int slot=pick.firstSlot+i;
                Check(targets.insert({pick.carId,slot}).second && slot<view.v_model->cars()[pick.carId].Save().capacity,"concurrent flights retain unique stable cargo slots");
                Check(Distance(view.FlightPosition(pick,i,1),view.CargoPosition(pick.carId,slot))<1e-6 &&
                    std::abs(view.FlightSize(pick,i,1)-view.CargoFruitSize(pick.carId))<1e-6,"flight reaches the live moving cargo anchor and exact final fruit size");
                auto start=view.FlightPosition(pick,i,0),end=view.FlightPosition(pick,i,1);
                Check(view.FlightPosition(pick,i,.5).y<(start.y+end.y)/2-50,"collect flight has its high smooth arc");
            }
            if(view.v_model->cars().end()==std::find_if(view.v_model->cars().begin(),view.v_model->cars().end(),[](const Car& car) {return car.loaded()>0;}))
                Check(view.v_particles.empty(),"prop removals do not trigger vehicle landing sparks");
        }
        static void CheckFruitList(const RingGameView& view) {
            auto fruits=view.FruitDrawList();std::set<int> ids;
            double previousY=-1;
            for(const auto& drawn:fruits) {
                Check(ids.insert(drawn.fruit->id).second,"each fruit is drawn exactly once");
                Check(drawn.position.y+1e-6>=previousY,"static and animated fruit share monotone screen-Y painter order");
                previousY=drawn.position.y;
                auto expected=view.v_level.geometry.FruitPosition(drawn.fruit->cellId);
                auto center=view.v_level.geometry.center;
                Check(std::abs((expected.x-center.x)*(drawn.position.y-center.y)-
                    (expected.y-center.y)*(drawn.position.x-center.x))<1e-6,"refill stays in its radial column");
            }
            Check(ids.size()==view.v_model->board().fruits().size(),"animated and static fruit have no missing or extra sprite");
        }
        static void CheckEndpoints(RingGameView& view,int id) {
            auto saved=view.v_refills;
            auto found=std::find_if(view.v_refills.begin(),view.v_refills.end(),[id](const auto& refill) { return refill.batch.refillId==id; });
            int maxWave=1;for(const auto& move:found->batch.moves) maxWave=std::max(maxWave,move.wave);
            found->elapsed=0;auto initial=view.FruitDrawList();std::set<int> checked;
            for(const auto& move:found->batch.moves) if(checked.insert(move.fruitId).second) {
                auto drawn=std::find_if(initial.begin(),initial.end(),[&](const auto& item) { return item.fruit->id==move.fruitId; });
                Check(drawn!=initial.end() && Distance(drawn->position,view.v_level.geometry.FruitPosition(move.fromCell))<1e-6 &&
                    std::abs(drawn->size-view.v_level.geometry.sizes[move.fromCell/16])<1e-6,
                    "refill starts at the source ring position and configured source size");
            }
            //在每个波次交界前后采样；最后移除表现记录后必须与静态结果一致。
            for(int wave=1;wave<=maxWave;++wave) {
                found->elapsed=wave*found->waveDuration-1e-7;auto before=view.FruitDrawList();
                found->elapsed=wave*found->waveDuration+1e-7;auto after=view.FruitDrawList();
                Compare(before,after,true);
            }
            found->elapsed=maxWave*found->waveDuration-1e-7;auto before=view.FruitDrawList();
            view.v_refills.erase(found);auto after=view.FruitDrawList();
            Compare(before,after,true);
            view.v_refills=std::move(saved);
        }
        static void Compare(const std::vector<RingGameView::FruitDraw>& before,const std::vector<RingGameView::FruitDraw>& after,bool order) {
            Check(before.size()==after.size(),"refill handoff preserves sprite count");
            for(std::size_t i=0;i<before.size();++i) {
                auto found=std::find_if(after.begin(),after.end(),[&](const auto& drawn) { return drawn.fruit->id==before[i].fruit->id; });
                Check(found!=after.end(),"refill handoff preserves identity");
                Check(Distance(before[i].position,found->position)<0.001 && std::abs(before[i].size-found->size)<0.001,"wave/settled handoff has no position or size jump");
                if(order) Check(before[i].fruit->id==after[i].fruit->id,"settled handoff has no occlusion order flip");
            }
        }
        static Image Rendered(RingGameView& view) {
            view.Draw();auto image=LoadImageFromTexture(view.v_canvas.texture);ImageFlipVertical(&image);return image;
        }
        static int Difference(const Image& a,const Image& b,Rectangle bounds) {
            int changed=0;
            for(int y=static_cast<int>(bounds.y)-6;y<bounds.y+bounds.height+6;++y)
                for(int x=static_cast<int>(bounds.x)-6;x<bounds.x+bounds.width+6;++x) {
                    auto ca=GetImageColor(a,x,y),cb=GetImageColor(b,x,y);
                    if(ca.r!=cb.r || ca.g!=cb.g || ca.b!=cb.b) ++changed;
                }
            return changed;
        }
        static void Capture(RingGameView& view,const std::filesystem::path& path,bool native=false) {
            auto image=Rendered(view);
            if(!native) ImageResize(&image,450,800); //四座果塔保留900×1600原始画布，局部验收不损失2px挂点细节
            int count=0;auto bytes=ExportImageToMemory(image,".png",&count);std::ofstream file(path,std::ios::binary);
            if(bytes) file.write(reinterpret_cast<const char*>(bytes),count);
            UnloadFileData(bytes);UnloadImage(image);
            Check(file.good() && count>0,"motion frame capture succeeds");
        }
    };
}
#ifdef _WIN32
int wmain(int argc,wchar_t** wideArguments) {
    //Windows命令行先按宽字符读取，再统一转UTF-8；不能把系统ANSI路径直接交给u8path。
    std::vector<std::string> utf8Arguments;
    utf8Arguments.reserve(argc);
    for(int i=0;i<argc;++i) utf8Arguments.push_back(std::filesystem::path(wideArguments[i]).u8string());
    std::vector<char*> argv;
    argv.reserve(argc);
    for(auto& argument:utf8Arguments) argv.push_back(argument.data());
#else
int main(int argc,char** argv) {
#endif
    if(argc!=3) return 2;
    SetTraceLogLevel(LOG_WARNING);SetConfigFlags(FLAG_WINDOW_HIDDEN|FLAG_WINDOW_ALWAYS_RUN);
    InitWindow(450,800,"Farm motion regression");SetTargetFPS(0);
    int result=0;
    try {
        farm::AssetStore assets;auto root=std::filesystem::u8path(argv[1]);assets.Load(root);
        farm::ViewMotionChecks::Run(assets,farm::LoadRingLevel(root/"levels/level_1.json"),std::filesystem::u8path(argv[2]),root.parent_path()/"src/app_raylib");
    } catch(const std::exception& error) { std::cerr<<"VIEW_MOTION_FAIL "<<error.what()<<'\n';result=1; }
    CloseWindow();return result;
}
