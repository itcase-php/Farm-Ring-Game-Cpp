#include "GameApp.hpp"
#include <chrono>

namespace farm {
    GameApp::GameApp(const AssetStore& assets,RingLevelDefinition level,std::optional<std::uint64_t> seed) : a_base(std::move(level)),
        a_level(seed?GenerateRingLevel(a_base,*seed):a_base),
        a_alternate(GenerateRingLevel(a_base,a_base.alternateSeed)),
        a_view(std::make_shared<RingGameView>(assets,a_level)) {
        if(ParkingSignature(a_alternate)==ParkingSignature(a_base) || a_alternate.seed==a_base.seed)
            throw std::runtime_error("certified alternate round must differ from baseline");
        Restart();
    }
    std::uint64_t GameApp::RandomSeed() {
        std::random_device random;
        return ReadableSeed((static_cast<std::uint64_t>(random())<<32)^random()^
            static_cast<std::uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
    }
    void GameApp::StartNextRound(std::optional<std::uint64_t> seed) {
        //先取消旧局所有回调和表现，再替换视图引用的关卡数据；旧快照不能跨种子复活。
        int round=a_level.roundIndex+1;auto previous=a_level.seed,signature=ParkingSignature(a_level);
        auto next=a_base;a_roundAttempts=0;
        for(;a_roundAttempts<16;++a_roundAttempts) {
            next=a_generate(a_base,seed?*seed:RandomSeed());seed.reset();
            if(next.seed!=previous && ParkingSignature(next)!=signature) {++a_roundAttempts;break;}
        }
        //两个已认证且不同的盘面保证极端生成器回退也能有限换盘，绝不继续无界重试。
        if(next.seed==previous || ParkingSignature(next)==signature)
            next=(a_base.seed!=previous && ParkingSignature(a_base)!=signature)?a_base:a_alternate;
        a_session.reset();a_view->Reset();a_saved.reset();a_level=std::move(next);
        a_level.roundIndex=round;Restart();
    }
    void GameApp::Restart() {
        a_session.reset(); a_view->Reset(); a_target.reset(); a_firstSwapCar=-1;a_autoIndex=0; a_propPhase=0; a_reports=0;a_readyCar=-1;a_exerciseWaiting=false;
        a_saved.reset();a_autoPlan.clear();a_swapPair.clear();a_actionRunning=false;a_exitRequested=false;
        a_rules=false;a_rulesResume=false;
        HostContext host;
        host.onLevelEnded=[this](const ResultReport& report) { ++a_reports;EmitAudio(report.result==GameResult::Win?AudioCue::Win:AudioCue::Lose); };
        a_session=std::make_unique<LevelSession>(a_level.MakeCars(),a_level.MakeParking(),a_level.MakeBoard(),
            a_level.config,a_view,host,BasicPropStrategies());
        a_view->SetAudioState(a_audioAvailable,a_muted);
    }
    void GameApp::SetAudioHandler(std::function<void(AudioCue)> handler) {
        a_audioHandler=std::move(handler);
        a_view->SetAudioHandler([this](AudioCue cue) { EmitAudio(cue); });
    }
    void GameApp::ToggleMute() {
        a_muted=!a_muted;a_view->SetAudioState(a_audioAvailable,a_muted);
        a_view->Message(!a_audioAvailable?u8"当前无可用音频设备":a_muted?u8"已静音":u8"音乐已开启");
    }
    void GameApp::CancelTarget() {
        if(!a_target) return;
        a_target.reset();a_firstSwapCar=-1;a_view->EndTarget();a_session->Resume();
    }
    void GameApp::ToggleRules() {
        if(a_rules) {
            a_rules=false;a_view->SetRules(false);
            if(a_rulesResume) a_session->Resume();
            a_rulesResume=false;
        } else {
            a_rulesResume=!model().paused() && !model().finalReport();
            if(a_rulesResume) a_session->Pause();
            a_rules=true;a_view->SetRules(true);
        }
    }
    void GameApp::Click(CanvasPoint point) {
        //音频是全局表现偏好，不能关闭规则、提交道具或重开终局。
        if(a_view->HitAudio(point)) {ToggleMute();return;}
        if(a_rules) {
            if(a_view->HitRules(point) || a_view->CloseRules(point)) ToggleRules();
            return;
        }
        if(a_view->HitRules(point)) {ToggleRules();return;}
        if(model().finalReport()) {
            //胜负终局统一整屏点击重开，包含结算框外和窗口留白，不依赖键盘
            if(model().finalReport()->result==GameResult::Win) StartNextRound();else Restart();
            return;
        }
        if(!point.inside) return;
        if(a_view->HitPauseButton(point)) {
            if(a_target) {CancelTarget();a_session->Pause();}
            else if(model().paused()) a_session->Resume();
            else a_session->Pause();
            return;
        }
        if(a_target) {
            int clickedProp=a_view->HitProp(point);
            if(clickedProp>=0) {
                auto other=static_cast<PropType>(clickedProp);
                if(other==*a_target) CancelTarget();
                else if(model().HasValidPropTarget(other)) {a_target=other;a_firstSwapCar=-1;a_view->BeginTarget(other);}
                else a_view->Message(u8"道具已用完或暂无可用目标");
                return;
            }
            if(*a_target==PropType::CarSwap) {
                int id=a_view->HitCar(point);
                if(id<0 || model().cars()[id].state()!=CarState::Parked) {
                    a_view->Message(u8"请选择停车场内未发车的车辆");return;
                }
                if(a_firstSwapCar<0 || a_firstSwapCar==id) {
                    if(a_firstSwapCar<0 && !a_view->SwapCandidate(id)) {a_view->Message(u8"这辆车暂无可交换搭档");return;}
                    a_firstSwapCar=a_firstSwapCar==id?-1:id;
                    a_view->SelectSwapCar(a_firstSwapCar);return;
                }
                std::vector<int> pair{a_firstSwapCar,id};
                if(model().PropTargets(PropType::CarSwap,pair).empty()) {
                    a_view->Message(u8"这两辆车当前位置放不下，请换一辆");return;
                }
                CancelTarget();a_session->OnPropClicked(PropType::CarSwap,pair);
                EmitAudio(AudioCue::Prop);
                a_view->Message(u8"车辆位置已交换");return;
            }
            int id=a_view->HitFruit(point);
            if(id<0) { a_view->Message(u8"请选择未锁定的水果，Esc取消");return; }
            const auto& fruits=model().board().fruits();
            auto selected=std::find_if(fruits.begin(),fruits.end(),[id](const Fruit& fruit) { return fruit.id==id; });
            if(selected==fruits.end()) return;
            if(*a_target==PropType::Ufo && selected->cellId>=16) {
                a_view->Message(u8"飞碟只能点击最内圈颜色");return;
            }
            std::vector<int> request=*a_target==PropType::Ufo?std::vector<int>{static_cast<int>(selected->color),id}:std::vector<int>{id};
            if(model().PropTargets(*a_target,request).empty()) {
                a_view->Message(u8"该颜色在内圈没有可用目标");return;
            }
            auto type=*a_target;
            //同一逻辑线程上先结束选取暂停，再重新校验并提交；取消或无效点击均不扣次数
            CancelTarget();a_session->OnPropClicked(type,request);
            EmitAudio(AudioCue::Prop);
            return;
        }
        if(model().paused()) {
            if(a_view->HitPause(point)) a_session->Resume();
            else if(a_view->HitPauseRestart(point)) Restart();
            else if(a_view->HitPauseNextRound(point)) StartNextRound();
            else if(a_view->HitPauseExit(point)) a_exitRequested=true;
            return;
        }
        if(a_view->HitExpand(point)) {
            if(a_session->OnExpandSlotClicked()) {a_view->Message(u8"候车位已扩充至6个");EmitAudio(AudioCue::Prop);}
            else a_view->Message(u8"扩位次数已用完");
            return;
        }
        int prop=a_view->HitProp(point);
        if(prop>=0) {
            auto type=static_cast<PropType>(prop);
            if(!model().HasValidPropTarget(type)) { a_view->Message(u8"道具已用完或暂无可用目标");return; }
            a_target=type;a_session->Pause();a_view->BeginTarget(type);return;
        }
        int id=a_view->HitCar(point);
        if(id>=0) {
            auto before=model().cars()[id].state();
            if(before==CarState::Waiting && !model().canResume(id)) {
                a_view->Message(u8"内圈尚未露出同色果，暂不可续跑");a_view->PlayBlockedNudge(id);EmitAudio(AudioCue::Blocked);return;
            }
            if(before==CarState::Parked && !model().parking().CanExit(id)) {a_view->PlayBlockedNudge(id);EmitAudio(AudioCue::Blocked);}
            if(before==CarState::Parked && model().parking().CanExit(id) &&
                std::find(model().slots().begin(),model().slots().end(),std::nullopt)==model().slots().end()) EmitAudio(AudioCue::Blocked);
            a_session->OnCarClicked(id);
            if(before!=model().cars()[id].state()) EmitAudio(AudioCue::Dispatch);
        }
    }
    void GameApp::HandleInput() {
        Hover(a_view->mousePoint());
        if(IsKeyPressed(KEY_M)) ToggleMute();
        if(IsKeyPressed(KEY_H) || IsKeyPressed(KEY_F1) || (a_rules && IsKeyPressed(KEY_ESCAPE))) {
            ToggleRules();SetMouseCursor(mouseCursor(a_view->mousePoint()));return;
        }
        if(a_rules) {
            if(IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) Click(a_view->mousePoint());
            SetMouseCursor(mouseCursor(a_view->mousePoint()));return; //规则卡片拦住P/R/N/S/L，避免背后的局面被快捷键改动
        }
        if(IsKeyPressed(KEY_N)) { StartNextRound();return; }
        if(IsKeyPressed(KEY_R)) { Restart();return; }
        if(IsKeyPressed(KEY_ESCAPE) && a_target) { CancelTarget();return; }
        if((IsKeyPressed(KEY_P) || IsKeyPressed(KEY_ESCAPE)) && !a_target && !model().finalReport()) {
            if(model().paused()) a_session->Resume(); else a_session->Pause();
        }
        if(IsKeyPressed(KEY_S) && !a_target && !model().finalReport()) {
            if(auto snapshot=a_session->ExportSnapshot()) {a_saved=std::move(snapshot);a_view->Message(u8"当前进度已保留，按L恢复");}
        }
        if(IsKeyPressed(KEY_L) && a_saved && !a_target && !model().finalReport()) {
            if(a_session->Restore(*a_saved)) a_view->Message(u8"已恢复保留的进度");
        }
        if(IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) && a_target) { CancelTarget();return; }
        if(IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) Click(a_view->mousePoint());
        SetMouseCursor(mouseCursor(a_view->mousePoint()));
    }
    int GameApp::mouseCursor(CanvasPoint p) const {
        bool interactive=a_view->HitRules(p) || a_view->HitAudio(p);
        if(a_rules) interactive=interactive || a_view->HitRulesClose(p);
        else if(model().finalReport()) interactive=true;
        else if(a_target) {
            interactive=interactive || a_view->HitPauseButton(p);
            int prop=a_view->HitProp(p);
            interactive=interactive || (prop>=0 && (prop==static_cast<int>(*a_target) || model().HasValidPropTarget(static_cast<PropType>(prop))));
            if(*a_target==PropType::CarSwap) {
                int id=a_view->HitCar(p);
                interactive=interactive || (id>=0 && a_view->SwapCandidate(id));
            } else {
                int id=a_view->HitFruit(p);
                auto fruit=std::find_if(model().board().fruits().begin(),model().board().fruits().end(),[&](const Fruit& f) {return f.id==id;});
                if(fruit!=model().board().fruits().end() && (*a_target!=PropType::Ufo || fruit->cellId<16))
                    interactive=interactive || !model().PropTargets(*a_target,*a_target==PropType::Ufo?std::vector<int>{static_cast<int>(fruit->color),id}:std::vector<int>{id}).empty();
            }
        } else if(model().paused()) interactive=interactive || a_view->HitPauseButton(p) || a_view->HitPause(p) || a_view->HitPauseRestart(p) || a_view->HitPauseNextRound(p) || a_view->HitPauseExit(p);
        else {
            interactive=interactive || a_view->HitPauseButton(p);
            int id=a_view->HitCar(p),prop=a_view->HitProp(p);
            interactive=interactive || (id>=0 && (model().cars()[id].state()==CarState::Parked || model().canResume(id))) ||
                (prop>=0 && model().HasValidPropTarget(static_cast<PropType>(prop))) || (model().CanExpandSlot() && a_view->HitExpand(p));
        }
        return interactive?MOUSE_CURSOR_POINTING_HAND:MOUSE_CURSOR_DEFAULT;
    }
    void GameApp::Tick(double dt) {
        dt=std::clamp(dt,0.0,0.05);
        double before=model().time();
        a_session->Step(dt);
        a_view->Advance(model().finalReport()?dt:model().time()-before); //终局只推进纯视觉收尾，暂停仍由视图冻结
    }
    void GameApp::AutoPlay(bool exerciseProps,bool lossScenario) {
        if(model().finalReport()) return;
        bool waiting=std::any_of(model().cars().begin(),model().cars().end(),[](const Car& car) {return car.state()==CarState::Waiting;});
        bool fullWaiting=model().slots().size()==5 && std::all_of(model().slots().begin(),model().slots().end(),[&](auto id) {
            return id && model().cars()[*id].state()==CarState::Waiting && !model().canResume(*id);
        });
        if(model().CanExpandSlot() && !a_view->HasPicks() && !a_view->HasRefills() &&
           ((lossScenario && fullWaiting) || (a_exerciseWaiting && waiting))) {
            auto p=a_level.geometry.CounterPosition(494,562);Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
            if(model().slots().size()!=6) throw std::runtime_error("Expansion did not execute through the real plus button");
            return;
        }
        if(exerciseProps && a_propPhase<7) {
            if(a_view->HasPicks() || a_view->HasRefills()) return;
            if(a_swapPair.empty()) {
                for(int first=0;first<24 && a_swapPair.empty();++first) for(int second=first+1;second<24;++second)
                    if(a_level.carSizes[first]==CarSize::Small && a_level.carSizes[second]==CarSize::Small &&
                       a_level.carColors[first]==a_level.carColors[second] &&
                       a_level.parkingCars[first].direction==a_level.parkingCars[second].direction &&
                       !model().PropTargets(PropType::CarSwap,{first,second}).empty()) {a_swapPair={first,second};break;}
                if(a_swapPair.empty()) throw std::runtime_error("No legal same-color small-car diagnostic swap");
            }
            if(a_propPhase==0) Click({720,1520,true});
            if(a_propPhase==1 || a_propPhase==2) {
                int id=a_swapPair[a_propPhase-1];
                auto p=a_level.geometry.ParkingCenter(static_cast<const ParkingLot&>(model().parking()).positions()[id]);
                Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
                if(a_propPhase==2 && model().propUses(PropType::CarSwap)!=0)
                    throw std::runtime_error("Car swap did not execute through the real two-click input flow");
            }
            if(a_propPhase==3) Click({180,1520,true});
            if(a_propPhase==4) {
                auto targets=model().PropTargets(PropType::Ufo,{static_cast<int>(Color::Green)});
                if(targets.empty()) throw std::runtime_error("UFO diagnostic has no inner green target");
                auto fruit=std::find_if(model().board().fruits().begin(),model().board().fruits().end(),[&](const Fruit& f) {return f.id==targets.front();});
                auto p=a_level.geometry.FruitPosition(fruit->cellId);Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
            }
            if(a_propPhase==5) Click({450,1520,true});
            if(a_propPhase==6) {
                auto fruit=std::find_if(model().board().fruits().begin(),model().board().fruits().end(),[&](const Fruit& f) {
                    return f.color==(lossScenario?Color::Green:Color::Red) && !model().board().IsCellLocked(f.cellId);
                });
                if(fruit==model().board().fruits().end()) throw std::runtime_error("Claw diagnostic has no legal target");
                auto p=a_level.geometry.FruitPosition(fruit->cellId);Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
            }
            ++a_propPhase;return;
        }
        if(a_autoPlan.empty()) {
            if(a_view->HasPicks() || a_view->HasRefills() ||
               std::any_of(model().cars().begin(),model().cars().end(),[](const Car& car) {
                   return car.state()!=CarState::Parked && car.state()!=CarState::Waiting && car.state()!=CarState::Exited;
               })) return;
            bool opening=!lossScenario && model().board().RemainingTargets()==64 &&
                std::all_of(model().cars().begin(),model().cars().end(),[](const Car& car) {return car.state()==CarState::Parked;});
            if(opening) a_autoPlan=a_level.winningPlan;
            else {
                auto solution=ParkingSolver(a_level,&model()).Solve(lossScenario?6:4,lossScenario?250000:60000,lossScenario);
                if(!solution.solved) throw std::runtime_error("No certified diagnostic plan for current seed/state");
                a_autoPlan=std::move(solution.actions);
            }
            a_autoIndex=0;
        }
        if(a_autoIndex>=static_cast<int>(a_autoPlan.size())) return;
        auto action=a_autoPlan[a_autoIndex];int id=action.carId;auto state=model().cars()[id].state();
        if(a_actionRunning) {
            if((state==CarState::Exited || state==CarState::Waiting) && !a_view->HasPicks() && !a_view->HasRefills()) {
                ++a_autoIndex;a_actionRunning=false;
            }
            return;
        }
        if(action.type==PlanActionType::Resume) {
            if(!model().canResume(id)) throw std::runtime_error("Certified resume target is not ready");
            if(a_readyCar!=id) { a_readyCar=id;a_readySince=model().time();return; }
            if(model().time()-a_readySince<0.3) return;
            for(int slot=0;slot<static_cast<int>(model().slots().size());++slot) if(model().slots()[slot]==id) {
                auto p=a_level.geometry.WaitingPosition(slot,static_cast<int>(model().slots().size()));Click({static_cast<float>(p.x),static_cast<float>(p.y),true});break;
            }
            a_readyCar=-1;
        } else {
            auto p=a_level.geometry.ParkingCenter(static_cast<const ParkingLot&>(model().parking()).positions()[id]);
            Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
        }
        a_actionRunning=model().cars()[id].state()!=state;
        if(!a_actionRunning) throw std::runtime_error("Certified plan input was rejected: car="+std::to_string(id)+" state="+std::to_string(static_cast<int>(state)));
    }
    void GameApp::PrimeConcurrent() {
        int sent=0;
        for(int id:a_level.winningSequence) if(sent<3 && model().parking().CanExit(id)) {
            auto p=a_level.geometry.ParkingCenter(static_cast<const ParkingLot&>(model().parking()).positions()[id]);
            Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
            if(model().cars()[id].state()==CarState::ExitingParking) ++sent;
        }
        a_autoPlan.clear();a_autoIndex=0;a_actionRunning=false;a_readyCar=-1;
    }
    void GameApp::PrimeWaiting() {
        a_exerciseWaiting=true;
        //正常求解本身就包含异色暂存；不再偷用旧盘固定车号制造等待。
    }
}
