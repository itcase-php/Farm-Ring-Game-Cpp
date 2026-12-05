#include <vector>
#include "FarmGame.hpp"
#include "CanvasLayout.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>
int StageATests(const std::string& selection, const std::filesystem::path& levelPath);

namespace {
    int checks = 0;
    //不用assert，Release同样执行全部检查，任何失败都返回非零退出码
    void Check(bool condition, const char* message) {
        ++checks;
        if (!condition) throw std::runtime_error(message);
    }
    bool Near(double left, double right) { return std::abs(left-right) < 0.0001; }

    void CoreTests() {
        using namespace farm;
        Car car(Color::Green, CarSize::Small, {4, 6, 8});
        Check(car.state() == CarState::Parked && car.available() == 4, "car initial state");
        Check(!car.StartDriving(), "parked cannot skip parking exit");
        Check(car.StartExit() && car.state() == CarState::ExitingParking, "upgraded ExitingParking state");
        Check(car.StartDriving(), "parking exit to driving");
        car.load(1);
        Check(car.EnterWaiting() && car.ResumeDriving() && car.loaded() == 1, "resume keeps load");
        car.load(100);
        Check(car.loaded() == 4 && car.available() == 0, "capacity is bounded");
        Check(car.StartLeaving() && car.MarkExited(), "full car can exit");
        auto carSnapshot = car.Save();
        ++carSnapshot.capacity;
        Check(!car.Restore(carSnapshot) && car.state() == CarState::Exited, "invalid restore leaves car unchanged");

        ParkingLot parking(4, 2, {{0, 0, 1, 1, Direction::Right}, {2, 0, 1, 1, Direction::Right}});
        Check(!parking.CanExit(0) && parking.CanExit(1), "front car blocks rear car");
        Check(parking.ReserveExit(1), "front car reserves exit");
        Check(!parking.CanExit(0), "dispatch must not clear body early");
        Check(parking.AdvanceExit(1, 0.5) && !parking.CanExit(0), "tail still blocks before clearance");
        Check(parking.AdvanceExit(1, parking.ExitDistance(1)) && parking.CanExit(0), "tail clearance releases path");
        auto parkingClone = parking.Clone();
        Check(parkingClone->Restore(parking.Save()), "dispatch progress restores");

        RingBoard board(2, 2, {0, 1}, {{1, Color::Green, 0}, {2, Color::Yellow, 2}});
        Check(board.FindReachable(0).size() == 1 && board.FindReachable(1).empty(), "only inner contact fruit reachable");
        Check(board.TakeFruit(1).value_or(-1) == 0, "pick retains original cell");
        const auto batches = board.EndPass({});
        Check(batches.size() == 1 && board.IsPendingRefill(), "ring refill submitted as locked batch");
        Check(board.FindReachable(0).empty(), "refilling target is not collectable");
        board.FinishRefill(batches.front().refillId);
        Check(!board.IsPendingRefill() && board.FindReachable(0).front().id == 2, "callback unlocks refill target");

        //同方位中间层缺果时逐层接力；旁边有果也不能横向借位，其他车的空位仍受保护
        RingBoard radial(3, 3, {0, 1, 2}, {{10, Color::Yellow, 4}, {11, Color::Orange, 6}});
        const auto radialBatches = radial.EndPass({1});
        Check(radialBatches.size() == 1, "same-column deeper fruit can refill across successive waves");
        for (const auto& move : radialBatches.front().moves)
            Check(move.fromCell - move.toCell == 3 && move.fromCell % 3 == move.toCell % 3,
                  "every refill moves one ring inward without changing angular slot");
        radial.FinishRefill(radialBatches.front().refillId);
        Check(radial.FindReachable(0).empty(),"deeper donor first lands in its adjacent inner ring only");
        auto radialNext=radial.RetryRefill({1});
        Check(radialNext.size()==1 && radialNext.front().moves.size()==1 && radialNext.front().moves.front().wave==1,
              "second adjacent hop has its own single-wave batch and unlock callback");
        radial.FinishRefill(radialNext.front().refillId);
        Check(radial.FindReachable(0).size() == 1 && radial.FindReachable(0).front().id == 11,
              "deeper same-column fruit reaches the inner hole");
        Check(radial.FindReachable(1).empty(), "another car's open slot stays protected");
        Check(std::any_of(radial.fruits().begin(), radial.fruits().end(), [](const auto& fruit) {
            return fruit.id == 10 && fruit.cellId == 4;
        }), "neighbor fruit is not borrowed to fill a different column");
        RingBoard emptyColumn(2, 3, {0, 1, 2}, {{12, Color::Yellow, 4}});
        const auto columnBatches = emptyColumn.EndPass({});
        Check(columnBatches.size() == 1, "available same-column fruit still falls");
        emptyColumn.FinishRefill(columnBatches.front().refillId);
        Check(emptyColumn.FindReachable(0).empty() && emptyColumn.FindReachable(1).size() == 1,
              "fully empty column remains empty even when its neighbor has fruit");

        LevelConfig config;
        config.levelId = "skeleton-smoke";
        config.roadLength = 10;
        config.roadPoints = {{1, 0}, {5, 0}};
        LevelModel level({Car(Color::Green, CarSize::Small, {4, 6, 8})},
            std::make_unique<ParkingLot>(2, 1, std::vector<ParkingCar>{{0, 0, 1, 1, Direction::Right}}),
            std::make_unique<RingBoard>(1, 2, std::vector<int>{0, 1}, std::vector<Fruit>{{1, Color::Green, 0}}), config);
        Check(level.HasEnoughCapacity(), "level initial capacity matches targets");
        const auto snapshot = level.ExportSnapshot();
        Check(snapshot.has_value() && snapshot->schemaVersion == 3, "upgraded LevelSnapshot exports");
        Check(level.Restore(*snapshot), "stable level snapshot round trip");
        auto invalid = *snapshot;
        invalid.configRevision += 1;
        Check(!level.Restore(invalid), "wrong configuration rejected");
        Check(level.board().RemainingTargets() == 1 && level.cars().front().state() == CarState::Parked,
            "failed level restore keeps original state");
        Check(level.SendCar(0) == SendResult::Sent, "baseline dispatch entry works");
        Check(level.cars().front().state() == CarState::ExitingParking, "dispatch enters parking exit stage");
    }

