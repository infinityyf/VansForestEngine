#include "CrowdMotionContractTests.h"
#include "../EngineCore/SceneRuntime/Crowd/VansCrowdWorld.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace
{
using namespace Vans;

bool Require(bool condition, const char* message)
{
    if (!condition) std::cerr << "[CrowdMotion] FAIL " << message << '\n';
    return condition;
}

std::vector<VansCrowdRoute> Routes()
{
    return {
        {{{0, 0, 0}, {10, 0, 0}, {10, 0, 10}, {0, 0, 10}}, 1, 1.f, {1}, 1},
        {{{10, 0, 0}, {20, 0, 0}, {20, 0, 10}, {10, 0, 10}}, 0, 1.f, {0}, 1}};
}

bool Submit(VansCrowdWorld& world, VansCrowdMotionCommand command, VansCrowdMotionCommandResult expected)
{
    std::vector<VansCrowdMotionReceipt> receipts;
    std::string error;
    return Require(world.SubmitMotionCommands({command}, receipts, error), error.c_str()) &&
        Require(receipts.size() == 1 && receipts.front().result == expected, "Unexpected command receipt");
}

bool Read(VansCrowdWorld& world, std::uint32_t id, VansCrowdMotionStatus& status)
{
    std::vector<VansCrowdMotionStatus> statuses;
    std::string error;
    if (!Require(world.ReadMotionStatuses({id}, statuses, error), error.c_str()) ||
        !Require(statuses.size() == 1, "Missing persistent request state")) return false;
    status = statuses.front();
    return true;
}

void Run(VansCrowdWorld& world, int steps)
{
    for (int i = 0; i < steps; ++i) world.Advance(1.0 / 30.0);
}

bool CheckOpenRoutesAndSpawns()
{
    VansCrowdWorld world;
    VansCrowdMovementSettings settings;
    std::string error;
    VansCrowdRoute line;
    line.points = {{0, 0, 0}, {10, 0, 0}};
    line.closed = false;
    line.bidirectional = true;
    const std::vector<VansCrowdSpawn> spawns{{0, 8.f, -1.5707963f}};
    if (!Require(world.Initialize({line}, settings, error, 20, spawns, VansCrowdInitialMotion::Hold), error.c_str())) return false;
    const auto born = world.Motion().front();
    Run(world, 90);
    VansCrowdMotionStatus status;
    if (!Read(world, 1, status) || !Require(status.state == VansCrowdMotionRequestState::Holding &&
        status.motion.position == born.position && status.motion.distance == 0. &&
        status.motion.heading == born.heading, "Explicit initial Hold lost spawn pose")) return false;
    VansCrowdMotionCommand command;
    command.generation = world.PopulationGeneration(); command.sequence = 1; command.id = 1;
    command.speed = 2.f; command.target = {2, 0, 0};
    if (!Submit(world, command, VansCrowdMotionCommandResult::Accepted)) return false;
    Run(world, 150);
    if (!Read(world, 1, status) || !Require(status.state == VansCrowdMotionRequestState::Arrived &&
        glm::length(status.motion.position - command.target) < .001f &&
        std::abs(status.motion.distance - 6.) < .01, "Open reverse move wrapped or chose a long path")) return false;
    command.sequence = 2; command.target = {10, 0, 0};
    if (!Submit(world, command, VansCrowdMotionCommandResult::Accepted)) return false;
    Run(world, 180);
    if (!Read(world, 1, status) || !Require(status.state == VansCrowdMotionRequestState::Arrived &&
        std::abs(status.motion.position.x - 10.f) < .001f, "Open endpoint wrapped to its first point")) return false;
    VansCrowdControlLease lease;
    command.sequence = 3; command.target = {0, 0, 0};
    if (!Submit(world, command, VansCrowdMotionCommandResult::Accepted) ||
        !Require(world.BeginInteraction(1, lease, error), error.c_str()) ||
        !Require(world.EndInteraction(1, lease.token, {5, 0, 0}, 0.f, error), error.c_str())) return false;
    Run(world, 150);
    if (!Read(world, 1, status) || !Require(status.state == VansCrowdMotionRequestState::Arrived &&
        std::abs(status.motion.position.x) < .001f, "Lease rejoin failed to resume reverse travel")) return false;

    const auto generation = world.PopulationGeneration();
    auto invalidEndpoint = line;
    invalidEndpoint.points.back().y = std::numeric_limits<float>::quiet_NaN();
    if (!Require(!world.Initialize({invalidEndpoint}, settings, error, 20, spawns) &&
        world.PopulationGeneration() == generation && world.Count() == 1,
        "Nonfinite open endpoint was accepted or changed the live population")) return false;
    if (!Require(!world.Initialize({line}, settings, error, 20, {{0, 11.f, 0}}) &&
        world.PopulationGeneration() == generation && world.Count() == 1,
        "Invalid spawn partially published a population") ||
        !Require(!world.Initialize({line}, settings, error, 20, {{0, 1.f, 0}, {0, 1.1f, 0}}),
            "Overlapping explicit spawns were accepted")) return false;
    line.count = 1;
    if (!Require(!world.Initialize({line}, settings, error, 20, spawns), "Mixed spawn modes were accepted")) return false;
    line.count = 0; line.bidirectional = false;
    if (!Require(world.Initialize({line}, settings, error, 20, spawns), error.c_str())) return false;
    command.generation = world.PopulationGeneration(); command.sequence = 1; command.target = {2, 0, 0};
    if (!Submit(world, command, VansCrowdMotionCommandResult::Unreachable)) return false;
    Run(world, 300);
    if (!Read(world, 1, status) || !Require(status.state == VansCrowdMotionRequestState::Holding &&
        std::abs(status.motion.position.x - 10.f) < .001f, "Roam did not stop at an unconnected open endpoint")) return false;

    line.bidirectional = true; line.junctionPoints = {1};
    auto branch = line; branch.points = {{10, 0, 0}, {10, 0, 10}}; branch.junctionPoints = {0};
    if (!Require(world.Initialize({line, branch}, settings, error, 20, {{1, 8.f, 0}},
        VansCrowdInitialMotion::Hold), error.c_str())) return false;
    command.generation = world.PopulationGeneration(); command.sequence = 1; command.target = {2, 0, 0};
    if (!Submit(world, command, VansCrowdMotionCommandResult::Accepted)) return false;
    Run(world, 400);
    if (!Read(world, 1, status) || !Require(status.state == VansCrowdMotionRequestState::Arrived &&
        glm::length(status.motion.position - command.target) < .001f &&
        std::abs(status.motion.distance - 16.) < .02, "Reverse multi-route graph path was incorrect")) return false;

    auto loop = Routes().front(); loop.count = 0; loop.junctionPoints.clear(); loop.bidirectional = true;
    if (!Require(world.Initialize({loop}, settings, error, 20, {{0, 0, 0}}, VansCrowdInitialMotion::Hold), error.c_str()) ||
        !Require(!world.Initialize({loop}, settings, error, 20, {{0, 40.f, 0}}),
            "Closed endpoint was silently normalized instead of rejecting the spawn")) return false;
    command.generation = world.PopulationGeneration(); command.sequence = 1; command.target = {0, 0, 2};
    if (!Submit(world, command, VansCrowdMotionCommandResult::Accepted)) return false;
    Run(world, 100);
    return Read(world, 1, status) && Require(status.state == VansCrowdMotionRequestState::Arrived &&
        std::abs(status.motion.distance - 2.) < .01, "Closed reverse wrap did not select the short path");
}
}

