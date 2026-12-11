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

// A bar along the bottom of the main window where the user types directions
// for Claude. Each request runs Claude Code (`claude -p`, signed in with the
// user's own Claude account) pointed at xLights' own MCP server, so Claude
// works through the same automation commands, edit sessions and per-agent
// undo as any other assistant. Follow-ups continue the same conversation.

#include <wx/panel.h>

#include <wx/timer.h>

#include <memory>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

class xLightsFrame;
class ClaudeCodeRunner;
class wxTextCtrl;
class wxButton;
class wxStaticText;
class wxImage;
class wxChoice;
class ClaudeUsageMeter;

class ClaudeCommandBar : public wxPanel {
public:
    ClaudeCommandBar(wxWindow* parent, xLightsFrame* frame);
    ~ClaudeCommandBar() override;

    static const char* PaneName() { return "ClaudeBar"; }
    void FocusInput();
    // Picks up the model / effort saved in the settings (Tools > Claude Code Settings).
    void LoadModelSettings();

private:
    void OnSend();
    void OnStop();
    void OnNewChat();
    void OnToggleLog();
    void ShowLog(bool show);
    void Append(const wxString& text);
    void HandleEvent(const nlohmann::json& j);
    void Finished(int code);
    void UpdateButtons();
    bool EnsureAutomationServer();
    std::string WriteMcpConfig();
    std::string ContextLine() const;
    bool PasteImages();             // true when the clipboard held images
    void AddImage(const wxImage& img);
    void UpdateImageButton();
    void UpdateIndicator();
    void HandleRateLimit(const nlohmann::json& info);

    xLightsFrame* _frame;
    std::unique_ptr<ClaudeCodeRunner> _runner;
    wxTextCtrl* _log = nullptr;
    wxTextCtrl* _input = nullptr;
    wxButton* _send = nullptr;
    wxButton* _stop = nullptr;
    wxButton* _newChat = nullptr;
    wxButton* _toggleLog = nullptr;
    wxChoice* _model = nullptr;
    wxChoice* _effort = nullptr;
    std::string _lastModel; // what Claude Code said it ran on, to report changes
    wxStaticText* _status = nullptr;
    wxButton* _images = nullptr;      // "2 images x": click to drop them
    wxStaticText* _indicator = nullptr; // Working / Idle, bottom right
    ClaudeUsageMeter* _usage = nullptr; // 5-hour and weekly plan limits, as Claude Code reports them
    wxTimer _pulse;
    bool _pulseOn = false;
    std::vector<std::string> _pendingImages; // base64 PNG, sent with the next request

    std::string _sessionId;      // Claude Code conversation, for --resume
    std::string _sessionShowDir; // the show folder that conversation is about
    std::string _stderr;
    bool _gotResult = false;
};
