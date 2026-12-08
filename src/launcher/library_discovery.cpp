#include "launcher/library_discovery.hpp"

#include "launcher/library.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/platform.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <winver.h>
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

std::string FileProductName(const fs::path& path) {
#ifdef _WIN32
    DWORD handle = 0;
    const DWORD size =
        GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0) return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    struct Translation {
        WORD language;
        WORD codepage;
    };
    Translation* translations = nullptr;
    UINT bytes = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                        reinterpret_cast<void**>(&translations), &bytes) ||
        bytes < sizeof(Translation)) {
        return {};
    }
    const UINT count = bytes / sizeof(Translation);
    for (UINT i = 0; i < count; ++i) {
        wchar_t key[128] = {};
        swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\ProductName",
                   translations[i].language, translations[i].codepage);
        wchar_t* value = nullptr;
        UINT value_bytes = 0;
        if (VerQueryValueW(data.data(), key,
                           reinterpret_cast<void**>(&value), &value_bytes) &&
            value != nullptr && value_bytes > 0) {
            return platform::Utf8FromWide(value);
        }
    }
#else
    (void)path;
#endif
    return {};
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

bool IsUtilityToken(const std::string& token) {
    static const char* kUtilities[] = {
        "installer",  "setup",       "unins",       "uninstall",
        "uninstaller","crashhandler","unitycrashhandler", "dxsetup",
        "vcredist",   "redist",      "dotnet",      "bspzip",
        "publish",    "activation",  "preview",     "previewer",
        "tutorial",   "compiler",    "captioncompiler", "quickedit",
        "quickeditdisable", "commonredist", "editor", "crashreport",
        "diagnostics","benchmark",   "config",      "launcher",
        "crashpad",   "handler",     "reporter",    "errorreporter",
        "createdump", "busybox",     "removeusbhelper", "webview",
        "helper",     "inject",      "injector",    "util",
        "apputil",    "convert",     "dump",        "hammer",
    };
    for (const char* utility : kUtilities) {
        if (token == utility) return true;
    }
    return false;
}

std::vector<std::string> Tokenize(std::string_view text) {
    std::vector<std::string> tokens;
    std::string current;
    for (const char c : text) {
        const auto uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc)) {
            current.push_back(static_cast<char>(std::tolower(uc)));
        } else if (!current.empty()) {
            tokens.push_back(current);
            current.clear();
        }
    }
    if (!current.empty()) tokens.push_back(current);
    return tokens;
}

fs::path FindExecutable(const fs::path& install_dir,
                        const std::string& game_name) {
    std::error_code ec;
    if (!fs::is_directory(install_dir, ec)) return {};
    const std::string normalized_game = NormalizeName(game_name);
    const auto game_tokens = Tokenize(game_name);
    std::string acronym;
    for (const auto& token : game_tokens) {
        if (token.empty()) continue;
        if (std::isdigit(static_cast<unsigned char>(token[0]))) {
            acronym += token;
        } else {
            acronym.push_back(token[0]);
        }
    }
    int best_score = -1;
    fs::path best;
    std::string best_key;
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
        const std::string stem = path.stem().string();
        const std::string normalized = NormalizeName(stem);
        if (normalized.empty()) continue;

        int score = 50 - depth * 5;
        if (!normalized_game.empty()) {
            if (normalized == normalized_game) {
                score += 100;
            } else if (normalized.find(normalized_game) != std::string::npos ||
                       normalized_game.find(normalized) != std::string::npos) {
                score += 40;
            }
        }
        int token_hits = 0;
        for (const auto& token : game_tokens) {
            if (token.size() >= 3 &&
                normalized.find(token) != std::string::npos) {
                ++token_hits;
            }
        }
        score += std::min(40, token_hits * 10);
        if (acronym.size() >= 2) {
            if (normalized == acronym) {
                score += 90;
            } else if (normalized.rfind(acronym, 0) == 0) {
                score += 20;
            }
        }
        const auto stem_tokens = Tokenize(stem);
        bool utility_match = false;
        for (const auto& token : stem_tokens) {
            if (IsUtilityToken(token)) {
                utility_match = true;
                break;
            }
        }
        if (utility_match) score -= 100;
        static const char* kUtilitySubstrings[] = {
            "install", "unins",  "setup",    "preview", "tutorial",
            "compiler","convert","handler",  "helper",  "reporter",
            "dump",    "tool",   "util",     "diagnostic", "benchmark",
            "crashpad","webview","inject",   "busybox", "hammer",
            "ssbump",  "vrpathreg", "dmx",  "faceposer", "overlay",
            "viewer",  "poser",     "vpk",  "maretf",   "studiomdl",
            "vbsp",    "hlmv",      "mdl2", "fbx2",     "height2",
            "caption", "crashreport", "reportclient", "report",
        };
        for (const char* word : kUtilitySubstrings) {
            if (normalized.find(word) != std::string::npos) {
                utility_match = true;
                score -= 100;
                break;
            }
        }
        const std::string product = FileProductName(path);
        if (!product.empty()) {
            const std::string normalized_product = NormalizeName(product);
            if (!normalized_game.empty() && normalized_product == normalized_game) {
                score += 120;
            } else if (!normalized_game.empty() &&
                       (normalized_product.find(normalized_game) !=
                            std::string::npos ||
                        normalized_game.find(normalized_product) !=
                            std::string::npos)) {
                score += 70;
            }
            int product_hits = 0;
            for (const auto& token : game_tokens) {
                if (token.size() >= 3 &&
                    normalized_product.find(token) != std::string::npos) {
                    ++product_hits;
                }
            }
            score += std::min(30, product_hits * 10);
            for (const auto& token : Tokenize(product)) {
                if (IsUtilityToken(token)) {
                    utility_match = true;
                    score -= 60;
                }
            }
        }
        const auto size = fs::file_size(path, ec);
        if (!utility_match && !ec && size > 0) {
            const int size_points =
                static_cast<int>(std::min<uintmax_t>(size / (4ull * 1024 * 1024),
                                                     6)) *
                5;
            score += size_points;
        }
        if (normalized.size() >= 2 &&
            normalized.compare(normalized.size() - 2, 2, "ui") == 0) {
            score -= 30;
        }
        const std::string normalized_path = ToLower(path.string());
        if (normalized_path.find("\\tools\\") != std::string::npos ||
            normalized_path.find("\\launchutils\\") != std::string::npos ||
            normalized_path.find("_commonredist") != std::string::npos ||
            normalized_path.find("\\redist\\") != std::string::npos ||
            normalized_path.find("\\thirdparty\\") != std::string::npos) {
            utility_match = true;
            score -= 80;
        }
        if (normalized.find("mediaplayer") != std::string::npos ||
            (std::find(stem_tokens.begin(), stem_tokens.end(), "media") !=
                 stem_tokens.end() &&
             std::find(stem_tokens.begin(), stem_tokens.end(), "player") !=
                 stem_tokens.end())) {
            utility_match = true;
            score -= 80;
        }
        if (normalized.size() > 2 &&
            normalized.compare(normalized.size() - 2, 2, "64") == 0) {
            score += 2;
        } else if (normalized.size() > 2 &&
                   normalized.compare(normalized.size() - 2, 2, "32") == 0) {
            score -= 2;
        }
        if (normalized.find("shipping") != std::string::npos) score += 3;
        if (normalized.find("win64") != std::string::npos) score += 2;
        // Utility matches must never be rescued by name, product or size.
        if (utility_match) score = std::min(score, -10);

        const std::string key = ToLower(path.lexically_normal().string());
        if (score > best_score ||
            (score == best_score && !best.empty() && key < best_key)) {
            best_score = score;
            best = path;
            best_key = key;
        }
    }
    // Utilities and installers should not become game profiles.
    if (best_score < 0) return {};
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

