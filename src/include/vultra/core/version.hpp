#pragma once

#include <string>
#include <string_view>

namespace vultra {

std::string_view VersionString();
std::string BuildInfoSummary();

} // namespace vultra
