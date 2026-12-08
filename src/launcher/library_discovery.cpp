#include "launcher/library_discovery.hpp"

#include "launcher/library.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/platform.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vultra::launcher {
namespace {

namespace fs = std::filesystem;

std::string ToLower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

std::string NormalizeName(std::string_view text) {
    std::string result;
    for (const char c : text) {
        const auto uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc)) {
            result.push_back(static_cast<char>(std::tolower(uc)));
        }
    }
    return result;
}

std::string UnescapeVdf(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            result.push_back(text[++i]);
        } else {
            result.push_back(text[i]);
        }
    }
    return result;
}

std::string ReadText(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    std::string text((std::istreambuf_iterator<char>(input)),
                     std::istreambuf_iterator<char>());
    return text;
}

std::vector<fs::path> ParseLibraryPaths(const fs::path& vdf_path,
                                        std::vector<std::string>* warnings) {
    std::vector<fs::path> paths;
    const std::string text = ReadText(vdf_path);
    if (text.empty()) {
        if (warnings) {
            warnings->push_back("libraryfolders.vdf is missing or empty: " +
                                platform::Utf8FromWide(vdf_path.wstring()));
        }
        return paths;
    }
    const std::regex path_pattern(
        R"re("path"\s+"((?:[^"\\]|\\.)*)")re",
        std::regex::icase);
    for (std::sregex_iterator it(text.begin(), text.end(), path_pattern), end;
         it != end; ++it) {
        const std::string value = UnescapeVdf((*it)[1].str());
        if (!value.empty()) paths.emplace_back(platform::WideFromUtf8(value));
    }
    if (paths.empty() && warnings) {
        warnings->push_back(
            "libraryfolders.vdf contains no usable library paths");
    }
    return paths;
}

std::map<std::string, std::string> ParseAcf(const std::string& text) {
    std::map<std::string, std::string> values;
    const std::regex pair_pattern(
        R"re("([^"]+)"\s+"((?:[^"\\]|\\.)*)")re");
    for (std::sregex_iterator it(text.begin(), text.end(), pair_pattern), end;
         it != end; ++it) {
        values[ToLower((*it)[1].str())] = UnescapeVdf((*it)[2].str());
    }
    return values;
}

bool IsExcludedExecutable(const std::string& normalized) {
    static const char* kExcluded[] = {
        "unins", "uninstall", "crash", "unitycrashhandler", "dxsetup",
        "vc_redist", "vcredist", "setup", "launcher", "activation",
    };
    for (const char* token : kExcluded) {
        if (normalized.find(token) != std::string::npos) return true;
    }
    return false;
}

fs::path FindExecutable(const fs::path& install_dir,
                        const std::string& game_name) {
    std::error_code ec;
    if (!fs::is_directory(install_dir, ec)) return {};
    const std::string normalized_game = NormalizeName(game_name);
    int best_score = -1;
    fs::path best;
    fs::recursive_directory_iterator it(
        install_dir, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        const fs::path path = it->path();
        const auto relative = path.lexically_relative(install_dir);
        const auto depth = static_cast<int>(
            std::distance(relative.begin(), relative.end()) - 1);
        if (depth >= 4) {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        const std::string extension = ToLower(path.extension().string());
        if (extension != ".exe") continue;
        const std::string normalized = NormalizeName(path.stem().string());
        if (normalized.empty() || IsExcludedExecutable(normalized)) continue;

        int score = 100 - depth * 10;
        if (!normalized_game.empty() && !normalized.empty()) {
            if (normalized_game.find(normalized) != std::string::npos ||
                normalized.find(normalized_game) != std::string::npos) {
                score += 25;
            }
        }
        if (normalized.find("shipping") != std::string::npos) score += 3;
        if (normalized.find("win64") != std::string::npos) score += 2;
        if (score > best_score) {
            best_score = score;
            best = path;
        }
    }
    return best;
}

std::vector<fs::path> UniqueRoots(std::vector<fs::path> roots) {
    std::vector<fs::path> unique;
    std::set<std::string> seen;
    for (const auto& root : roots) {
        const std::string key = ToLower(root.lexically_normal().string());
        if (key.empty() || seen.count(key) != 0) continue;
        seen.insert(key);
        unique.push_back(root);
    }
    return unique;
}

} // namespace

LibraryDiscoveryResult DiscoverSteamLibrary(
    const std::filesystem::path& steam_root) {
    LibraryDiscoveryResult result;
    std::error_code ec;
    if (steam_root.empty() || !fs::is_directory(steam_root, ec)) {
        result.warnings.push_back("Steam root is missing");
        return result;
    }
    result.steam_found = true;
    result.steam_root = steam_root;

    std::vector<fs::path> roots;
    roots.push_back(steam_root / "steamapps");
    for (const auto& library : ParseLibraryPaths(
             steam_root / "steamapps" / "libraryfolders.vdf",
             &result.warnings)) {
        roots.push_back(library / "steamapps");
    }
    result.library_roots = UniqueRoots(std::move(roots));

    std::set<std::string> seen_executables;
    for (const auto& library : result.library_roots) {
        if (!fs::is_directory(library, ec)) {
            result.warnings.push_back(
                "library folder is missing: " +
                platform::Utf8FromWide(library.wstring()));
            continue;
        }
        std::vector<fs::path> manifests;
        for (fs::directory_iterator it(library, ec), end; it != end;
             it.increment(ec)) {
            if (ec) break;
            if (!it->is_regular_file(ec)) continue;
            const std::string name = ToLower(it->path().filename().string());
            if (name.rfind("appmanifest_", 0) == 0 &&
                it->path().extension() == ".acf") {
                manifests.push_back(it->path());
            }
        }
        std::sort(manifests.begin(), manifests.end());
        for (const auto& manifest : manifests) {
            const auto values = ParseAcf(ReadText(manifest));
            const auto app_id = values.find("appid");
            const auto name = values.find("name");
            const auto install = values.find("installdir");
            if (app_id == values.end() || name == values.end() ||
                install == values.end()) {
                result.warnings.push_back(
                    "manifest is missing appid/name/installdir: " +
                    platform::Utf8FromWide(manifest.wstring()));
                continue;
            }
            const auto flags = values.find("stateflags");
            if (flags != values.end()) {
                try {
                    const unsigned long state = std::stoul(flags->second);
                    if ((state & 4u) == 0) continue;
                } catch (...) {
                    result.warnings.push_back(
                        "manifest has an invalid StateFlags value: " +
                        platform::Utf8FromWide(manifest.wstring()));
                }
            }
            const fs::path install_dir =
                library / "common" / platform::WideFromUtf8(install->second);
            if (!fs::is_directory(install_dir, ec)) {
                result.warnings.push_back(
                    "install directory is missing for app " + app_id->second +
                    ": " + platform::Utf8FromWide(install_dir.wstring()));
                continue;
            }
            const fs::path executable =
                FindExecutable(install_dir, name->second);
            if (executable.empty()) {
                result.warnings.push_back(
                    "no launchable executable found for app " + app_id->second +
                    ": " + name->second);
                continue;
            }
            const std::string key =
                ToLower(executable.lexically_normal().string());
            if (!seen_executables.insert(key).second) continue;
            DiscoveredGame game;
            game.app_id = app_id->second;
            game.name = name->second;
            game.install_dir = install_dir;
            game.executable = executable;
            result.games.push_back(std::move(game));
        }
    }
    std::sort(result.games.begin(), result.games.end(),
              [](const DiscoveredGame& a, const DiscoveredGame& b) {
                  return ToLower(a.name) < ToLower(b.name);
              });
    return result;
}

LibraryDiscoveryResult DiscoverSteamLibraryFromRegistry() {
    LibraryDiscoveryResult result;
#ifdef _WIN32
    std::array<wchar_t, 1024> buffer{};
    DWORD size = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    LSTATUS status =
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam",
                     L"SteamPath", RRF_RT_REG_SZ, nullptr, buffer.data(), &size);
    if (status != ERROR_SUCCESS) {
        size = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
        status = RegGetValueW(
            HKEY_LOCAL_MACHINE, L"Software\\WOW6432Node\\Valve\\Steam",
            L"InstallPath", RRF_RT_REG_SZ, nullptr, buffer.data(), &size);
    }
    if (status == ERROR_SUCCESS && buffer[0] != L'\0') {
        return DiscoverSteamLibrary(fs::path(buffer.data()));
    }
    if (status != ERROR_SUCCESS) {
        result.warnings.push_back(
            "Steam registry keys were not found under HKCU or HKLM");
    }
#else
    result.warnings.push_back("Steam discovery is implemented for Windows only");
#endif
    return result;
}

