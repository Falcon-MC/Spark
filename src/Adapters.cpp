#include "Adapters.h"

#include <BuildInfo.h>
#include <Core/Debug/BedrockLog.h>
#include <Falcon/Plugin/PluginManager.h>
#include <World/Actor/Player/ServerPlayer.h>

#include "Internals.h"
#include "Network/Handler/NetworkHandler.h"
#include "Network/ServerNetworkHandler.h"
#include "Resources/ResourcePackManager.h"
#include "Scripting/BehaviorPackManager.h"
#include "World/Actor/Component/ActorOwnerComponent.h"
#include "World/Level/World.h"
#include "World/Level/WorldManager.h"
#include "core/metadata/gamerule_semantics.h"
#include "core/metadata/server_properties.h"
#include "core/util/world_region.h"

#include <entt/entity/registry.hpp>

#include <dlfcn.h>

#include <cmath>
#include <filesystem>
#include <utility>

namespace spark {

namespace {

WorldEntry gatherLevel(const Level &level, const std::string &worldName) {
    std::map<std::pair<int, int>, WorldChunk> chunks;
    // the dimensions of a world share one registry
    const auto actors = level.getActorRegistry().view<const ActorOwnerComponent>();
    for (const auto [entity, owner]: actors.each()) {
        const Actor *actor = owner.mActor;
        if (actor == nullptr || actor->getDimension() != level.getDimensionType())
            continue;
        const Vector3f &position = actor->getPosition();
        const int x = static_cast<int>(std::floor(position.x)) >> 4;
        const int z = static_cast<int>(std::floor(position.z)) >> 4;
        WorldChunk &chunk = chunks.try_emplace({x, z}, WorldChunk{.x = x, .z = z}).first->second;
        ++chunk.total_entities;
        ++chunk.entity_counts[actor->getIdentifier()];
    }

    WorldEntry entry;
    entry.name = worldName + "/" + Dimension::getName(level.getDimensionType());
    entry.regions = groupChunksIntoRegions(chunks);
    for (const WorldRegion &region: entry.regions)
        entry.total_entities += region.total_entities;
    return entry;
}

void gatherGameRules(World &world, std::string_view minecraftVersion, std::map<std::string, GameRuleInfo> &rules) {
    for (const GameRules::Rule &rule: world.getOverworld().getGameRules().getRules()) {
        const std::string name = canonicalGameRuleName(rule.mName);
        const auto [found, added] = rules.try_emplace(name);
        GameRuleInfo &info = found->second;
        if (added) {
            info.name = name;
            if (const auto fallback = resolveGameRuleDefault(name, minecraftVersion))
                info.default_value = normalizeGameRuleSemanticValue(name, *fallback);
        }
        const std::string value = rule.mType == GameRuleData::Type::Bool ? (rule.mBoolValue ? "true" : "false")
                                                                         : std::to_string(rule.mIntValue);
        info.world_values[world.getName()] = normalizeGameRuleSemanticValue(name, value);
    }
}

}  // namespace

void FalconDispatcher::runOnMainThread(std::function<void()> task) {
    auto *stored = new std::function<void()>(std::move(task));
    FalconTask entry = [](void *userData) {
        std::unique_ptr<std::function<void()>> run(static_cast<std::function<void()> *>(userData));
        (*run)();
    };
    // period 0: runs once on the next tick of the plugin scheduler's main-thread pass
    mPlugin.getServer().getPluginManager().getScheduler().schedule(mPlugin.getLoadedPlugin(), entry, stored, 0, 0);
}

FalconMetadataProvider::FalconMetadataProvider(ServerNetworkHandler &server, std::string executableSha256)
        : mServer(server), mExecutableSha256(std::move(executableSha256)), mPingProvider(*this) {}

void FalconMetadataProvider::gatherServerMetadata(ServerMetadata &metadata, std::int64_t) {
    metadata.endstone_version = std::string("Falcon ") + FalconBuildInfo::kVersion + " " + FalconBuildInfo::kBranch
                                + " " + FalconBuildInfo::kConfiguration + " commit " + FalconBuildInfo::kCommitId;
    // spark's own strict allowlist (seeds, world/player names, ports and credentials
    // are excluded upstream); parses the file in the server working directory
    const auto properties = spark::parseServerProperties(std::filesystem::current_path() / "server.properties");
    if (!properties.empty()) {
        metadata.server_configurations["server.properties"] = spark::serverPropertiesToJsonString(properties);
        if (auto it = properties.find("online-mode"); it != properties.end())
            metadata.online_mode = it->second == "true" ? 2 : 1;
    }
    metadata.minecraft_version = FalconBuildInfo::kVersion;
    metadata.bds_executable_sha256 = mExecutableSha256;
    metadata.player_count = playerCount();
    metadata.uptime_ms = serverUptimeSeconds() * 1000;
    for (const auto &plugin: mServer.getPluginManager().getPlugins()) {
        const PluginDescription &description = plugin->mDescription;
        std::string authors;
        for (const std::string &author: description.mAuthors)
            authors += (authors.empty() ? "" : ", ") + author;
        metadata.plugins.push_back({.name = description.mName,
                                    .version = description.mVersion,
                                    .author = std::move(authors),
                                    .description = description.mDescription});
    }
}

void FalconMetadataProvider::gatherWorldMetadata(WorldInfo &world, std::string_view minecraft_version) {
    world.present = true;
    std::map<std::string, GameRuleInfo> rules;
    for (World *loaded: mServer.getWorlds().getWorlds()) {
        for (const Level *level: loaded->getLevels()) {
            WorldEntry entry = gatherLevel(*level, loaded->getName());
            for (const WorldRegion &region: entry.regions) {
                for (const WorldChunk &chunk: region.chunks) {
                    for (const auto &[type, count]: chunk.entity_counts)
                        world.entity_counts[type] += count;
                }
            }
            world.total_entities += entry.total_entities;
            world.worlds.push_back(std::move(entry));
        }
        gatherGameRules(*loaded, minecraft_version, rules);
    }
    for (auto &[name, rule]: rules)
        world.game_rules.push_back(std::move(rule));

    for (const BehaviorPack &pack: mServer.getBehaviorPacks())
        world.data_packs.push_back({.name = pack.mName, .description = pack.mUuid, .source = "behavior pack"});
    for (const ResourcePack &pack: mServer.getResourcePacks().getPacks())
        world.data_packs.push_back({.name = pack.mName + " " + pack.mVersion,
                                    .description = pack.mUuidString,
                                    .source = "resource pack"});
    world.extra_platform_metadata = gatherFalconInternals(mServer);
}

std::vector<NativePluginSource> FalconMetadataProvider::nativePluginSources() {
    std::vector<NativePluginSource> sources;
    for (const auto &plugin: mServer.getPluginManager().getPlugins()) {
        if (!plugin->mLibrary)
            continue;
        // Falcon lets go of an internal plugin's library handle: its callback still tells where it was loaded
        Dl_info module{};
        if (dladdr(reinterpret_cast<const void *>(plugin->mCallbacks.onEnable), &module) == 0)
            continue;
        sources.push_back({.module_base = reinterpret_cast<std::uintptr_t>(module.dli_fbase),
                           .module_path = module.dli_fname,
                           .source_id = plugin->mDescription.mName});
    }
    return sources;
}

WorldGaugeValues FalconMetadataProvider::worldGauges() {
    WorldGaugeValues gauges;
    for (World *world: mServer.getWorlds().getWorlds()) {
        const auto &actors = std::as_const(world->getOverworld()).getActorRegistry();
        gauges.entities += static_cast<int>(actors.view<const ActorOwnerComponent>().size());
        for (const Level *level: world->getLevels()) {
            gauges.chunks += static_cast<int>(level->getLoadedChunkCount());
            gauges.tile_entities += static_cast<int>(level->getBlockActorCount());
        }
    }
    gauges.tile_entities_present = true;
    return gauges;
}

std::int64_t FalconMetadataProvider::serverUptimeSeconds() {
    return mServer.getUptimeSeconds();
}

std::int64_t FalconMetadataProvider::playerCount() {
    return static_cast<std::int64_t>(mServer.getPlayers().size());
}

std::map<std::string, int> FalconMetadataProvider::PingProvider::poll() {
    std::map<std::string, int> pings;
    for (auto &[id, player]: mOwner.mServer.getPlayers()) {
        if (player.isSpawned())
            pings[player.getName()] = mOwner.mServer.getNetworkHandler().getAveragePing(player.getNetworkIdentifier());
    }
    return pings;
}

void FalconNotifier::notify(const std::string &sender_name, const std::string &text) {
    for (auto &[id, player]: mServer.getPlayers()) {
        if (player.isSpawned() && player.getName() == sender_name) {
            player.sendMessage(text);
            return;
        }
    }
    LOG_INFO(LogAreaID::Server, "[spark] %s", text.c_str());
}

}  // namespace spark
