#pragma once
#include <string>

// Ghost skeleton sharing for the movement cloud. The local <id>.pose.bin is
// wrapped as base64("AMPZ" + raw size + LZ4 block) so it travels as one text
// field next to the route JSON. Imported routes get a new local id, so the
// skeleton is written under that id.
namespace features::movement::recorder::pose_share {
// Empty when the route has no skeleton or it exceeds the cloud limit.
[[nodiscard]] std::string export_pose(const std::string& route_id);
// Validates and stores an encoded skeleton for a local route.
bool import_pose(const std::string& route_id, const std::string& encoded);
}
