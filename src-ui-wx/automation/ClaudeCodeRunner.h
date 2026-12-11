#pragma once

/***************************************************************
 * This source files comes from the xLights project
 * https://www.xlights.org
 * https://github.com/xLightsSequencer/xLights
 * See the github commit history for a record of contributing
 * developers.
 * Copyright claimed based on commit dates recorded in Github
 * License: https://github.com/xLightsSequencer/xLights/blob/master/License.txt
 **************************************************************/

// Runs the Claude Code command-line program (`claude`) as a child process.
// Claude Code signs in with the user's own Claude account (a Pro/Max plan or
// an API key they set up in Claude Code itself); xLights never sees or stores
// that login, it only starts the unmodified program. The child gets
// ANTHROPIC_API_KEY removed from its environment so a key left in the
// environment doesn't silently bill the API instead of the plan.

#include <wx/event.h>
#include <wx/timer.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

class ClaudeCodeProcess;

class ClaudeCodeRunner : public wxEvtHandler {
public:
    struct Callbacks {
        std::function<void(const nlohmann::json&)> onEvent;  // one stream-json line
        std::function<void(const std::string&)> onText;      // a stdout line that isn't JSON
        std::function<void(const std::string&)> onStderr;    // one stderr line
        std::function<void(int)> onExit;                     // exit code
    };

    ClaudeCodeRunner();
    ~ClaudeCodeRunner() override;

    // The `claude` program: the "ClaudeCodePath" setting if it names a file,
    // else the PATH, else the usual install folders. "" when not found.
    static std::string FindClaudeExecutable();

    // Starts `claude <args>`, writes `stdinText` to its input and closes it.
    // False with `error` set when it couldn't start.
    bool Start(const std::vector<std::string>& args, const std::string& stdinText, const std::string& cwd, Callbacks callbacks, std::string& error);
    void Stop();
    bool IsRunning() const { return _process != nullptr; }

    // Runs `claude -p` to completion (a modal wait with a busy cursor) and
    // returns its final answer, or the error text and false.
    static std::pair<std::string, bool> RunPrompt(const std::string& prompt, const std::string& systemPrompt, const std::string& model, int timeoutSeconds = 300);

private:
    friend class ClaudeCodeProcess;
    void Poll();
    void FeedStdin();
    void Drain(bool final);
    void ProcessEnded(int status);
    void Line(const std::string& line, bool isErr);

    ClaudeCodeProcess* _process = nullptr;
    long _pid = 0;
    wxTimer _timer;
    Callbacks _cb;
    std::string _outBuf;
    std::string _errBuf;
    std::string _stdin;
    size_t _stdinPos = 0;
    bool _stdinOpen = false;
    int _stdinStalls = 0;
};
