#include "LevelLoader.hpp"
#include "Config/ParkingGenerator.hpp"
#include <fstream>
#include <nlohmann/json.hpp>

namespace farm {
    namespace {
        Color ReadColor(const std::string& name) {
            if (name == "green") return Color::Green;
            if (name == "yellow") return Color::Yellow;
            if (name == "orange") return Color::Orange;
            if (name == "red") return Color::Red;
            throw std::invalid_argument("unknown level color");
        }
        CarSize ReadSize(const std::string& name) {
            if (name == "Small") return CarSize::Small;
            if (name == "Medium") return CarSize::Medium;
            if (name == "Large") return CarSize::Large;
            throw std::invalid_argument("unknown car size");
        }
    }
    RingLevelDefinition LoadRingLevel(const std::filesystem::path& path) {
        std::ifstream stream(path);
        if (!stream) throw std::runtime_error("Cannot open level: " + path.u8string());
        const auto data = nlohmann::json::parse(stream);
        if (data.at("schemaVersion") != 1 || data.at("stage") != "stage-a" ||
            data.at("rings") != 4 || data.at("slotsPerRing") != 16)
            throw std::invalid_argument("unsupported ring level");
        RingLevelDefinition level;
        auto& geometry = level.geometry;
        const auto& render = data.at("geometry");
        geometry.center = {render.at("center")[0], render.at("center")[1]};
        geometry.roadRenderWidth=render.at("roadWidth").get<double>();
        geometry.radialAspectY=render.at("radialAspectY").get<double>();
        geometry.radii = render.at("radii").get<std::array<double,4>>();
        geometry.sizes = render.at("fruitSizes").get<std::array<double,4>>();
        geometry.endAngles = render.at("endAngles").get<std::array<double,4>>();
        geometry.waitingY = render.at("waitingY");
        const auto& parking = data.at("parking");
        geometry.columns = parking.at("columns"); geometry.rows = parking.at("rows");
        geometry.parkingX = parking.at("x"); geometry.parkingY = parking.at("y");
        geometry.cellSize = parking.at("cellSize");
        if (geometry.columns != 13 || geometry.rows != 10 || geometry.cellSize <= 0 ||
            geometry.center.x != 450 || geometry.center.y != 520 ||
            !std::isfinite(geometry.waitingY) || geometry.waitingY<820 || geometry.waitingY>860)
            throw std::invalid_argument("unsupported geometry");
        geometry.Validate(); //显著放大、双向槽距、径向露出、层厚、裁切与道路安全同时校验
        geometry.BuildRoad();
        auto& config = level.config;
        config.levelId = data.at("levelId"); config.revision = data.at("revision");
        level.seed=data.value("seed",std::uint64_t{38491});level.requestedSeed=level.seed;config.seed=level.seed;
        level.alternateSeed=data.value("alternateSeed",std::uint64_t{48291038});
        config.slotCount = data.at("slotCount"); config.allowWaitingReuse = true;
        config.maxSlotExpansions=data.at("slotExpansions");
        const auto& timing = data.at("timing");
        config.roadSpeed = timing.at("roadSpeed"); config.exitSpeed = timing.at("exitSpeed");
        config.joinDuration = timing.at("joinDuration"); config.mergeHeadway = timing.at("mergeHeadway");
        config.returnDuration = timing.at("returnDuration"); config.leaveDuration = timing.at("leaveDuration");
        config.pickDuration = timing.at("pickDuration"); config.refillDuration = timing.at("refillDuration");
        config.roadLength = geometry.road.length();
        for (int i = 0; i < 16; ++i) config.roadPoints.push_back({geometry.contacts[i], i/2});
        config.propUses = data.at("propUses").get<std::array<int,3>>();
        level.capacities = {data.at("capacities").at("Small"), data.at("capacities").at("Medium"), data.at("capacities").at("Large")};
        for (const auto& car : data.at("cars")) {
            if (car.at("id").get<int>() != static_cast<int>(level.carColors.size()))
                throw std::invalid_argument("car IDs must be contiguous");
            level.carColors.push_back(ReadColor(car.at("color")));
            level.carSizes.push_back(ReadSize(car.at("size")));
            const auto direction = car.at("direction").get<std::string>();
            if (direction != "Right" && direction != "Left" && direction != "Up" && direction != "Down")
                throw std::invalid_argument("level parking direction");
            level.parkingCars.push_back({car.at("x"), car.at("y"), car.at("width"), car.at("height"),
                direction == "Right" ? Direction::Right : direction == "Left" ? Direction::Left :
                direction == "Up" ? Direction::Up : Direction::Down});
        }
        int nextId = 0;
        for (const auto& color : data.at("ringColors")) {
            int ring = nextId/16;
            for (int slot = 0; slot < 16; ++slot)
                level.fruits.push_back({nextId++, ReadColor(color), ring*16+slot});
        }
        level.winningSequence = data.at("winningSequence").get<std::vector<int>>();
        level.Validate();
        if(config.revision>=13 && !CertifyParking(level,config.revision>=14?2:1)) throw std::invalid_argument("baseline seed is not a certified cross parking puzzle");
        return level;
    }
}
