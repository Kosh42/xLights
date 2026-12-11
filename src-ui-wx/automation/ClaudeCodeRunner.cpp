/***************************************************************
 * This source files comes from the xLights project
 * https://www.xlights.org
 * https://github.com/xLightsSequencer/xLights
 * See the github commit history for a record of contributing
 * developers.
 * Copyright claimed based on commit dates recorded in Github
 * License: https://github.com/xLightsSequencer/xLights/blob/master/License.txt
 **************************************************************/

#include "ClaudeCodeRunner.h"

#include <wx/app.h>
#include <wx/config.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/process.h>
#include <wx/stream.h>
#include <wx/utils.h>

#include <log.h>

#include <algorithm>
#include <chrono>

#include "utils/ExternalHooks.h"

class ClaudeCodeProcess : public wxProcess {
public:
    explicit ClaudeCodeProcess(ClaudeCodeRunner* owner) :
        wxProcess(wxPROCESS_REDIRECT), _owner(owner) {}

    void OnTerminate(int pid, int status) override {
        (void)pid;
        if (_owner != nullptr) {
            _owner->ProcessEnded(status);
        }
        delete this;
    }

    // The runner is going away first: the process deletes itself when it ends.
    void Orphan() { _owner = nullptr; }

private:
    ClaudeCodeRunner* _owner;
};

ClaudeCodeRunner::ClaudeCodeRunner() {
    _timer.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Poll(); });
}

ClaudeCodeRunner::~ClaudeCodeRunner() {
    _timer.Stop();
    if (_process != nullptr) {
        _process->Orphan();
        _process = nullptr;
        if (_pid != 0) {
            wxProcess::Kill(_pid, wxSIGKILL, wxKILL_CHILDREN);
        }
    }
}

namespace {
std::vector<wxString> ExecutableNames() {
#ifdef __WXMSW__
    return { "claude.exe", "claude.cmd" };
#else
    return { "claude" };
#endif
}

bool IsWindowsScript(const std::string& path) {
    wxString ext = wxFileName(path).GetExt().Lower();
    return ext == "cmd" || ext == "bat";
}
} // namespace

std::string ClaudeCodeRunner::FindClaudeExecutable() {
    wxString configured;
    wxConfigBase::Get()->Read("ClaudeCodePath", &configured, "");
    if (!configured.IsEmpty() && FileExists(configured.ToStdString())) {
        return configured.ToStdString();
    }

    wxPathList pathList;
    pathList.AddEnvList("PATH");
    for (const auto& name : ExecutableNames()) {
        wxString found = pathList.FindAbsoluteValidPath(name);
        if (!found.IsEmpty()) {
            return found.ToStdString();
        }
    }

    // A GUI app started from the Finder / a desktop launcher doesn't get the
    // shell's PATH, so look where the installers put it too.
    const wxString home = wxGetHomeDir();
    std::vector<wxString> dirs = {
        home + "/.local/bin",
        home + "/.claude/local",
        home + "/.npm-global/bin",
        home + "/bin",
#ifdef __WXMSW__
        home + "\\.local\\bin",
        home + "\\AppData\\Roaming\\npm",
        home + "\\AppData\\Local\\Programs\\claude",
#else
        "/opt/homebrew/bin",
        "/usr/local/bin",
        "/usr/bin",
#endif
    };
    wxString appData;
    if (wxGetEnv("APPDATA", &appData)) {
        dirs.push_back(appData + wxFILE_SEP_PATH + "npm");
    }
    for (const auto& dir : dirs) {
        for (const auto& name : ExecutableNames()) {
            wxFileName fn(dir, name);
            if (fn.FileExists()) {
                return fn.GetFullPath().ToStdString();
            }
        }
    }
    return "";
}