ImportSummary ImportDiscoveredGames(config::ConfigStore& store,
                                    const LibraryDiscoveryResult& discovery) {
    ImportSummary summary;
    std::set<std::string> existing;
    for (const auto& profile : store.profiles()) {
        existing.insert(ToLower(profile.executable));
    }
    for (const auto& game : discovery.games) {
        if (game.executable.empty()) {
            ++summary.skipped;
            continue;
        }
        const std::string key =
            ToLower(game.executable.lexically_normal().string());
        if (existing.count(key) != 0) {
            ++summary.skipped;
            continue;
        }
        std::string error;
        const std::string display_source =
            game.source == "steam" ? "Steam" : game.source;
        const std::string notes = "Imported from " + display_source + " app " +
                                  game.app_id +
                                  ". Games launch unmodified.";
        if (AddProfileFromGame(store, game.name, game.executable, notes,
                               &error)) {
            existing.insert(key);
            ++summary.imported;
        } else {
            summary.errors.push_back(game.name + ": " + error);
        }
    }
    log::Write(log::Level::Info, "launcher",
               "Steam import: " + std::to_string(summary.imported) +
                   " imported, " + std::to_string(summary.skipped) +
                   " skipped, " + std::to_string(summary.errors.size()) +
                   " errors");
    return summary;
}

} // namespace vultra::launcher
