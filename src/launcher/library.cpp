#include "launcher/library.hpp"

#include "vultra/core/logging.hpp"
#include "vultra/core/paths.hpp"
#include "vultra/core/platform.hpp"

#include <algorithm>
#include <cwctype>
#include <set>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vultra::launcher {

std::vector<LibraryItemView> BuildLibraryView(const config::ConfigStore& store) {
    std::vector<LibraryItemView> result;
    result.reserve(store.profiles().size());
    for (const auto& profile : store.profiles()) {
        LibraryItemView item;
        item.id = profile.id;
        item.name = profile.name;
        item.executable = profile.executable;
        item.api = profile.api;
        item.strategy = profile.strategy;
        item.multi_gpu = profile.multi_gpu;
        item.enabled = profile.enabled;
        result.push_back(std::move(item));
    }
    return result;
}

namespace {

std::string MakeProfileId(const std::string& name, const config::ConfigStore& store) {
    std::string base;
    base.reserve(name.size());
    for (const char c : name) {
        const auto uc = static_cast<unsigned char>(c);
        if ((uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9')) {
            base.push_back(static_cast<char>(uc));
        } else if ((uc >= 'A' && uc <= 'Z')) {
            base.push_back(static_cast<char>(uc - 'A' + 'a'));
        } else if (!base.empty() && base.back() != '-') {
            base.push_back('-');
        }
    }
    while (!base.empty() && base.back() == '-') base.pop_back();
    if (base.empty()) base = "game";

    std::set<std::string> existing;
    for (const auto& profile : store.profiles()) existing.insert(profile.id);
    if (existing.count(base) == 0) return base;
    for (int suffix = 2; suffix < 1000; ++suffix) {
        const std::string candidate = base + "-" + std::to_string(suffix);
        if (existing.count(candidate) == 0) return candidate;
    }
    return base + "-" + paths::TimestampForFilename();
}

} // namespace

bool AddProfileFromExecutable(config::ConfigStore& store, const std::filesystem::path& executable,
                              std::string* profile_name, std::string* error) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(executable, ec)) {
        if (error) *error = "the selected executable does not exist";
        return false;
    }
    std::string name = platform::Utf8FromWide(executable.stem().wstring());
    if (name.empty()) name = "Game";
    const bool ok = AddProfileFromGame(
        store, name, executable,
        "Added from the launcher; runtime injection is not implemented in this build.",
        error);
    if (ok && profile_name) *profile_name = name;
    return ok;
}

bool AddProfileFromGame(config::ConfigStore& store, const std::string& name,
                        const std::filesystem::path& executable,
                        const std::string& notes, std::string* error) {
    std::error_code ec;
    std::filesystem::path canonical =
        std::filesystem::weakly_canonical(executable, ec);
    if (ec || canonical.empty()) canonical = executable;
    if (!std::filesystem::is_regular_file(canonical, ec)) {
        if (error) *error = "the selected executable does not exist";
        return false;
    }
    config::GameProfile profile;
    profile.name = name.empty() ? "Game" : name;
    profile.executable = platform::Utf8FromWide(canonical.wstring());
    profile.id = MakeProfileId(profile.name, store);
    profile.api = "auto";
    profile.strategy = "auto";
    profile.multi_gpu = store.config().rendering.multi_gpu;
    profile.enabled = true;
    profile.notes = notes;
    if (!store.SaveProfile(profile, error)) return false;
    log::Write(log::Level::Info, "launcher", "added profile " + profile.id);
    return true;
}

bool LaunchProfile(const config::GameProfile& profile, uint32_t* process_id, std::string* error) {
#ifdef _WIN32
    const auto executable = platform::WideFromUtf8(profile.executable);
    if (executable.empty() || !std::filesystem::is_regular_file(executable)) {
        if (error) *error = "the profile executable is missing: " + profile.executable;
        return false;
    }

    std::wstring command_line = platform::QuoteArg(executable);
    for (const auto& argument : profile.launch_arguments) {
        command_line.push_back(L' ');
        command_line += platform::QuoteArg(platform::WideFromUtf8(argument));
    }
    std::wstring working_directory = std::filesystem::path(executable).parent_path().wstring();

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const BOOL created = CreateProcessW(executable.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                        working_directory.c_str(), &startup, &process);
    if (!created) {
        if (error) {
            *error = "CreateProcess failed: " + platform::FormatWindowsError(GetLastError());
        }
        return false;
    }
    const DWORD pid = process.dwProcessId;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    log::Write(log::Level::Info, "launcher", "launched " + profile.executable + " (pid " + std::to_string(pid) + ")");
    if (process_id) *process_id = pid;
    return true;
#else
    (void)profile;
    (void)process_id;
    if (error) *error = "game launching is only implemented on Windows";
    return false;
#endif
}

} // namespace vultra::launcher