std::wstring ExecutableKey(const fs::path& path) {
    std::error_code ec;
    fs::path normalized = fs::weakly_canonical(path, ec);
    if (ec || normalized.empty()) {
        ec.clear();
        normalized = fs::absolute(path, ec);
        if (ec || normalized.empty()) normalized = path.lexically_normal();
    }
    std::wstring key = normalized.wstring();
    for (wchar_t& c : key) {
        c = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
    }
    return key;
}

bool IsSafeRelativeInstallDir(const fs::path& relative) {
    if (relative.empty() || relative.is_absolute() ||
        relative.has_root_name() || relative.has_root_directory()) {
        return false;
    }
    for (const auto& part : relative) {
        if (part == L"." || part == L"..") return false;
    }
    return true;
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

    std::map<std::wstring, std::string> seen_executables;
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
            ++result.manifest_count;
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
            if (flags == values.end()) {
                result.warnings.push_back(
                    "manifest is missing StateFlags: " +
                    platform::Utf8FromWide(manifest.wstring()));
                continue;
            }
            try {
                const unsigned long state = std::stoul(flags->second);
                if ((state & 4u) == 0) continue;
            } catch (...) {
                result.warnings.push_back(
                    "manifest has an invalid StateFlags value: " +
                    platform::Utf8FromWide(manifest.wstring()));
                continue;
            }
            const fs::path relative_install =
                platform::WideFromUtf8(install->second);
            if (!IsSafeRelativeInstallDir(relative_install)) {
                result.warnings.push_back(
                    "unsafe installdir for app " + app_id->second + ": " +
                    install->second);
                continue;
            }
            const fs::path install_dir =
                (library / "common" / relative_install).lexically_normal();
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
            ++result.apps_with_executable;
            const std::wstring key = ExecutableKey(executable);
            const std::string identity = app_id->second + " " + name->second;
            const auto [existing, inserted] =
                seen_executables.emplace(key, identity);
            if (!inserted) {
                ++result.shared_executable_count;
                result.warnings.push_back(
                    "app " + identity +
                    " shares an executable with app " + existing->second);
                continue;
            }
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
    std::set<std::wstring> existing;
    for (const auto& profile : store.profiles()) {
        existing.insert(
            ExecutableKey(platform::WideFromUtf8(profile.executable)));
    }
    for (const auto& game : discovery.games) {
        if (game.executable.empty()) {
            ++summary.skipped;
            continue;
        }
        const std::wstring key = ExecutableKey(game.executable);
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
