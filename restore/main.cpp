#include "Files.hpp"
#include "Hyprland.hpp"
#include "Restore.hpp"
#include "Session.hpp"

#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static constexpr const char* HELP = R"(Reopens the last Hyprland session's windows after login.

  hyprhome-restore start     restore, then keep saving (the plugin runs this)
  hyprhome-restore save      save now (run just before logging out)
  hyprhome-restore show      print what would be restored
  hyprhome-restore restore   restore into an empty session

State and log: ~/.local/state/hyprhome/)";

static constexpr double SAVE_EVERY = 15;  // seconds
static constexpr double LOGIN      = 120; // Hyprland has been running for longer: too late to restore

static std::string busyFile() {
    return Files::runtime() + "/hyprhome-restore.busy";
}

static bool isRestoring() {
    const int PID = std::atoi(Files::read(busyFile()).c_str());
    return PID > 0 && std::filesystem::exists("/proc/" + std::to_string(PID));
}

static bool isRunning() {
    try {
        Hyprland::request("version");
        return true;
    } catch (const Hyprland::Gone&) { return false; }
}

static void keepSaving(std::unique_ptr<Restore> late) {
    std::optional<std::set<std::string>> last;
    while (true) {
        try {
            if (late && late->watch(now() + SAVE_EVERY))
                last.reset();
            const auto PENDING = late ? late->pending() : std::vector<Entry>{};
            auto       entries = Session::current(&PENDING);
            if (late)
                late->correct(entries);
            // Save only what has been open for two rounds in a row, so windows
            // closing one by one during a shutdown don't replace the session.
            std::set<std::string> open;
            for (const auto& e : entries) {
                if (!e.address.empty())
                    open.insert(e.address);
            }
            if (open == last)
                Session::write(entries);
            last = open;
        } catch (const Hyprland::Gone&) {
            if (!isRunning())
                return;
        } catch (const std::exception& e) { say(std::string{"saving failed: "} + e.what()); }
        if (late && late->active())
            continue;
        late.reset();
        sleep(SAVE_EVERY);
    }
}

// Restores while telling "save" not to store the half-restored desktop.
static std::unique_ptr<Restore> restore() {
    std::unique_ptr<Restore> out;
    Files::write(busyFile(), std::to_string(getpid()));
    std::error_code error;
    std::filesystem::copy_file(Files::session(), Files::state() + "/session.previous.json", std::filesystem::copy_options::overwrite_existing, error);
    try {
        out = std::make_unique<Restore>(Hyprland::listen());
        out->run();
    } catch (const Hyprland::Gone&) {
        std::filesystem::remove(busyFile(), error);
        throw;
    } catch (const std::exception& e) {
        // Never let a bug here stop the saving. The spots close with it.
        say(std::string{"restore failed: "} + e.what());
        out.reset();
    }
    std::filesystem::remove(busyFile(), error);
    return out;
}

static int show() {
    const auto SAVED = Session::load();
    std::cout << "saved " << (SAVED.when.empty() ? "never" : SAVED.when) << "\n";
    for (const auto& e : SAVED.windows)
        std::cout << "  " << e.workspace << "\t" << e.type << "\t" << e.title.substr(0, 60) << "\t"
                  << (e.start.command.empty() ? "(cannot be reopened)" : joinCommand(e.start.command)) << "\n";
    return 0;
}

static int fail(const std::string& message) {
    std::cerr << message << "\n";
    return 1;
}

static int start() {
    const int LOCK = open((Files::runtime() + "/hyprhome-restore.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (LOCK < 0 || flock(LOCK, LOCK_EX | LOCK_NB) != 0)
        return fail("already running");
    struct stat born{};
    const bool  LATE = stat((Files::runtime() + "/hyprland.lock").c_str(), &born) == 0 && now() - double(born.st_mtime) > LOGIN;
    sleep(2); // let the monitors and the bar settle
    std::unique_ptr<Restore> late;
    // A session saved by this very Hyprland is still open: nothing to reopen.
    if (Session::load().instance != instance()) {
        if (LATE)
            say("Hyprland has been running for a while: only saving");
        else
            late = restore();
    }
    keepSaving(std::move(late));
    return 0;
}

int main(int count, char** words) {
    const std::string ACTION = count > 1 ? words[1] : "";
    umask(0077); // window titles are nobody else's business
    std::error_code error;
    std::filesystem::create_directories(Files::state(), error);
    if (ACTION == "show")
        return show();
    if (ACTION != "start" && ACTION != "save" && ACTION != "restore")
        return fail(HELP);
    if (instance().empty())
        return fail("Hyprland is not running here");
    try {
        if (ACTION == "start")
            return start();
        if (ACTION == "save") {
            if (isRestoring())
                return fail("still restoring, kept the previous session");
            Session::write(Session::current());
            return 0;
        }
        if (!Hyprland::windows().empty())
            return fail("windows are already open");
        restore();
        return 0;
    } catch (const std::exception& e) {
        say(e.what());
        return 1;
    }
}
