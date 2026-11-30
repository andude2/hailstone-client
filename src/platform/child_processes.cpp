#include "platform/child_processes.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_properties.h>

#include <algorithm>

namespace hailstone::platform {
ChildProcesses::~ChildProcesses() {
    for (const Child& c : children_) SDL_DestroyProcess(c.process); // the SDL object only, not the program
}

bool ChildProcesses::start(const std::vector<std::string>& args, std::string& error, int* id) {
    std::vector<const char*> argv;
    for (const auto& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    // Its standard streams go nowhere, not to this program's: SDL_CreateProcess hands on stdout and stderr, and on
    // Windows a window started without a console (from Explorer, a shortcut) has none to hand on, so the start
    // failed with "DuplicateHandle(): The handle is invalid". Each Hailstone writes its own log file anyway.
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) {
        error = SDL_GetError();
        return false;
    }
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
#if defined(_WIN32)
    // Redirecting the streams alone still lets Windows allocate a console.
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
#endif
    SDL_Process* p = SDL_CreateProcessWithProperties(props);
    if (!p) error = SDL_GetError();
    SDL_DestroyProperties(props);
    if (!p) return false;
    children_.push_back({p, next_id_});
    if (id) *id = next_id_;
    ++next_id_;
    return true;
}

bool ChildProcesses::start_tracked(std::string name, const std::vector<std::string>& args, std::string& error) {
    if (!start(args, error)) return false;
    children_.back().name = std::move(name);
    return true;
}

void ChildProcesses::stop_all(bool force) {
    for (const auto& c : children_) SDL_KillProcess(c.process, force);
}

std::vector<std::pair<int, int>> ChildProcesses::poll() {
    std::vector<std::pair<int, int>> ended;
    std::erase_if(children_, [&](const Child& c) {
        // SDL 3.2 caches the exit code on the first wait. A wait that also
        // requests the code would zero it for a background process.
        if (!SDL_WaitProcess(c.process, false, nullptr)) return false;
        int code = -1;
        SDL_WaitProcess(c.process, false, &code);
        if (!c.name.empty()) exited_.push_back({c.name, code});
        SDL_DestroyProcess(c.process);
        ended.emplace_back(c.id, code);
        return true;
    });
    return ended;
}

std::vector<ChildProcesses::Exited> ChildProcesses::take_exited() {
    auto out = std::move(exited_);
    exited_.clear();
    return out;
}

} // namespace hailstone::platform
