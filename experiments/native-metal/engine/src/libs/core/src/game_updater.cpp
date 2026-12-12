#include "game_updater.h"

#ifdef __APPLE__
#import <Foundation/Foundation.h>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <vector>

extern "C" int _NSGetExecutablePath(char *buffer, uint32_t *size);
extern char **environ;
#endif

namespace storm::game_updater
{

#ifdef __APPLE__
namespace
{

constexpr const char *kDefaultCheckUrl = "https://api.github.com/repos/iddictive/Corsairs-Remaster/commits/main";
constexpr const char *kDefaultAppPath = "/Applications/Corsairs Iddictive Remaster.app";

struct UpdaterState
{
    std::mutex mutex;
    bool started = false;
    bool checking = false;
    std::string result;
};

std::shared_ptr<UpdaterState> SharedState()
{
    static auto *state = new std::shared_ptr<UpdaterState>(std::make_shared<UpdaterState>());
    return *state;
}

bool IsLowerHex40(const std::string &s)
{
    if (s.size() != 40)
        return false;
    for (unsigned char c : s)
    {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

std::string ResolveCheckUrl()
{
    if (const char *override_url = std::getenv("CORSAIRS_UPDATE_CHECK_URL"))
    {
        std::string url(override_url);
        if (url.rfind("https://", 0) == 0 || url.rfind("http://127.0.0.1:", 0) == 0)
            return url;
    }
    return kDefaultCheckUrl;
}

std::string Fetch(const std::string &url, const char *accept, size_t limit)
{
    int pipe_fds[2] = {-1, -1};
    if (pipe(pipe_fds) != 0)
        return {};

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
    posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

    std::string curl_path = "/usr/bin/curl";
    std::string arg_flags = "-fsSL";
    std::string arg_ct_flag = "--connect-timeout";
    std::string arg_ct_val = "5";
    std::string arg_mt_flag = "--max-time";
    std::string arg_mt_val = "10";
    std::string arg_h = "-H";
    std::string arg_accept = std::string("Accept: ") + accept;
    std::string arg_ua = "User-Agent: Corsairs-Iddictive-Remaster";
    std::string arg_url = url;

    char *argv[] = {
        curl_path.data(),
        arg_flags.data(),
        arg_ct_flag.data(),
        arg_ct_val.data(),
        arg_mt_flag.data(),
        arg_mt_val.data(),
        arg_h.data(),
        arg_accept.data(),
        arg_h.data(),
        arg_ua.data(),
        arg_url.data(),
        nullptr,
    };

    pid_t pid = -1;
    const int rc = posix_spawn(&pid, curl_path.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipe_fds[1]);

    if (rc != 0)
    {
        close(pipe_fds[0]);
        return {};
    }

    std::string output;
    std::array<char, 4096> buf{};
    for (;;)
    {
        const ssize_t n = read(pipe_fds[0], buf.data(), buf.size());
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        if (output.size() <= limit)
            output.append(buf.data(), static_cast<std::size_t>(n));
    }
    close(pipe_fds[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return {};
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || output.size() > limit)
        return {};
    return output;
}

std::string FetchRemoteCommitSha(const std::string &url)
{
    auto output = Fetch(url, "application/vnd.github.sha", 256);
    while (!output.empty() && std::isspace(static_cast<unsigned char>(output.back())))
        output.pop_back();
    while (!output.empty() && std::isspace(static_cast<unsigned char>(output.front())))
        output.erase(output.begin());
    for (char &c : output)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    return IsLowerHex40(output) ? output : std::string{};
}

std::string QueryStatus(const std::string &url)
{
    const std::string installed = InstalledGitCommit();
    if (installed.empty())
        return "error";
    const auto remote = FetchRemoteCommitSha(url);
    if (remote.empty())
        return "error";
    if (remote == installed || remote == InstalledGitBase())
        return "up_to_date";

    // Unequal hashes alone do not establish update direction. Pin both
    // revisions, and skip the potentially large file list on page one.
    constexpr std::string_view suffix = "/commits/main";
    if (!url.ends_with(suffix))
        return "error";
    const auto compare = url.substr(0, url.size() - suffix.size()) + "/compare/" + installed +
                         "..." + remote + "?per_page=1&page=2";
    const auto body = Fetch(compare, "application/vnd.github+json", 1024 * 1024);
    if (body.empty())
        return "error";

    @autoreleasepool
    {
        NSData *data = [NSData dataWithBytes:body.data() length:body.size()];
        id result = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
        if (![result isKindOfClass:[NSDictionary class]])
            return "error";
        NSDictionary *comparison = result;
        id status = comparison[@"status"];
        if ([status isEqual:@"ahead"])
            return "available:" + remote.substr(0, 7);
        if ([status isEqual:@"behind"] || [status isEqual:@"identical"])
            return "up_to_date";
        // Divergence or an unrecognised response is not a safe update.
        return "error";
    }
}

std::filesystem::path ExecutablePath()
{
    std::array<char, 4096> raw{};
    auto size = static_cast<uint32_t>(raw.size());
    if (_NSGetExecutablePath(raw.data(), &size) != 0)
        return {};
    std::error_code ec;
    auto canonical = std::filesystem::weakly_canonical(raw.data(), ec);
    return ec ? std::filesystem::path(raw.data()) : canonical;
}

std::filesystem::path ResolveUserDir()
{
    if (const char *override_dir = std::getenv("CORSAIRS_USER_DIR"))
    {
        if (override_dir[0] != '\0')
            return std::filesystem::path(override_dir);
    }
    const char *home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0')
        return {};
    return std::filesystem::path(home) / "Library/Application Support/Iddictive Corsairs";
}

std::filesystem::path FindBundledUpdaterScript(const std::filesystem::path &exe_path)
{
    std::error_code ec;
    if (!exe_path.empty())
    {
        const auto macos_dir = exe_path.parent_path();
        const auto contents_dir = macos_dir.parent_path();
        const auto in_bundle = contents_dir / "Resources/update-corsairs.sh";
        if (std::filesystem::is_regular_file(in_bundle, ec))
            return in_bundle;

        // Dev cache fallback: experiments/native-metal/.cache/CorsairsMetal.app/Contents/MacOS/metal-engine
        const auto bundle_dir = contents_dir.parent_path();
        const auto dev_script = bundle_dir.parent_path().parent_path() / "update-corsairs.sh";
        if (std::filesystem::is_regular_file(dev_script, ec))
            return dev_script;
    }
    const auto installed = std::filesystem::path(kDefaultAppPath) / "Contents/Resources/update-corsairs.sh";
    if (std::filesystem::is_regular_file(installed, ec))
        return installed;
    return {};
}

std::filesystem::path ResolveTargetAppPath(const std::filesystem::path &exe_path)
{
    std::error_code ec;
    if (!exe_path.empty())
    {
        const auto contents_dir = exe_path.parent_path().parent_path();
        const auto bundle_dir = contents_dir.parent_path();
        const auto plist = contents_dir / "Info.plist";
        if (bundle_dir.extension() == ".app" && std::filesystem::is_regular_file(plist, ec))
        {
            std::ifstream stream(plist, std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
            if (content.find("us.iddictive.corsairs") != std::string::npos)
                return bundle_dir;
        }
    }
    return std::filesystem::path(kDefaultAppPath);
}

std::string ShellSingleQuote(const std::string &value)
{
    std::string quoted = "'";
    for (char c : value)
    {
        if (c == '\'')
            quoted += "'\\''";
        else
            quoted.push_back(c);
    }
    quoted.push_back('\'');
    return quoted;
}

bool AtomicWriteExecutable(const std::filesystem::path &dest, const std::string &content)
{
    const auto tmp = dest.parent_path() / (dest.filename().string() + ".tmp." + std::to_string(getpid()));
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out)
        {
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    if (chmod(tmp.c_str(), 0755) != 0)
    {
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, dest, ec);
    if (ec)
    {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

} // namespace

std::string CheckStatus(bool force_refresh)
{
    auto state = SharedState();
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->checking)
            return "checking";
        if (state->started && !force_refresh)
            return state->result;
        state->started = true;
        state->checking = true;
    }

    std::thread([state, url = ResolveCheckUrl()]() {
        auto result = QueryStatus(url);
        std::lock_guard<std::mutex> lock(state->mutex);
        state->result = std::move(result);
        state->checking = false;
    }).detach();
    return "checking";
}

bool LaunchUpdater()
{
    const auto exe_path = ExecutablePath();
    const auto source_script = FindBundledUpdaterScript(exe_path);
    const auto user_dir = ResolveUserDir();
    if (source_script.empty() || user_dir.empty())
        return false;

    std::error_code ec;
    const auto updater_dir = user_dir / "updater";
    std::filesystem::create_directories(updater_dir, ec);
    if (ec)
        return false;

    std::ifstream in(source_script, std::ios::binary);
    if (!in)
        return false;
    const std::string script_bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (script_bytes.empty())
        return false;

    const auto detached_script = updater_dir / "update-corsairs.sh";
    if (!AtomicWriteExecutable(detached_script, script_bytes))
        return false;

    const auto target_app = ResolveTargetAppPath(exe_path);
    const std::string command_wrapper =
        "#!/bin/bash\n"
        "exec /bin/bash " +
        ShellSingleQuote(detached_script.string()) + " --wait-pid " + std::to_string(getpid()) + " --app " +
        ShellSingleQuote(target_app.string()) + "\n";

    const auto command_file = updater_dir / "update-corsairs.command";
    if (!AtomicWriteExecutable(command_file, command_wrapper))
        return false;

    if (const char *dry = std::getenv("CORSAIRS_UPDATER_NO_TERMINAL"); dry != nullptr && std::strcmp(dry, "1") == 0)
        return true;

    std::string open_path = "/usr/bin/open";
    std::string arg_a = "-a";
    std::string arg_term = "Terminal";
    std::string arg_file = command_file.string();
    char *argv[] = {open_path.data(), arg_a.data(), arg_term.data(), arg_file.data(), nullptr};

    pid_t pid = -1;
    if (posix_spawn(&pid, open_path.c_str(), nullptr, nullptr, argv, environ) != 0)
        return false;

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
    {
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

#else

std::string CheckStatus(bool)
{
    return "error";
}

bool LaunchUpdater()
{
    return false;
}

#endif

} // namespace storm::game_updater