bool RunCrowdMotionContractTests()
{
    using namespace Vans;
    if (!CheckOpenRoutesAndSpawns()) return false;
    VansCrowdWorld world;
    std::string error;
    VansCrowdMovementSettings settings;
    if (!Require(world.Initialize(Routes(), settings, error), error.c_str())) return false;
    const auto generation = world.PopulationGeneration();
    VansCrowdMotionCommand move;
    move.generation = generation;
    move.sequence = 1;
    move.id = 1;
    move.target = {20, 0, 5};
    move.speed = 3.f;
    move.heading = -1.f;
    if (!Submit(world, move, VansCrowdMotionCommandResult::Accepted) ||
        !Submit(world, move, VansCrowdMotionCommandResult::StaleSequence)) return false;
    // The route to this goal must go around the first loop to its marked junction.
    // A crossing at the unmarked shared edge is not a graph connection.
    Run(world, 1000);
    VansCrowdMotionStatus status;
    if (!Read(world, 1, status) ||
        !Require(status.state == VansCrowdMotionRequestState::Arrived, "Directed multi-route move did not arrive") ||
        !Require(glm::length(status.motion.position - move.target) < 0.001f, "Endpoint did not retain its exact anchor") ||
        !Require(status.motion.distance > 42.0 && status.motion.distance < 47.0,
            "Directed route skipped the marked-junction path") ||
        !Require(std::abs(status.motion.heading - move.heading) < 0.001f, "Terminal facing was not reached")) return false;
    const auto arrived = status.motion.position;
    Run(world, 90);
    if (!Read(world, 1, status) ||
        !Require(status.state == VansCrowdMotionRequestState::Arrived && status.motion.position == arrived,
            "Terminal state was consumed or the resident resumed random roaming")) return false;

    auto invalid = move;
    invalid.sequence = 2;
    invalid.target = {2000, 0, 2000};
    if (!Submit(world, invalid, VansCrowdMotionCommandResult::Unreachable)) return false;
    auto hold = move;
    hold.sequence = 2;
    hold.kind = VansCrowdMotionCommandKind::Hold;
    hold.heading = 0.5f;
    if (!Submit(world, hold, VansCrowdMotionCommandResult::Accepted)) return false;
    Run(world, 30);
    if (!Read(world, 1, status) ||
        !Require(status.state == VansCrowdMotionRequestState::Holding && status.motion.speed == 0.f &&
            status.motion.position == arrived && std::abs(status.motion.heading - 0.5f) < 0.001f,
            "Holding did not preserve body position and apply facing")) return false;

    auto moving = move;
    moving.sequence = 3;
    moving.target = {0, 0, 5};
    if (!Submit(world, moving, VansCrowdMotionCommandResult::Accepted)) return false;
    Run(world, 15);
    VansCrowdControlLease lease;
    if (!Require(world.BeginInteraction(1, lease, error), error.c_str())) return false;
    auto rejected = moving;
    rejected.sequence = 4;
    if (!Submit(world, rejected, VansCrowdMotionCommandResult::IndependentlyControlled) ||
        !Read(world, 1, status) || !Require(status.independentlyControlled, "Lease did not suspend native control")) return false;
    // Returning on another connected route must use the real final pose, then rebuild only once.
    if (!Require(world.EndInteraction(1, lease.token, {0, 0, 0}, 0.f, error), error.c_str())) return false;
    Run(world, 1800);
    if (!Read(world, 1, status) ||
        !Require(status.state == VansCrowdMotionRequestState::Arrived &&
            glm::length(status.motion.position - moving.target) < 0.001f,
            "Lease rejoin lost the outstanding goal or failed on another route")) return false;

    auto cancel = moving;
    cancel.sequence = 4;
    cancel.kind = VansCrowdMotionCommandKind::Cancel;
    if (!Submit(world, cancel, VansCrowdMotionCommandResult::Accepted)) return false;
    const auto frozen = world.Motion().front();
    for (int i = 0; i < 30; ++i) world.Advance(1.0 / 30.0, {{1000, 0, 1000}, 2.f});
    if (!Read(world, 1, status) ||
        !Require(!status.active && status.state == VansCrowdMotionRequestState::Cancelled &&
            status.motion.position == frozen.position && status.motion.activeSeconds == frozen.activeSeconds,
            "Cold resident motion or request state changed")) return false;

    std::vector<VansCrowdMotionCommand> tooMany(MaximumCrowdMotionBatch + 1, move);
    std::vector<VansCrowdMotionReceipt> receipts;
    if (!Require(!world.SubmitMotionCommands(tooMany, receipts, error) && receipts.empty(),
            "Oversized batch partially applied") ||
        !Require(world.Initialize(Routes(), settings, error), error.c_str()) ||
        !Require(world.PopulationGeneration() != generation, "Population generation was reused") ||
        !Submit(world, move, VansCrowdMotionCommandResult::InvalidPopulation)) return false;

    // A stopped resident remains in the same continuous contact domain.
    auto crowdedRoutes = Routes();
    crowdedRoutes.resize(1);
    crowdedRoutes[0].junctionPoints.clear();
    crowdedRoutes[0].count = 2;
    if (!Require(world.Initialize(crowdedRoutes, settings, error), error.c_str())) return false;
    hold.generation = world.PopulationGeneration();
    hold.id = 1;
    hold.sequence = 1;
    moving = hold;
    moving.id = 2;
    moving.kind = VansCrowdMotionCommandKind::MoveTo;
    moving.target = world.Motion().front().position;
    if (!Submit(world, hold, VansCrowdMotionCommandResult::Accepted) ||
        !Submit(world, moving, VansCrowdMotionCommandResult::Accepted)) return false;
    for (int i = 0; i < 1200; ++i)
    {
        world.Advance(1.0 / 30.0);
        if (!Require(glm::length(world.Motion()[0].position - world.Motion()[1].position) >=
            2.f * settings.radius - 0.001f, "Directed movement passed through a held resident")) return false;
    }
    if (!Read(world, 2, status) ||
        !Require(status.state == VansCrowdMotionRequestState::Blocked, "Blocked movement did not publish a persistent state")) return false;
    std::cout << "[CrowdMotion] PASS directed routes, endpoint/facing, persistent states, leases, capacity, generations and held-body contact\n";
    return true;
}