    void ViewportTests() {
        using namespace farm;
        auto view = CanvasViewport::Fit(900, 1600);
        Check(Near(view.scale, 1) && Near(view.x, 0) && Near(view.y, 0), "native viewport");
        view = CanvasViewport::Fit(720, 1280);
        Check(Near(view.scale, 0.8) && Near(view.width, 720), "portrait scales uniformly");
        auto point = view.FromScreen(360, 640);
        Check(point.inside && Near(point.x, 450) && Near(point.y, 800), "scaled center maps to design center");
        view = CanvasViewport::Fit(900, 1700);
        Check(Near(view.y, 50) && !view.FromScreen(100, 25).inside, "top letterbox cannot hit scene");
        point = view.FromScreen(200, 250);
        Check(point.inside && Near(point.x, 200) && Near(point.y, 200), "vertical offset inverse mapping");
        view = CanvasViewport::Fit(1200, 1600);
        Check(Near(view.x, 150) && !view.FromScreen(100, 100).inside, "side letterbox cannot hit scene");
        Check(!view.FromScreen(1050, 500).inside, "right boundary is outside");
        view = CanvasViewport::Fit(0, 0);
        Check(std::isfinite(view.scale) && view.scale > 0, "minimized viewport has finite scale");
        for(const WindowArea area:std::vector<WindowArea>{{0,0,1366,728,8,31,8,8},{0,0,1024,680,8,31,8,8},
            {-1920,0,1920,1040,12,46,12,12},{0,0,2560,1540,12,46,12,12}}) {
            auto window=WindowPlacement::Fit(area);
            Check(window.width>=360 && window.height>=640,"office/high-DPI placement respects 360x640 client minimum");
            Check(window.x-area.left>=area.x && window.y-area.top>=area.y && window.x+window.width+area.right<=area.x+area.width &&
                window.y+window.height+area.bottom<=area.y+area.height,"initial client and decorations remain inside the monitor work area");
            Check(std::abs(window.width*1600.0/900-window.height)<2,"initial window keeps portrait aspect with integer rounding");
        }
        std::cout<<"WINDOW_WORKAREA_PASS cases=4 minimum=360x640\n";
        for(const WindowArea area:std::vector<WindowArea>{{0,0,800,500,8,31,8,8},{0,0,240,800,8,31,8,8},{0,0,220,200,8,31,8,8}}) {
            auto w=WindowPlacement::Fit(area);
            Check(w.width>=w.minimumWidth && w.height>=w.minimumHeight && w.minimumWidth<=360 && w.minimumHeight<=640,"extreme work area uses the same minimum as the native window call");
            Check(w.x-area.left>=area.x && w.y-area.top>=area.y && w.x+w.width+area.right<=area.x+area.width && w.y+w.height+area.bottom<=area.y+area.height,"tiny work area still contains client and decorations");
        }
        std::cout<<"EXTREME_WINDOW_PASS cases=3 dynamic_minimum=1\n";
    }

