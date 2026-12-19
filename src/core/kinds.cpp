#include "core/kinds.h"

#include <array>
#include <unordered_map>

namespace a2 {
namespace {
using SV = std::string_view;
constexpr SV kDocument[] = {"pdf", "doc", "docx", "docm", "dot", "dotx", "odt", "rtf", "txt", "md", "tex", "xls", "xlsx", "xlsm", "xlsb", "ods", "csv",
                            "ppt", "pptx", "pptm", "odp", "epub", "mobi", "azw3", "djvu", "xps", "pages", "numbers", "key", "log", "one", "vsdx"};
constexpr SV kImage[] = {"jpg", "jpeg", "png", "gif", "bmp", "webp", "svg", "ico", "tif", "tiff", "heic", "heif", "avif", "raw", "cr2", "cr3", "nef",
                         "arw", "dng", "orf", "rw2", "psd", "ai", "eps", "xcf", "jfif", "tga", "dds", "jxl", "cur"};
constexpr SV kVideo[] = {"mp4", "mkv", "avi", "mov", "wmv", "webm", "flv", "m4v", "mpg", "mpeg", "3gp", "vob", "m2ts", "mts", "ogv", "rmvb"};
constexpr SV kAudio[] = {"mp3", "wav", "flac", "aac", "ogg", "m4a", "wma", "opus", "aiff", "aif", "mid", "midi", "amr", "ape", "alac", "m4b"};
constexpr SV kArchive[] = {"zip", "rar", "7z", "tar", "gz", "bz2", "xz", "zst", "tgz", "iso", "cab", "lz", "lzma", "jar", "war", "dmg", "vhd", "vhdx", "wim", "deb", "rpm"};
constexpr SV kCode[] = {"c", "cc", "cpp", "cxx", "h", "hpp", "hxx", "cs", "java", "kt", "kts", "py", "pyw", "js", "mjs", "cjs", "jsx", "ts", "tsx", "go", "rs",
                        "rb", "php", "swift", "m", "mm", "scala", "lua", "pl", "r", "dart", "sql", "sh", "bash", "ps1", "psm1", "bat", "cmd", "html", "htm",
                        "css", "scss", "sass", "less", "vue", "svelte", "xaml", "cmake", "gradle", "asm", "hlsl", "glsl", "vb", "fs", "ex", "exs", "erl", "hs",
                        "clj", "zig", "ipynb", "proto", "qml", "razor", "cshtml"};
constexpr SV kExecutable[] = {"exe", "msi", "msix", "appx", "com", "scr", "dll", "sys", "ocx", "drv", "cpl", "lnk", "apk"};
constexpr SV kFont[] = {"ttf", "otf", "woff", "woff2", "ttc", "fon", "eot"};
constexpr SV kData[] = {"json", "xml", "yaml", "yml", "toml", "ini", "cfg", "conf", "db", "sqlite", "sqlite3", "mdb", "accdb", "parquet", "reg", "env", "bak", "dat", "bin"};

struct Entry { Kind kind; SV name; std::span<const SV> ext; };
constexpr std::array kTable = {
    Entry{Kind::Document, "document", kDocument},       Entry{Kind::Image, "image", kImage},       Entry{Kind::Video, "video", kVideo},
    Entry{Kind::Audio, "audio", kAudio},                Entry{Kind::Archive, "archive", kArchive}, Entry{Kind::Code, "code", kCode},
    Entry{Kind::Executable, "executable", kExecutable}, Entry{Kind::Font, "font", kFont},          Entry{Kind::Data, "data", kData},
};
constexpr std::pair<SV, Kind> kAliases[] = {
    {"doc", Kind::Document}, {"docs", Kind::Document}, {"pic", Kind::Image}, {"pics", Kind::Image}, {"photo", Kind::Image}, {"photos", Kind::Image},
    {"picture", Kind::Image}, {"pictures", Kind::Image}, {"music", Kind::Audio}, {"sound", Kind::Audio}, {"movie", Kind::Video}, {"movies", Kind::Video},
    {"program", Kind::Executable}, {"programs", Kind::Executable}, {"exe", Kind::Executable}, {"app", Kind::Executable},
    {"folder", Kind::Folder}, {"folders", Kind::Folder}, {"directory", Kind::Folder}, {"dir", Kind::Folder},
};
}  // namespace

std::span<const SV> extensionsOf(Kind k) {
    for (const auto& e : kTable) if (e.kind == k) return e.ext;
    return {};
}

Kind kindOfExtension(SV ext) {
    static const auto map = [] {
        std::unordered_map<SV, Kind> m;
        for (const auto& e : kTable) for (SV x : e.ext) m.emplace(x, e.kind);
        return m;
    }();
    const auto it = map.find(ext);
    return it == map.end() ? Kind::Other : it->second;
}

std::optional<Kind> kindFromName(SV n) {
    for (const auto& e : kTable)
        if (e.name == n || (n.size() == e.name.size() + 1 && n.back() == 's' && n.starts_with(e.name))) return e.kind;
    for (const auto& [name, kind] : kAliases) if (name == n) return kind;
    return std::nullopt;
}

SV kindName(Kind k) {
    if (k == Kind::Folder) return "folder";
    for (const auto& e : kTable) if (e.kind == k) return e.name;
    return "other";
}

}  // namespace a2
