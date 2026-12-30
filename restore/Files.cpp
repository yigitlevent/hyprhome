#include "Files.hpp"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <poll.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

static std::string env(const char* name, const std::string& otherwise = "") {
    const char* VALUE = std::getenv(name);
    return VALUE && *VALUE ? VALUE : otherwise;
}

std::string Files::home() {
    return env("HOME", "/");
}

std::string Files::state() {
    return env("HYPRHOME_RESTORE_STATE", env("XDG_STATE_HOME", home() + "/.local/state") + "/hyprhome");
}

std::string Files::session() {
    return state() + "/session.json";
}

std::string Files::runtime() {
    return env("XDG_RUNTIME_DIR", "/tmp") + "/hypr/" + instance();
}

std::string Files::read(const std::string& path) {
    std::ifstream     in{path, std::ios::binary};
    std::stringstream out;
    out << in.rdbuf();
    return in ? out.str() : "";
}

void Files::write(const std::string& path, const std::string& text) {
    const auto    TEMPORARY = path + ".tmp";
    std::ofstream out{TEMPORARY, std::ios::binary | std::ios::trunc};
    out << text;
    out.close();
    if (!out)
        return say("can't write " + TEMPORARY);
    std::error_code error;
    std::filesystem::rename(TEMPORARY, path, error);
    if (error)
        say("can't write " + path + ": " + error.message());
}

double now() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string instance() {
    return env("HYPRLAND_INSTANCE_SIGNATURE");
}

void say(const std::string& message) {
    const auto TIME = std::time(nullptr);
    char       stamp[32];
    std::strftime(stamp, sizeof(stamp), "%F %T ", std::localtime(&TIME));
    if (isatty(STDOUT_FILENO))
        std::cout << stamp << message << "\n";
    std::ofstream{Files::state() + "/log", std::ios::app} << stamp << message << "\n";
}

Command splitCommand(const std::string& line) {
    Command     out;
    std::string word;
    bool        started = false;
    char        quote   = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        const char C = line[i];
        if (quote) {
            if (C == quote)
                quote = 0;
            else if (C == '\\' && quote == '"' && i + 1 < line.size() && std::string{"\"\\$`"}.contains(line[i + 1]))
                word += line[++i];
            else
                word += C;
        } else if (C == '\'' || C == '"') {
            quote   = C;
            started = true;
        } else if (C == '\\' && i + 1 < line.size()) {
            word += line[++i];
            started = true;
        } else if (C == ' ' || C == '\t' || C == '\n') {
            if (started)
                out.push_back(word);
            word.clear();
            started = false;
        } else {
            word += C;
            started = true;
        }
    }
    if (started)
        out.push_back(word);
    return out;
}

std::string joinCommand(const Command& command) {
    static const std::string PLAIN = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789@%+=:,./-_";
    std::string              out;
    for (const auto& word : command) {
        if (!out.empty())
            out += ' ';
        if (!word.empty() && word.find_first_not_of(PLAIN) == std::string::npos) {
            out += word;
            continue;
        }
        out += '\'';
        for (const char C : word)
            out += C == '\'' ? std::string{"'\"'\"'"} : std::string{C};
        out += '\'';
    }
    return out;
}

std::string runAndRead(const Command& command, const std::string& folder, int seconds) {
    int ends[2];
    if (command.empty() || pipe2(ends, O_CLOEXEC) != 0)
        return "";
    std::vector<char*> words;
    for (const auto& word : command)
        words.push_back(const_cast<char*>(word.c_str()));
    words.push_back(nullptr);
    const pid_t CHILD = fork();
    if (CHILD == 0) {
        const int NOTHING = open("/dev/null", O_RDWR);
        dup2(NOTHING, STDIN_FILENO);
        dup2(ends[1], STDOUT_FILENO);
        dup2(NOTHING, STDERR_FILENO);
        if (chdir(folder.c_str()) == 0)
            execvp(words[0], words.data());
        _exit(127);
    }
    close(ends[1]);
    std::string  out;
    const double END      = now() + seconds;
    bool         finished = false;
    while (CHILD > 0 && now() < END) {
        pollfd ready{ends[0], POLLIN, 0};
        if (poll(&ready, 1, std::max(1, int((END - now()) * 1000))) <= 0)
            break;
        char       part[4096];
        const auto SIZE = ::read(ends[0], part, sizeof(part));
        if (SIZE <= 0) {
            finished = true;
            break;
        }
        out.append(part, SIZE);
    }
    close(ends[0]);
    if (CHILD <= 0)
        return "";
    if (!finished)
        kill(CHILD, SIGKILL);
    int status = 0;
    waitpid(CHILD, &status, 0);
    return finished && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? out : "";
}

bool isProgram(const std::string& name) {
    const auto runs = [](const std::string& path) { return access(path.c_str(), X_OK) == 0 && !std::filesystem::is_directory(path); };
    if (name.contains('/'))
        return runs(name);
    std::stringstream folders{env("PATH", "/usr/bin:/bin")};
    std::string       folder;
    while (std::getline(folders, folder, ':')) {
        if (!folder.empty() && runs(folder + "/" + name))
            return true;
    }
    return false;
}
