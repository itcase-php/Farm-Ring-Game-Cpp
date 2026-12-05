#include <vector>
#include "AssetStore.hpp"
#include "GameApp.hpp"
#include "GameAudio.hpp"
#include "RuntimePaths.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace {
    void Capture(const std::filesystem::path& path,farm::GameApp& app) {
        app.Draw();app.Draw(); //输入阶段也会请求截图；双缓冲两面都画同一状态，不能读到上一次悬停/规则状态
        if(!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
        Image screen=LoadImageFromScreen();int count=0;
        unsigned char* bytes=ExportImageToMemory(screen,".png",&count);
        std::ofstream stream(path,std::ios::binary);
        if(bytes) stream.write(reinterpret_cast<const char*>(bytes),count);
        UnloadFileData(bytes);UnloadImage(screen);
        if(!stream || count<=0) throw std::runtime_error("Cannot save capture");
    }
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
    int smokeFrames=0;bool autoplay=false,exerciseProps=false,concurrent=false,exerciseWaiting=false,exerciseLoss=false,exerciseUi=false;
    std::filesystem::path capture,captureRoot;
    std::optional<std::uint64_t> seed;
    for(int i=1;i<argc;++i) {
        std::string argument=argv[i];
        if(argument=="--seed" && i+1<argc) {
            std::string value=argv[++i];
            if(value.empty() || value.find_first_not_of("0123456789")!=std::string::npos) {std::cerr<<"Invalid unsigned 64-bit seed\n";return 2;}
            try {seed=std::stoull(value);} catch(const std::exception&) {std::cerr<<"Seed exceeds unsigned 64-bit range\n";return 2;}
        }
        else if(argument=="--smoke" && i+1<argc) smokeFrames=std::max(1,std::atoi(argv[++i]));
        else if(argument=="--capture" && i+1<argc) capture=std::filesystem::u8path(argv[++i]);
        else if(argument=="--capture-dir" && i+1<argc) captureRoot=std::filesystem::u8path(argv[++i]);
        else if(argument=="--autoplay") autoplay=true;
        else if(argument=="--exercise-props") { autoplay=true;exerciseProps=true; }
        else if(argument=="--concurrent") { autoplay=true;concurrent=true; }
        else if(argument=="--exercise-waiting") { autoplay=true;exerciseWaiting=true; }
        else if(argument=="--exercise-loss") { autoplay=true;exerciseProps=true;exerciseLoss=true; }
        else if(argument=="--exercise-ui") { exerciseUi=true;smokeFrames=32; }
        else { std::cerr<<"Usage: farm_preview [--seed u64] [--smoke frames] [--capture file.png] [--autoplay|--exercise-props|--exercise-waiting|--exercise-loss|--exercise-ui|--concurrent] [--capture-dir directory]\n";return 2; }
    }
    //自动验收不因窗口被切到后台而等待前台消息；正常游玩仍保持原来的窗口行为
    SetConfigFlags(FLAG_WINDOW_RESIZABLE|FLAG_MSAA_4X_HINT|(autoplay || exerciseUi?FLAG_WINDOW_ALWAYS_RUN:0));
    InitWindow(720,1280,"Farm Demo - Ring Mode");
    if(!IsWindowReady()) return 1;
    SetExitKey(KEY_NULL); //Esc先取消道具选择或暂停，避免一次误按直接关闭游戏
    int monitor=GetCurrentMonitor();
    auto origin=GetMonitorPosition(monitor);
    auto area=farm::WindowWorkArea(GetWindowHandle(),{static_cast<int>(origin.x),static_cast<int>(origin.y),GetMonitorWidth(monitor),GetMonitorHeight(monitor)});
    auto placement=farm::WindowPlacement::Fit(area);
    SetWindowMinSize(placement.minimumWidth,placement.minimumHeight);SetWindowSize(placement.width,placement.height);SetWindowPosition(placement.x,placement.y);SetTargetFPS(60);
    std::cout<<"WINDOW_PLACEMENT client="<<placement.width<<'x'<<placement.height<<" work="<<area.width<<'x'<<area.height<<" min="<<placement.minimumWidth<<'x'<<placement.minimumHeight<<'\n';
    int result=0;bool audioDeviceReady=false;
    try {
        auto resourceRoot=farm::ApplicationDirectory()/"assets";
        farm::GameAudio audio; //先于app创建，离开try时在CloseAudioDevice之前完成资源销毁
        if(!autoplay && !exerciseUi && smokeFrames==0) {
            InitAudioDevice();audioDeviceReady=IsAudioDeviceReady();
            if(audioDeviceReady) audio.Load(resourceRoot/"audio");
            std::cout<<"AUDIO_INTERACTIVE device="<<audioDeviceReady<<" ready="<<audio.ready()<<'\n';
        } else std::cout<<"AUDIO_SKIPPED automated_mode=1\n";
        farm::AssetStore assets;
        assets.Load(resourceRoot);
        auto base=farm::LoadRingLevel(resourceRoot/"levels/level_1.json");
        auto requested=seed.value_or(autoplay || smokeFrames?base.seed:farm::GameApp::RandomSeed());
        farm::GameApp app(assets,std::move(base),requested);
        app.SetAudioAvailable(audio.ready());
        app.SetAudioHandler([&audio](farm::AudioCue cue) {audio.Play(cue);});
        std::cout<<"SEED requested="<<requested<<" actual="<<app.level().seed<<" round="<<app.level().roundIndex<<'\n';
        std::cout<<"PARKING_SIGNATURE "<<farm::ParkingSignature(app.level())<<'\n';
        int frames=0,terminalFrames=0;bool picked=false,refilled=false,waiting=false,ready=false,merged=false,swapped=false;
        bool expanded=false,fullRescue=false,landed=false,tower=false,yellow=false;
        while(!WindowShouldClose() && !app.exitRequested()) {
            if(IsKeyPressed(KEY_F11)) ToggleBorderlessWindowed();
            if(!autoplay && !exerciseUi) app.HandleInput();
            if(exerciseUi) {
                if(frames==3) {app.Click({836,66,true});if(!captureRoot.empty()) Capture(captureRoot/"rules.png",app);}
                if(frames==4) {app.Hover({756,382,true});if(!captureRoot.empty()) Capture(captureRoot/"rules_close_hover.png",app);}
                if(frames==6) app.Click({756,382,true});
                if(frames==9 || frames==18) app.Click({frames==9?180.0f:450.0f,1520,true});
                if(frames==10 || frames==19) {
                    auto p=app.level().geometry.FruitPosition(frames==10?0:63);
                    app.Hover({static_cast<float>(p.x),static_cast<float>(p.y),true});
                    if(!captureRoot.empty()) Capture(captureRoot/(frames==10?"ufo_preview.png":"claw_preview.png"),app);
                }
                if(frames>=10 && frames<=12) {
                    auto p=app.level().geometry.FruitPosition(frames==10?0:frames==11?8:15);
                    app.Hover({static_cast<float>(p.x),static_cast<float>(p.y),true});
                    if(!captureRoot.empty()) Capture(captureRoot/(frames==10?"ufo_preview_left.png":frames==11?"ufo_preview_center.png":"ufo_preview_right.png"),app);
                }
                if(frames==13 || frames==22) app.Click({frames==13?180.0f:450.0f,1520,true});
                if(frames==25) {
                    int id=0;while(id<24 && app.model().parking().CanExit(id)) ++id;
                    if(id==24) throw std::runtime_error("UI diagnostic requires a real blocked car");
                    auto p=app.level().geometry.ParkingCenter(app.level().parkingCars[id]);app.Click({static_cast<float>(p.x),static_cast<float>(p.y),true});
                }
                if(frames==27 && !captureRoot.empty()) Capture(captureRoot/"blocked_nudge.png",app);
                if(frames==29) {app.Click({62,66,true});if(!captureRoot.empty()) Capture(captureRoot/"pause_menu.png",app);}
                if(frames==30) app.Click({450,770,true});
            }
            if(concurrent && frames==3) app.PrimeConcurrent();
            if(exerciseWaiting && frames==3) app.PrimeWaiting();
            int substeps=autoplay && frames>=3?6:1;
            for(int i=0;i<substeps;++i) {
                if(exerciseLoss && app.model().slots().size()==5 &&
                   std::all_of(app.model().slots().begin(),app.model().slots().end(),[&](auto id) {
                       return id && app.model().cars()[*id].state()==farm::CarState::Waiting && !app.model().canResume(*id);
                   })) {
                    if(app.model().finalReport()) throw std::runtime_error("Five full bays lost before the authorized expansion rescue");
                    if(!fullRescue && !captureRoot.empty()) Capture(captureRoot/"full_five_plus.png",app);
                    fullRescue=true;
                }
                if(autoplay && frames>=3) app.AutoPlay(exerciseProps,exerciseLoss);
                app.Tick(autoplay || exerciseUi?0.025:std::min(0.05,static_cast<double>(GetFrameTime())));
            }
            //规则/手动暂停/终局仍逐渲染帧喂流，不能拿冻结后的模型时间更新音频。
            audio.SetMuted(app.muted());audio.Update(GetFrameTime(),app.audioDucked());
            app.Draw();++frames;
            if(exerciseLoss && !expanded && app.model().slots().size()==6) {
                if(!fullRescue || app.model().slotExpandUses()!=0) throw std::runtime_error("Expansion did not rescue a real five-slot deadlock");
                std::cout<<"SLOT_EXPAND_OK uses=0 rescued_full=5\n";expanded=true;
                if(!captureRoot.empty()) Capture(captureRoot/"expanded.png",app);
            }
            if(!captureRoot.empty()) {
                if(frames==3) Capture(captureRoot/"opening.png",app);
                if(exerciseProps && !swapped && app.model().propUses(farm::PropType::CarSwap)==0) {
                    Capture(captureRoot/"swapped.png",app);swapped=true;
                }
                if(!picked && app.view().HasPicks(.35)) { Capture(captureRoot/"flying.png",app);picked=true; }
                if(!landed && app.view().HasLandingEffects()) { Capture(captureRoot/"landing.png",app);landed=true; }
                for(int id=0;id<static_cast<int>(app.model().cars().size());++id) {
                    if(!tower && app.view().displayedLoad(id)>=3 && app.model().cars()[id].state()!=farm::CarState::Exited) {
                        Capture(captureRoot/"cargo_tower.png",app);tower=true;
                    }
                    if(!yellow && app.model().cars()[id].color()==farm::Color::Yellow && app.view().displayedLoad(id)>0 &&
                       app.model().cars()[id].state()!=farm::CarState::Exited) { Capture(captureRoot/"yellow_cargo.png",app);yellow=true; }
                }
                if(!refilled && app.view().HasRefills()) { Capture(captureRoot/"refill.png",app);refilled=true; }
                if(!waiting) for(const auto& car:app.model().cars()) if(car.state()==farm::CarState::Waiting) {
                    Capture(captureRoot/"waiting.png",app);waiting=true;break;
                }
                if(!ready) for(int id=0;id<static_cast<int>(app.model().cars().size());++id) if(app.model().canResume(id)) {
                    Capture(captureRoot/"waiting_ready.png",app);ready=true;break;
                }
                if(!merged && std::count_if(app.model().cars().begin(),app.model().cars().end(),[](const auto& car) {
                    return car.state()==farm::CarState::Joining; })>=2) {
                    Capture(captureRoot/"merge.png",app);merged=true;
                }
            }
            if(app.model().finalReport()) ++terminalFrames;
            if((smokeFrames && frames>=smokeFrames) || (autoplay && terminalFrames>=20)) {
                if(!capture.empty()) Capture(capture,app);
                if(!captureRoot.empty()) Capture(captureRoot/"final.png",app);
                if(autoplay && (!app.model().finalReport() || app.model().finalReport()->result!=
                    (exerciseLoss?farm::GameResult::Lose:farm::GameResult::Win)))
                    throw std::runtime_error("Autoplay did not reach its expected real terminal state");
                if(exerciseLoss && (!expanded || app.model().slots().size()!=6)) throw std::runtime_error("Loss run did not fill the expanded six bays");
                if(exerciseWaiting && app.model().slots().size()!=6) throw std::runtime_error("Waiting run did not exercise six bays");
                std::cout<<"GAME_OK textures="<<assets.textureCount()<<" fonts=2 frames="<<frames<<" time="<<app.model().time()
                         <<" remaining="<<app.model().board().RemainingTargets()<<" reports="<<app.reports()<<'\n';
                std::cout<<"PICK_ORIGINS count="<<app.view().carPicks()<<" max_inner_cell="<<app.view().maxPickCell()<<'\n';
                if(exerciseUi) {
                    if(app.model().board().RemainingTargets()!=64 || app.model().paused() || app.view().targeting() ||
                       app.model().propUses(farm::PropType::Ufo)!=1 || app.model().propUses(farm::PropType::Claw)!=1 ||
                       std::any_of(app.model().cars().begin(),app.model().cars().end(),[](const farm::Car& car) {return car.state()!=farm::CarState::Parked;}))
                        throw std::runtime_error("UI diagnostic changed gameplay or left selection paused");
                    std::cout<<"UI_DIAGNOSTICS_PASS rules=1 ufo_preview=6 claw_preview=1 nudge=1 inventory_unchanged=1\n";
                }
                if(app.model().finalReport()) {
                    const auto& report=*app.model().finalReport();
                    std::cout<<"RESULT win="<<(report.result==farm::GameResult::Win)<<" loaded="<<report.loaded
                             <<" props="<<report.removedByProps<<" slots="<<report.occupiedSlots<<'\n';
                }
                if(exerciseProps) {
                    const auto positions=app.model().parking().Save().positions;
                    if(app.swapPair().size()!=2) throw std::runtime_error("Diagnostic did not select a legal swap pair");
                    int first=app.swapPair()[0],second=app.swapPair()[1];
                    if(app.model().propUses(farm::PropType::CarSwap)!=0 ||
                       positions[first].x!=app.level().parkingCars[second].x || positions[first].y!=app.level().parkingCars[second].y ||
                       positions[second].x!=app.level().parkingCars[first].x || positions[second].y!=app.level().parkingCars[first].y)
                        throw std::runtime_error("Real car swap did not preserve its swapped positions");
                    std::cout<<"CAR_SWAP_OK uses=0\n";
                }
                if(autoplay) {
                    //胜利点结算框外空白，失败点窗口留白，均走真实点击入口验证重开
                    auto previousSeed=app.level().seed,previousLayout=farm::ParkingSignature(app.level());int previousRound=app.level().roundIndex;
                    app.Click({20,20,!exerciseLoss});
                    if(app.model().finalReport() || app.model().board().RemainingTargets()!=64 || app.reports()!=0 ||
                       app.model().slots().size()!=5 || app.model().slotExpandUses()!=1 ||
                       app.model().propUses(farm::PropType::Ufo)!=1 || app.model().propUses(farm::PropType::Claw)!=1 ||
                       app.model().propUses(farm::PropType::CarSwap)!=1 ||
                       std::any_of(app.model().slots().begin(),app.model().slots().end(),[](auto slot) { return slot.has_value(); }))
                        throw std::runtime_error("Terminal background click did not restart the level");
                    if(exerciseLoss?(app.level().seed!=previousSeed || farm::ParkingSignature(app.level())!=previousLayout || app.level().roundIndex!=previousRound):
                        (app.level().seed==previousSeed || farm::ParkingSignature(app.level())==previousLayout || app.level().roundIndex!=previousRound+1))
                        throw std::runtime_error("Terminal restart violated same-seed retry/new-seed win policy");
                    std::cout<<"TERMINAL_RESTART_OK seed_changed="<<(!exerciseLoss)<<'\n';
                    if(!captureRoot.empty()) Capture(captureRoot/"restarted.png",app);
                }
                break;
            }
        }
    } catch(const std::exception& error) { std::cerr<<"Farm game failed: "<<error.what()<<'\n';result=1; }
    if(audioDeviceReady) CloseAudioDevice();
    CloseWindow();return result;
}
