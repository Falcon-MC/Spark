#pragma once

#include <map>
#include <string>

class ServerNetworkHandler;

namespace spark {

// Falcon's own state for the viewer's Misc tab: one "Falcon/<card>" key per card, each value a JSON object
std::map<std::string, std::string> gatherFalconInternals(ServerNetworkHandler &server);

}  // namespace spark