bool ClaudeCodeRunner::Start(const std::vector<std::string>& args, const std::string& stdinText, const std::string& cwd, Callbacks callbacks, std::string& error) {
    if (_process != nullptr) {
        error = "Claude is still working on the last request.";
        return false;
    }
    const std::string exe = FindClaudeExecutable();
    if (exe.empty()) {
        error = "Claude Code isn't installed on this computer (the 'claude' program wasn't found). "
                "Install it from https://claude.com/claude-code, run 'claude' once in a terminal to sign in "
                "with your Claude account, then try again. If it is installed somewhere unusual, set its path "
                "in Tools > Claude Code Settings.";
        return false;
    }

    std::vector<wxString> argv;
    argv.push_back(wxString::FromUTF8(exe));
    for (const auto& a : args) {
        argv.push_back(wxString::FromUTF8(a));
    }
    std::vector<wxWCharBuffer> buffers;
    buffers.reserve(argv.size());
    std::vector<wchar_t*> ptrs;
    for (const auto& a : argv) {
        buffers.push_back(a.wc_str());
        ptrs.push_back(buffers.back().data());
    }
    ptrs.push_back(nullptr);

    // An npm install leaves claude.cmd, which only cmd.exe can run. /s keeps
    // cmd from mangling the quotes: it strips just the outer pair.
    wxString scriptCommand;
    if (IsWindowsScript(exe)) {
        wxString comspec;
        if (!wxGetEnv("ComSpec", &comspec)) comspec = "cmd.exe";
        wxString inner;
        for (wxString a : argv) {
            // A line break would end the command in cmd.exe.
            a.Replace("\r", " ");
            a.Replace("\n", " ");
            if (!inner.IsEmpty()) inner += " ";
            inner += "\"" + a + "\"";
        }
        scriptCommand = "\"" + comspec + "\" /d /s /c \"" + inner + "\"";
    }

    wxExecuteEnv env;
    wxGetEnvMap(&env.env);
    // Use the Claude login, not an API key that happens to be in the environment.
    env.env.erase("ANTHROPIC_API_KEY");
    // xLights started from inside a Claude Code session inherits its markers,
    // which make the child behave as a nested session (refusing file writes).
    std::vector<wxString> nested;
    for (const auto& kv : env.env) {
        if (kv.first == "CLAUDECODE" || kv.first.StartsWith("CLAUDE_CODE_")) {
            nested.push_back(kv.first);
        }
    }
    for (const auto& k : nested) {
        env.env.erase(k);
    }
    // Let `claude` find node or git where the installers put them.
    wxString exeDir = wxFileName(wxString::FromUTF8(exe)).GetPath();
    wxString path = env.env["PATH"];
#ifdef __WXMSW__
    env.env["PATH"] = exeDir + ";" + path;
#else
    env.env["PATH"] = exeDir + ":" + path + ":/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin";
#endif
    if (!cwd.empty() && wxDirExists(wxString::FromUTF8(cwd))) {
        env.cwd = wxString::FromUTF8(cwd);
    }

    _cb = std::move(callbacks);
    _outBuf.clear();
    _errBuf.clear();
    _process = new ClaudeCodeProcess(this);
    if (scriptCommand.IsEmpty()) {
        _pid = wxExecute(ptrs.data(), wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE, _process, &env);
    } else {
        _pid = wxExecute(scriptCommand, wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE, _process, &env);
    }
    if (_pid == 0) {
        // wxExecute deletes the process object itself when it fails to start.
        _process = nullptr;
        error = "Couldn't start Claude Code (" + exe + ").";
        return false;
    }
    spdlog::info("Claude Code started: {} (pid {})", exe, _pid);

    // The child's stdin pipe can take only part of a large input (a pasted
    // picture is megabytes of base64) per write on Windows, so the rest goes
    // in as it drains; stdin is closed only once all of it is in.
    _stdin = stdinText;
    _stdinPos = 0;
    _stdinOpen = true;
    _stdinStalls = 0;
    FeedStdin();
    _timer.Start(20);
    return true;
}

void ClaudeCodeRunner::FeedStdin() {
    if (!_stdinOpen || _process == nullptr) {
        return;
    }
    wxOutputStream* in = _process->GetOutputStream();
    while (in != nullptr && _stdinPos < _stdin.size()) {
        const size_t chunk = std::min<size_t>(64 * 1024, _stdin.size() - _stdinPos);
        in->Write(_stdin.data() + _stdinPos, chunk);
        const size_t n = in->LastWrite();
        if (n == 0) {
            // Full for now: try again on the next tick. A child that never
            // reads (it failed to start properly) is given up on after ~60 s.
            if (++_stdinStalls > 3000) {
                spdlog::warn("Claude Code stopped reading its input ({} of {} bytes sent)", _stdinPos, _stdin.size());
                if (_cb.onStderr) _cb.onStderr("Claude Code stopped reading the request (" + std::to_string(_stdinPos) + " of " + std::to_string(_stdin.size()) + " bytes sent).");
                break;
            }
            return;
        }
        _stdinStalls = 0;
        _stdinPos += n;
    }
    _process->CloseOutput();
    _stdinOpen = false;
    _stdin.clear();
    _stdin.shrink_to_fit();
}

