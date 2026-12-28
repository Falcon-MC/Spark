#include "Internals.h"

#include <BuildInfo.h>
#include <Falcon/Plugin/PluginManager.h>

#include "Network/Handler/NetworkHandler.h"
#include "Network/ServerNetworkHandler.h"
#include "Server/PropertiesSettings.h"
#include "Server/WorldGenMetrics.h"
#include "World/Level/Chunk/ChunkWorker.h"
#include "World/Level/World.h"
#include "World/Level/WorldManager.h"

#include <malloc.h>

#include <nlohmann/json.hpp>

namespace spark {

namespace {

using Json = nlohmann::ordered_json;

Json buildCard() {
    return {{"version", FalconBuildInfo::kVersion},
            {"build", FalconBuildInfo::kBuildId},
            {"branch", FalconBuildInfo::kBranch},
            {"commit", FalconBuildInfo::kCommitId},
            {"configuration", FalconBuildInfo::kConfiguration}};
}

Json tickCard(ServerNetworkHandler &server) {
    return {{"current-tick", server.getCurrentTick()},
            {"ticks-per-second", server.getTicksPerSecond()},
            {"average-ms", server.getMillisecondsPerTick()},
            {"peak-ms", server.getPeakMillisecondsPerTick()},
            {"last-ms", server.getLastTickMilliseconds()},
            {"simulation-paused", server.isSimulationPaused()}};
}

Json networkCard(ServerNetworkHandler &server) {
    const NetworkHandler &network = server.getNetworkHandler();
    const PropertiesSettings &properties = server.getProperties();
    return {{"transport", properties.getTransportLayer() == TransportLayer::RakNet ? "raknet" : "nethernet"},
            {"connections", network.getConnectionCount()},
            {"pending-inbound-packets", network.getPendingInboundCount()},
            {"pending-outbound-packets", network.getPendingOutboundCount()},
            {"compression-threshold", properties.getCompressionThreshold()},
            {"encryption", properties.getNetworkEncryption()}};
}

// glibc's heap: what the JVM's memory pools are to a Java server
Json memoryCard() {
    const struct mallinfo2 heap = mallinfo2();
    return {{"heap-in-use-bytes", heap.uordblks},
            {"heap-free-bytes", heap.fordblks},
            {"heap-arena-bytes", heap.arena},
            {"mapped-bytes", heap.hblkhd},
            {"mapped-blocks", heap.hblks},
            {"trimmable-bytes", heap.keepcost}};
}

Json worldGenerationCard() {
    const WorldGenMetrics::Snapshot metrics = WorldGenMetrics::snapshot();
    const auto average = [](double total, uint64_t count) { return count == 0 ? 0.0 : total / (double) count; };
    return {{"chunks-read-from-disk", metrics.mDiskLoads},
            {"average-disk-read-ms", average(metrics.mDiskLoadMs, metrics.mDiskLoads)},
            {"chunks-generated", metrics.mGenerations},
            {"average-generation-ms", average(metrics.mGenerateMs, metrics.mGenerations)},
            {"terrain-cache-lookups", metrics.mCacheLookups},
            {"terrain-cache-hits", metrics.mCacheHits},
            {"cancelled-requests", metrics.mCancelledRequests}};
}

Json levelCard(const Level &level) {
    Json card = {{"loaded-chunks", level.getLoadedChunkCount()},
                 {"ticking-chunks", level.getActiveColumns().size()},
                 {"block-actors", level.getBlockActorCount()},
                 {"scheduled-block-updates", level.getScheduledUpdateCount()},
                 {"scheduled-fluid-updates", level.getScheduledFluidCount()},
                 {"fluid-updates-last-tick", level.getLastFluidProcessedCount()},
                 {"chunks-waiting-unload", level.getUnloadQueueSize()},
                 {"pregeneration-active", level.isPregenActive()}};
    if (level.isPregenActive()) {
        card["pregeneration-requested"] = level.getPregenRequested();
        card["pregeneration-total"] = level.getPregenTotal();
    }
    if (const ChunkWorker *worker = level.getChunkWorker()) {
        card["chunk-workers"] = {{"threads", worker->getThreadCount()},
                                 {"pending-tasks", worker->getPendingTaskCount()},
                                 {"pending-saves", worker->getPendingSaveCount()},
                                 {"outstanding-generations", worker->getOutstandingGenerationCount()},
                                 {"loaded", worker->getLoadedCount()},
                                 {"generated", worker->getGeneratedCount()},
                                 {"populated", worker->getPopulatedCount()},
                                 {"saved", worker->getSavedCount()}};
    }
    return card;
}

Json worldCard(World &world) {
    const Level &overworld = world.getOverworld();
    Json card = {{"day-time", overworld.getDayTime()},
                 {"weather", overworld.isThundering() ? "thunder" : overworld.isRaining() ? "rain" : "clear"},
                 {"view-distance", overworld.getViewDistance()},
                 {"storage-write-failures", overworld.getSaveFailureCount()},
                 {"storage-write-stalled", overworld.isStorageWriteStalled()},
                 {"experiments", overworld.getExperiments()}};
    for (const Level *level: world.getLevels())
        card[Dimension::getName(level->getDimensionType())] = levelCard(*level);
    return card;
}

}  // namespace

std::map<std::string, std::string> gatherFalconInternals(ServerNetworkHandler &server) {
    std::map<std::string, std::string> cards;
    // the viewer parses every value: a name that is not UTF-8 must not make the whole profile unreadable
    const auto add = [&cards](const std::string &name, const Json &card) {
        cards["Falcon/" + name] = card.dump(-1, ' ', false, Json::error_handler_t::replace);
    };
    add("build", buildCard());
    add("tick", tickCard(server));
    // a session recovered while the server starts is exported before the network is up
    if (server.isTransportReady())
        add("network", networkCard(server));
    add("memory", memoryCard());
    add("world generation", worldGenerationCard());
    for (World *world: server.getWorlds().getWorlds())
        add("world " + world->getName(), worldCard(*world));
    return cards;
}

}  // namespace spark
