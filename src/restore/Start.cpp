#include "canvas/Internal.hpp"

#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <sys/wait.h>
#include <unistd.h>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

// Turns hl.plugin.<name>.restore({ ... }) into settings for the login restore,
// a program of its own (restore/ in the source), and starts it.

static wl_event_source* g_restoreTimer = nullptr;
static std::string      g_restoreProgram;

static std::string settingsJson(lua_State* L, int index, int depth = 0) {
    index = lua_absindex(L, index);
    switch (lua_type(L, index)) {
        case LUA_TBOOLEAN: return lua_toboolean(L, index) ? "true" : "false";
        case LUA_TNUMBER: return std::format("{}", lua_tonumber(L, index));
        case LUA_TSTRING: return jsonString(lua_tostring(L, index));
        case LUA_TTABLE: break;
        default: return "null";
    }
    if (depth > 8)
        return "null";
    const bool  LIST = lua_rawlen(L, index) > 0;
    std::string out;
    if (LIST) {
        for (size_t i = 1; i <= lua_rawlen(L, index); ++i) {
            lua_rawgeti(L, index, i);
            out += (out.empty() ? "" : ", ") + settingsJson(L, -1, depth + 1);
            lua_pop(L, 1);
        }
        return "[" + out + "]";
    }
    lua_pushnil(L);
    while (lua_next(L, index)) {
        if (lua_type(L, -2) == LUA_TSTRING)
            out += (out.empty() ? "" : ", ") + jsonString(lua_tostring(L, -2)) + ": " + settingsJson(L, -1, depth + 1);
        lua_pop(L, 1);
    }
    return "{" + out + "}";
}

static std::string installedProgram() {
    Dl_info info{};
    if (!dladdr(rc<void*>(&installedProgram), &info) || !info.dli_fname)
        return "";
    return (std::filesystem::path{info.dli_fname}.parent_path() / "hyprhome-restore").string();
}

static int startProgram(void*) {
    if (g_restoreTimer)
        wl_event_source_remove(g_restoreTimer);
    g_restoreTimer = nullptr;
    // Forked twice, so it is nobody's child and keeps running by itself.
    if (const pid_t CHILD = fork(); CHILD == 0) {
        if (fork() == 0) {
            setsid();
            sigset_t none;
            sigemptyset(&none);
            sigprocmask(SIG_SETMASK, &none, nullptr);
            execl(g_restoreProgram.c_str(), g_restoreProgram.c_str(), "start", nullptr);
        }
        _exit(0);
    } else if (CHILD > 0)
        waitpid(CHILD, nullptr, 0);
    return 0;
}

int restoreLua(lua_State* L) {
    if (!lua_istable(L, 1))
        return luaL_error(L, "restore: expected a table");
    lua_getfield(L, 1, "enabled");
    const bool ENABLED = lua_isnil(L, -1) || lua_toboolean(L, -1);
    lua_getfield(L, 1, "program");
    g_restoreProgram = lua_isstring(L, -1) ? lua_tostring(L, -1) : installedProgram();
    lua_pop(L, 2);

    // Read again by the program whenever it changes, so a config reload works.
    const auto PATH = std::filesystem::path{g_pCompositor->m_instancePath} / "hyprhome-restore.json";
    std::ofstream(PATH) << settingsJson(L, 1) << "\n";
    if (!ENABLED)
        return 0;
    if (access(g_restoreProgram.c_str(), X_OK) != 0)
        return luaL_error(L, "restore: %s is missing", g_restoreProgram.c_str());
    // It makes sure itself that it runs only once.
    if (!g_restoreTimer)
        g_restoreTimer = wl_event_loop_add_timer(g_pCompositor->m_wlEventLoop, startProgram, nullptr);
    wl_event_source_timer_update(g_restoreTimer, 500);
    return 0;
}

void cancelRestoreStart() {
    if (g_restoreTimer)
        wl_event_source_remove(g_restoreTimer);
    g_restoreTimer = nullptr;
}
