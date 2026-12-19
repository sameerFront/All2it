#pragma once
#include <optional>
#include <span>
#include <string_view>

namespace a2 {

enum class Kind { Other, Folder, Document, Image, Video, Audio, Archive, Code, Executable, Font, Data };

std::span<const std::string_view> extensionsOf(Kind k);
Kind kindOfExtension(std::string_view lowerExtension);
std::optional<Kind> kindFromName(std::string_view lowerName);
std::string_view kindName(Kind k);

}  // namespace a2