    void AssetTests(const std::filesystem::path& root) {
        std::ifstream stream(root / "manifest.json");
        const auto manifest = nlohmann::json::parse(stream);
        int images = 0, fonts = 0;
        for (const auto& asset : manifest.at("official_assets")) {
            const auto path = root / std::filesystem::u8path(asset.at("runtime").get<std::string>());
            Check(std::filesystem::is_regular_file(path), "official asset exists");
            Check(asset.at("sha256").get<std::string>().size() == 64, "asset provenance hash recorded");
            if (path.extension() == ".png") {
                std::ifstream png(path, std::ios::binary);
                unsigned char signature[8]{};
                png.read(reinterpret_cast<char*>(signature), 8);
                Check(signature[0] == 137 && signature[1] == 'P' && signature[2] == 'N' && signature[3] == 'G', "real PNG data");
                ++images;
            } else if (path.extension() == ".ttf") ++fonts;
        }
        Check(images == 34 && fonts == 4, "complete official resource inventory");
        std::ifstream fruitStream(root/"fruits/provenance.json");auto fruitProvenance=nlohmann::json::parse(fruitStream);
        Check(fruitProvenance.at("script")=="scripts/DrawFruitTextures.py" && fruitProvenance.at("supersampling")==4 &&
            fruitProvenance.at("assets").size()==1,"independent pineapple provenance and 4x supersampling are shipped");
        std::ifstream pineapple(root/"fruits/pineapple.png",std::ios::binary);unsigned char fruitHeader[33]{};pineapple.read(reinterpret_cast<char*>(fruitHeader),33);
        auto bigEndian=[&](int p) {unsigned result=0;for(int i=0;i<4;++i) result=(result<<8)|fruitHeader[p+i];return result;};
        const auto& fruitAsset=fruitProvenance.at("assets").front();
        Check(pineapple.good() && fruitHeader[0]==137 && fruitHeader[1]=='P' && fruitHeader[2]=='N' && fruitHeader[3]=='G' && fruitHeader[25]==6 &&
            bigEndian(16)==fruitAsset.at("size")[0].get<unsigned>() && bigEndian(20)==fruitAsset.at("size")[1].get<unsigned>() &&
            fruitAsset.at("sha256").get<std::string>().size()==64,"pineapple is a distinct real RGBA PNG with recorded dimensions and SHA256");
        std::cout<<"PINEAPPLE_ASSET_PASS rgba=1 official_png=34 separate_texture=1\n";
        std::ifstream levelStream(root / "levels/level_1.json");
        const auto config = nlohmann::json::parse(levelStream);
        Check(config.at("stage") == "stage-a", "formal stage A level");
        const int targetCount = config.at("rings").get<int>() * config.at("slotsPerRing").get<int>();
        Check(targetCount == 64, "portrait level has four rings with 64 slots");
        const auto cars = config.at("cars");
        Check(cars.size() == 24, "portrait parking has 24 cars");
        int totalCapacity = 0;
        for (const auto& car : cars) totalCapacity += config.at("capacities").at(car.at("size").get<std::string>()).get<int>();
        Check(totalCapacity == targetCount, "preview cars and fruit counts are balanced");
        Check(config.at("fruitTextures").size() == 4 && config.at("carTextures").size() == 3, "preview color and size assets configured");
        Check(config.at("fruitTextures")[1]=="fruits/pineapple.png","yellow fruit uses the independent pineapple without replacing official fruit_04");
        for (const char* key : {"artFont", "chineseFont", "roadTexture"})
            Check(std::filesystem::is_regular_file(root / config.at(key).get<std::string>()), "configured shared resource exists");
        Check(std::filesystem::file_size(root / "font/NotoSansCJKsc-Regular.otf") > 1000000, "Chinese font bundled independently of system fonts");
        Check(std::filesystem::file_size(root / "font/OFL-NotoSansCJK.txt") > 1000, "Chinese font license bundled");
        std::ifstream audioStream(root/"audio/provenance.json");const auto audio=nlohmann::json::parse(audioStream);
        Check(audio.at("assets").size()==7,"one BGM and six original synthesized cues are shipped");
        for(const auto& asset:audio.at("assets")) {
            auto name=asset.at("file").get<std::string>();std::ifstream input(root/"audio"/name,std::ios::binary);
            std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(input)),{});
            Check(bytes.size()>44,"audio PCM payload exists");
            auto word=[&](std::size_t p) {return static_cast<unsigned>(bytes[p])+(static_cast<unsigned>(bytes[p+1])<<8);};
            auto number=[&](std::size_t p) {return word(p)+(word(p+2)<<16);};
            Check(std::string(bytes.begin(),bytes.begin()+4)=="RIFF" && std::string(bytes.begin()+8,bytes.begin()+12)=="WAVE" &&
                word(20)==1 && word(22)==2 && number(24)==44100 && word(34)==16 && std::string(bytes.begin()+36,bytes.begin()+40)=="data",
                "WAV is real 44100Hz stereo 16bit PCM and needs no codec library");
            Check(number(40)==bytes.size()-44 && number(40)%4==0,"PCM byte count matches complete stereo frames");
            int peak=0;for(std::size_t i=44;i+1<bytes.size();i+=2) {int value=static_cast<int>(word(i));if(value>=32768)value-=65536;peak=std::max(peak,std::abs(value));}
            Check(peak>0 && peak<9000,"soft audio assets are nonempty and leave substantial clipping headroom");
            if(name=="farm_bgm.wav") {
                double duration=(bytes.size()-44)/(44100.0*4);
                Check(duration>=36 && duration<=48 && peak>=6537 && peak<=8232,"BGM is 36-48 seconds with peak between -14 and -12dBFS");
                Check(word(44)==word(bytes.size()-4) && word(46)==word(bytes.size()-2),"BGM wraps with zero PCM boundary discontinuity in both channels");
            } else Check(word(44)==0 && word(46)==0 && word(bytes.size()-4)==0 && word(bytes.size()-2)==0,"one-shot cues start and finish at zero without a hard step");
        }
        std::cout<<"AUDIO_ASSETS_PASS count=7 pcm=44100/16/stereo bgm_seconds=48 loop_delta_lsb=0\n";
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
    const std::string selection = argc > 1 ? argv[1] : "all";
    try {
        if (selection == "playloop" || selection == "merge" || selection == "props" || selection=="generator") {
            if (argc < 3) throw std::runtime_error("stage A tests require level path");
            int count = StageATests(selection, std::filesystem::u8path(argv[2]));
            std::cout << "PASS " << selection << ": " << count << " checks\n";
            return 0;
        }
        if (selection == "all" || selection == "core") CoreTests();
        if (selection == "all" || selection == "viewport") ViewportTests();
        if (selection == "assets") {
            if (argc < 3) throw std::runtime_error("assets requires resource root");
            AssetTests(std::filesystem::u8path(argv[2]));
        }
        if (checks == 0) throw std::runtime_error("No tests selected");
        std::cout << "PASS " << selection << ": " << checks << " checks\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << selection << " after " << checks << " checks: " << error.what() << '\n';
        return 1;
    }
}