void ClaudeCodeRunner::Stop() {
    if (_process == nullptr || _pid == 0) {
        return;
    }
#ifdef __WXMSW__
    wxProcess::Kill(_pid, wxSIGKILL, wxKILL_CHILDREN);
#else
    // TERM first so Claude Code can save the conversation for the next request.
    wxProcess::Kill(_pid, wxSIGTERM, wxKILL_CHILDREN);
#endif
}

void ClaudeCodeRunner::Poll() {
    FeedStdin();
    Drain(false);
}

void ClaudeCodeRunner::Drain(bool final) {
    if (_process == nullptr) {
        return;
    }
    auto readAll = [](wxInputStream* s, std::string& buf) {
        if (s == nullptr) return;
        char chunk[8192];
        while (s->CanRead()) {
            s->Read(chunk, sizeof(chunk));
            size_t n = s->LastRead();
            if (n == 0) break;
            buf.append(chunk, n);
        }
    };
    readAll(_process->GetInputStream(), _outBuf);
    readAll(_process->GetErrorStream(), _errBuf);

    auto split = [this](std::string& buf, bool isErr, bool flush) {
        size_t start = 0;
        for (;;) {
            size_t nl = buf.find('\n', start);
            if (nl == std::string::npos) break;
            std::string line = buf.substr(start, nl - start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            Line(line, isErr);
            start = nl + 1;
        }
        buf.erase(0, start);
        if (flush && !buf.empty()) {
            Line(buf, isErr);
            buf.clear();
        }
    };
    split(_outBuf, false, final);
    split(_errBuf, true, final);
}

void ClaudeCodeRunner::Line(const std::string& line, bool isErr) {
    if (line.empty()) return;
    if (isErr) {
        spdlog::debug("Claude Code stderr: {}", line);
        if (_cb.onStderr) _cb.onStderr(line);
        return;
    }
    nlohmann::json j = nlohmann::json::parse(line, nullptr, false);
    if (!j.is_discarded() && j.is_object()) {
        if (_cb.onEvent) _cb.onEvent(j);
    } else if (_cb.onText) {
        _cb.onText(line);
    }
}

void ClaudeCodeRunner::ProcessEnded(int status) {
    _timer.Stop();
    Drain(true);
    _stdinOpen = false;
    _stdin.clear();
    _process = nullptr;
    _pid = 0;
    spdlog::info("Claude Code ended with status {}", status);
    // Copy: the callback may start the next request, replacing _cb.
    auto onExit = _cb.onExit;
    if (onExit) onExit(status);
}

std::pair<std::string, bool> ClaudeCodeRunner::RunPrompt(const std::string& prompt, const std::string& systemPrompt, const std::string& model, int timeoutSeconds) {
    ClaudeCodeRunner runner;
    // The caller's system prompt travels on stdin with the prompt: it can hold
    // quotes and line breaks that cmd.exe (an npm claude.cmd) would mangle.
    std::vector<std::string> args = { "-p", "--output-format", "stream-json", "--verbose", "--tools", "", "--strict-mcp-config", "--max-turns", "1",
                                      "--system-prompt", "Follow the instructions at the start of the user message and reply with only what they ask for." };
    std::string input = prompt;
    if (!systemPrompt.empty()) {
        input = "<instructions>\n" + systemPrompt + "\n</instructions>\n\n" + prompt;
    }
    if (!model.empty()) {
        args.push_back("--model");
        args.push_back(model);
    }
    std::string result;
    std::string stderrText;
    bool isError = false;
    bool done = false;
    Callbacks cb;
    cb.onEvent = [&](const nlohmann::json& j) {
        if (j.value("type", "") == "result") {
            result = j.value("result", "");
            isError = j.value("is_error", false);
        }
    };
    cb.onStderr = [&](const std::string& s) { stderrText += s + "\n"; };
    cb.onExit = [&](int code) {
        if (code != 0 && result.empty()) isError = true;
        done = true;
    };
    std::string error;
    if (!runner.Start(args, input, "", cb, error)) {
        return { error, false };
    }
    wxBusyCursor busy;
    const auto start = std::chrono::steady_clock::now();
    while (!done) {
        wxTheApp->Yield(true);
        wxMilliSleep(20);
        if (std::chrono::steady_clock::now() - start > std::chrono::seconds(timeoutSeconds)) {
            runner.Stop();
            return { "Claude Code didn't answer in time.", false };
        }
    }
    if (isError || result.empty()) {
        std::string why = !result.empty() ? result : (!stderrText.empty() ? stderrText : std::string("Claude Code returned no answer."));
        return { why, false };
    }
    return { result, true };
}
